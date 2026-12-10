// Copyright 2016 The PDFium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// Original code copyright 2014 Foxit Software Inc. http://www.foxitsoftware.com

#include "core/fpdfapi/page/cpdf_pageimagecache.h"

#include <stddef.h>
#include <stdint.h>

#include <algorithm>
#include <chrono>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "core/fpdfapi/page/cpdf_dib.h"
#include "core/fpdfapi/page/cpdf_image.h"
#include "core/fpdfapi/page/cpdf_page.h"
#include "core/fpdfapi/parser/cpdf_dictionary.h"
#include "core/fpdfapi/parser/cpdf_document.h"
#include "core/fpdfapi/parser/cpdf_stream.h"
#include "core/fxcrt/check.h"
#include "core/fxcrt/retain_ptr.h"
#include "core/fxcrt/stl_util.h"
#include "core/fxcrt/work_meter.h"
#include "core/fxge/dib/cfx_dibbase.h"
#include "core/fxge/dib/cfx_dibitmap.h"

#if defined(PDF_USE_SKIA)
#include "core/fxcrt/data_vector.h"
#include "core/fxge/cfx_gemodule.h"
#include "third_party/skia/include/core/SkImage.h"   // nogncheck
#include "third_party/skia/include/core/SkRefCnt.h"  // nogncheck
#endif

namespace {

struct CacheInfo {
  CacheInfo(uint32_t t, RetainPtr<const CPDF_Stream> stream)
      : time(t), pStream(std::move(stream)) {}

  uint32_t time;
  RetainPtr<const CPDF_Stream> pStream;

  bool operator<(const CacheInfo& other) const { return time < other.time; }
};

#if defined(PDF_USE_SKIA)
// Wrapper around a `CFX_DIBBase` that memoizes `RealizeSkImage()`. This is only
// safe if the underlying `CFX_DIBBase` is not mutable.
class CachedImage final : public CFX_DIBBase {
 public:
  explicit CachedImage(RetainPtr<CFX_DIBBase> image)
      : image_(std::move(image)) {
    SetFormat(image_->GetFormat());
    SetWidth(image_->GetWidth());
    SetHeight(image_->GetHeight());
    SetPitch(image_->GetPitch());

    if (image_->HasPalette()) {
      palette_ = ToDataVector(image_->GetPaletteSpan());
    }
  }

  pdfium::span<const uint8_t> GetScanline(int line) const override {
    // TODO(crbug.com/40096192): Still needed for `Realize()` call in
    // `CPDF_ImageRenderer`.
    return image_->GetScanline(line);
  }

  bool SkipToScanline(int line, PauseIndicatorIface* pause) const override {
    return image_->SkipToScanline(line, pause);
  }

  size_t GetEstimatedImageMemoryBurden() const override {
    // A better estimate would account for realizing the `SkImage`.
    return image_->GetEstimatedImageMemoryBurden();
  }

#if BUILDFLAG(IS_WIN) || defined(PDF_USE_SKIA)
  RetainPtr<const CFX_DIBitmap> RealizeIfNeeded() const override {
    return image_->RealizeIfNeeded();
  }
#endif

  sk_sp<SkImage> RealizeSkImage() const override {
    std::call_once(realized_,
                   [this] { cached_skia_image_ = image_->RealizeSkImage(); });
    return cached_skia_image_;
  }

 private:
  RetainPtr<CFX_DIBBase> image_;
  mutable std::once_flag realized_;
  mutable sk_sp<SkImage> cached_skia_image_;
};
#endif  // defined(PDF_USE_SKIA)

// Makes a `CachedImage` backed by `image` if Skia is the default renderer,
// otherwise return the image itself. `realize_hint` indicates whether it would
// be beneficial to realize `image` before caching.
RetainPtr<CFX_DIBBase> MakeCachedImage(RetainPtr<CFX_DIBBase> image,
                                       bool realize_hint) {
#if defined(PDF_USE_SKIA)
  if (CFX_GEModule::IsSkiaRenderer()) {
    // Threads read a cached image at once, and a decode that is not realized
    // reads its lines with a cursor.
    RetainPtr<CFX_DIBBase> realized = image->Realize();
    return realized ? pdfium::MakeRetain<CachedImage>(std::move(realized))
                    : nullptr;
  }
#endif  // defined(PDF_USE_SKIA)
  return realize_hint ? image->Realize() : image;
}

}  // namespace

CPDF_PageImageCache::CPDF_PageImageCache(CPDF_Page* pPage) : page_(pPage) {}

CPDF_PageImageCache::~CPDF_PageImageCache() = default;

