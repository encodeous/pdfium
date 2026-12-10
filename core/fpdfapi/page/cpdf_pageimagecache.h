// Copyright 2016 The PDFium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// Original code copyright 2014 Foxit Software Inc. http://www.foxitsoftware.com

#ifndef CORE_FPDFAPI_PAGE_CPDF_PAGEIMAGECACHE_H_
#define CORE_FPDFAPI_PAGE_CPDF_PAGEIMAGECACHE_H_

#include <stdint.h>

#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

#include "core/fpdfapi/page/cpdf_dib.h"
#include "core/fxcrt/retain_ptr.h"
#include "core/fxcrt/unowned_ptr.h"

class CPDF_Dictionary;
class CPDF_Image;
class CPDF_Page;
class CPDF_Stream;
class PauseIndicatorIface;

// The decoded images of a page, which the renders of the page share. Renders
// on several threads use it at once: one decodes an image, and the others
// wait for that decode.
class CPDF_PageImageCache {
 public:
  // A decode of an image.
  struct Decode {
    RetainPtr<CFX_DIBBase> bitmap;
    RetainPtr<CFX_DIBBase> mask;
    uint32_t matte_color = 0;
  };
  // The state of a draw that changes the pixels of a decode: the resources
  // that name a colour space, and the colour rules of the group and the mask.
  // The cache keeps the decode of one context for each image, and a draw in
  // another context decodes alone.
  struct Context {
    const CPDF_Dictionary* form_resources = nullptr;
    const CPDF_Dictionary* page_resources = nullptr;
    bool std_cs = false;
    CPDF_ColorSpace::Family family = CPDF_ColorSpace::Family::kUnknown;
    bool load_mask = false;

    bool operator==(const Context& that) const = default;
  };

  enum class Find {
    // The decode of the cache suits the draw.
    kFound,
    // The caller decodes the image, and gives the result to StoreBitmap(),
    // also when the decode fails. Until then, the draws of the image on other
    // threads wait for it.
    kDecodeAndStore,
    // The caller decodes the image for its own draw only.
    kDecodeAlone,
  };

  explicit CPDF_PageImageCache(CPDF_Page* pPage);
  ~CPDF_PageImageCache();

  void ResetBitmapForImage(RetainPtr<CPDF_Image> pImage);
  void CacheOptimization(int32_t dwLimitCacheSize);
  CPDF_Page* GetPage() const { return page_; }

  // Finds the decode of `image` that suits `max_size_required` and
  // `context`, into `decode`. A draw that waits for another thread stops
  // waiting when its render stops, and decodes alone.
  Find FindBitmap(RetainPtr<CPDF_Image> image,
                  const CFX_Size& max_size_required,
                  const Context& context,
                  Decode* decode);

  // Keeps the decode that FindBitmap() asked for, and wakes the draws that
  // wait for it. Returns the decode that the draw uses. The cache does not
  // keep a decode that a stop cut, or one that does not realize.
  Decode StoreBitmap(const CPDF_Image* image,
                     Decode decode,
                     const CFX_Size& max_size_required,
                     const Context& context);

  // Ends the use of the decode that FindBitmap() found, or that StoreBitmap()
  // was given. The cache keeps a huge decode only while a draw uses it, so
  // that the draws in flight share one copy. While a draw uses a kept decode,
  // its bytes count on the tally of the page, also after the draw that
  // decoded it ends.
  void ReleaseBitmap(const CPDF_Image* image);

 private:
  class Entry {
   public:
    explicit Entry(RetainPtr<CPDF_Image> pImage);
    ~Entry();

    void Reset();
    uint32_t EstimateSize() const { return cache_size_; }
    uint32_t GetTimeCount() const { return time_count_; }
    void SetTimeCount(uint32_t count) { time_count_ = count; }
    CPDF_Image* GetImage() const { return image_.Get(); }

    // Gets the decode of the entry when it suits `max_size_required`.
    bool GetDecode(const CFX_Size& max_size_required, Decode* decode) const;
    void SetDecode(const Decode& decode,
                   const CFX_Size& max_size_required,
                   uint32_t time_count);

    // The thread that decodes the image for the cache now, if any.
    std::optional<std::thread::id> loader;
    // The draws that FindBitmap() or StoreBitmap() gave the entry to, and
    // that did not release it yet.
    int users = 0;
    // The bytes of the decode that count on the tally of the page while
    // `users` is above 0.
    uint64_t tallied = 0;
    Context context;

   private:
    void CalcSize();
    bool IsCacheValid(const CFX_Size& max_size_required) const;

    uint32_t time_count_ = 0;
    uint32_t matte_color_ = 0;
    uint32_t cache_size_ = 0;
    RetainPtr<CPDF_Image> const image_;
    RetainPtr<CFX_DIBBase> cached_bitmap_;
    RetainPtr<CFX_DIBBase> cached_mask_;
    bool cached_set_max_size_required_ = false;
  };

  void ClearImageCacheEntry(const CPDF_Stream* pStream);
  // Gives `entry` to one more draw.
  void Use(Entry* entry);

  UnownedPtr<CPDF_Page> const page_;
  // Covers the fields below.
  std::mutex lock_;
  // Wakes the draws that wait for a decode.
  std::condition_variable decoded_;
  std::map<RetainPtr<const CPDF_Stream>, std::unique_ptr<Entry>, std::less<>>
      image_cache_;
  uint32_t time_count_ = 0;
  uint32_t cache_size_ = 0;
};

#endif  // CORE_FPDFAPI_PAGE_CPDF_PAGEIMAGECACHE_H_