void CPDF_PageImageCache::CacheOptimization(int32_t dwLimitCacheSize) {
  std::lock_guard<std::mutex> lock(lock_);
  if (cache_size_ <= (uint32_t)dwLimitCacheSize) {
    return;
  }

  uint32_t nCount = fxcrt::CollectionSize<uint32_t>(image_cache_);
  std::vector<CacheInfo> cache_info;
  cache_info.reserve(nCount);
  for (const auto& it : image_cache_) {
    cache_info.emplace_back(it.second->GetTimeCount(),
                            it.second->GetImage()->GetStream());
  }
  std::sort(cache_info.begin(), cache_info.end());

  // Check if time value is about to roll over and reset all entries.
  // The comparison is legal because uint32_t is an unsigned type.
  uint32_t nTimeCount = time_count_;
  if (nTimeCount + 1 < nTimeCount) {
    for (uint32_t i = 0; i < nCount; i++) {
      image_cache_[cache_info[i].pStream]->SetTimeCount(i);
    }
    time_count_ = nCount;
  }

  size_t i = 0;
  while (i + 15 < nCount) {
    ClearImageCacheEntry(cache_info[i++].pStream);
  }

  while (i < nCount && cache_size_ > (uint32_t)dwLimitCacheSize) {
    ClearImageCacheEntry(cache_info[i++].pStream);
  }
}

void CPDF_PageImageCache::ClearImageCacheEntry(const CPDF_Stream* pStream) {
  auto it = image_cache_.find(pStream);
  // A draw that decodes the image, or uses its decode, finds the entry again.
  if (it == image_cache_.end() || it->second->loader || it->second->users) {
    return;
  }

  cache_size_ -= it->second->EstimateSize();
  image_cache_.erase(it);
}

CPDF_PageImageCache::Find CPDF_PageImageCache::FindBitmap(
    RetainPtr<CPDF_Image> image,
    const CFX_Size& max_size_required,
    const Context& context,
    Decode* decode) {
  // A cross-document image may have come from the embedder.
  if (page_->GetDocument() != image->GetDocument()) {
    return Find::kDecodeAlone;
  }

  RetainPtr<const CPDF_Stream> stream = image->GetStream();
  const std::thread::id thread = std::this_thread::get_id();
  std::unique_lock<std::mutex> lock(lock_);
  Entry* entry;
  while (true) {
    std::unique_ptr<Entry>& slot = image_cache_[stream];
    if (!slot) {
      slot = std::make_unique<Entry>(image);
    }
    entry = slot.get();
    if (!entry->loader) {
      break;
    }
    // A decode that this thread paused, in a progressive render.
    if (entry->loader == thread || fxcrt::WorkMeter::Stopped()) {
      return Find::kDecodeAlone;
    }
    // The wait ends in slices, to see a cancel of this render.
    decoded_.wait_for(lock, std::chrono::milliseconds(1));
  }

  time_count_++;
  if (entry->context == context &&
      entry->GetDecode(max_size_required, decode)) {
    Use(entry);
    return Find::kFound;
  }
  // The decode of another context stays.
  if (entry->EstimateSize() && entry->context != context) {
    return Find::kDecodeAlone;
  }
  entry->loader = thread;
  return Find::kDecodeAndStore;
}

CPDF_PageImageCache::Decode CPDF_PageImageCache::StoreBitmap(
    const CPDF_Image* image,
    Decode decode,
    const CFX_Size& max_size_required,
    const Context& context) {
  // Each draw reads a kept decode at once, so it is realized first, with no
  // lock held. A decode too large to realize serves its own draw only.
  Decode realized;
  if (decode.bitmap && !fxcrt::WorkMeter::Stopped()) {
    realized.bitmap = MakeCachedImage(decode.bitmap, /*realize_hint=*/true);
    if (decode.mask) {
      realized.mask = MakeCachedImage(decode.mask, /*realize_hint=*/true);
    }
    realized.matte_color = decode.matte_color;
  }
  const bool keep = realized.bitmap && (realized.mask || !decode.mask) &&
                    !fxcrt::WorkMeter::Stopped();
  if (keep) {
    decode = std::move(realized);
  }

  std::lock_guard<std::mutex> lock(lock_);
  auto it = image_cache_.find(image->GetStream());
  if (it != image_cache_.end()) {
    Entry* entry = it->second.get();
    entry->loader.reset();
    if (keep) {
      cache_size_ -= entry->EstimateSize();
      entry->SetDecode(decode, max_size_required, time_count_);
      entry->context = context;
      cache_size_ += entry->EstimateSize();
      // The draw hands the count of its decode to the entry. The decode that
      // goes stays counted while a draw holds it.
      entry->tallied = (entry->users ? entry->tallied : 0) +
                       fxcrt::WorkMeter::Keep(page_->draw_tally(),
                                              fxcrt::WorkMeter::kImageBytes,
                                              entry->EstimateSize());
      ++entry->users;
    } else {
      Use(entry);
    }
  }
  decoded_.notify_all();
  return decode;
}

void CPDF_PageImageCache::ReleaseBitmap(const CPDF_Image* image) {
  std::lock_guard<std::mutex> lock(lock_);
  auto it = image_cache_.find(image->GetStream());
  if (it == image_cache_.end()) {
    return;
  }
  Entry* entry = it->second.get();
  if (--entry->users) {
    return;
  }
  (*page_->draw_tally())[fxcrt::WorkMeter::kImageBytes].fetch_sub(
      entry->tallied, std::memory_order_relaxed);
  if (entry->EstimateSize() >= kHugeImageSize) {
    cache_size_ -= entry->EstimateSize();
    entry->SetDecode({}, CFX_Size(), entry->GetTimeCount());
  }
  // No draw holds a decode that a new one replaced, so only the kept decode
  // stays counted.
  entry->tallied = std::min<uint64_t>(entry->tallied, entry->EstimateSize());
}

void CPDF_PageImageCache::Use(Entry* entry) {
  if (!entry->users++) {
    (*page_->draw_tally())[fxcrt::WorkMeter::kImageBytes].fetch_add(
        entry->tallied, std::memory_order_relaxed);
  }
}

void CPDF_PageImageCache::ResetBitmapForImage(RetainPtr<CPDF_Image> pImage) {
  RetainPtr<const CPDF_Stream> pStream = pImage->GetStream();
  std::lock_guard<std::mutex> lock(lock_);
  const auto it = image_cache_.find(pStream);
  if (it == image_cache_.end()) {
    return;
  }

  Entry* pEntry = it->second.get();
  cache_size_ -= pEntry->EstimateSize();
  pEntry->Reset();
  cache_size_ += pEntry->EstimateSize();
}

CPDF_PageImageCache::Entry::Entry(RetainPtr<CPDF_Image> pImage)
    : image_(std::move(pImage)) {}

CPDF_PageImageCache::Entry::~Entry() = default;

void CPDF_PageImageCache::Entry::Reset() {
  cached_bitmap_.Reset();
  CalcSize();
}

bool CPDF_PageImageCache::Entry::GetDecode(const CFX_Size& max_size_required,
                                           Decode* decode) const {
  if (!cached_bitmap_ || !IsCacheValid(max_size_required)) {
    return false;
  }
  decode->bitmap = cached_bitmap_;
  decode->mask = cached_mask_;
  decode->matte_color = matte_color_;
  return true;
}

void CPDF_PageImageCache::Entry::SetDecode(const Decode& decode,
                                           const CFX_Size& max_size_required,
                                           uint32_t time_count) {
  cached_bitmap_ = decode.bitmap;
  cached_mask_ = decode.mask;
  matte_color_ = decode.matte_color;
  cached_set_max_size_required_ =
      (max_size_required.width != 0 && max_size_required.height != 0);
  time_count_ = time_count;
  CalcSize();
}

void CPDF_PageImageCache::Entry::CalcSize() {
  cache_size_ = 0;
  if (cached_bitmap_) {
    cache_size_ += cached_bitmap_->GetEstimatedImageMemoryBurden();
  }
  if (cached_mask_) {
    cache_size_ += cached_mask_->GetEstimatedImageMemoryBurden();
  }
}

bool CPDF_PageImageCache::Entry::IsCacheValid(
    const CFX_Size& max_size_required) const {
  if (!cached_set_max_size_required_) {
    return true;
  }
  // Fork: a decode at the image's full size suits any device size; only a
  // decode at reduced resolution (JPEG and JPEG 2000 levels skipped in
  // CPDF_DIB::StartLoadDIBBase) can be too small. Without this, every image
  // smaller than the bitmap being rendered (a tile, a page) is decoded again
  // on every render.
  if (cached_bitmap_->GetWidth() >= image_->GetPixelWidth() &&
      cached_bitmap_->GetHeight() >= image_->GetPixelHeight()) {
    return true;
  }
  if (max_size_required.width == 0 && max_size_required.height == 0) {
    return false;
  }

  return (cached_bitmap_->GetWidth() >= max_size_required.width) &&
         (cached_bitmap_->GetHeight() >= max_size_required.height);
}
