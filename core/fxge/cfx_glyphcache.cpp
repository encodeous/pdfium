// Copyright 2016 The PDFium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// Original code copyright 2014 Foxit Software Inc. http://www.foxitsoftware.com

#include "core/fxge/cfx_glyphcache.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <utility>

#include "build/build_config.h"
#include "core/fxcrt/fx_codepage.h"
#include "core/fxcrt/locked_map.h"
#include "core/fxcrt/numerics/safe_conversions.h"
#include "core/fxcrt/span.h"
#include "core/fxcrt/to_underlying.h"
#include "core/fxcrt/work_meter.h"
#include "core/fxge/cfx_font.h"
#include "core/fxge/cfx_fontmgr.h"
#include "core/fxge/cfx_gemodule.h"
#include "core/fxge/cfx_glyphbitmap.h"
#include "core/fxge/cfx_path.h"
#include "core/fxge/cfx_substfont.h"
#include "core/fxge/dib/cfx_dibitmap.h"
#include "core/fxge/fx_font.h"

#if BUILDFLAG(IS_APPLE)
#include "core/fxge/cfx_textrenderoptions.h"
#endif

namespace {

constexpr uint32_t kInvalidGlyphIndex = static_cast<uint32_t>(-1);

std::atomic<uint64_t> g_next_cache_number{1};

// A glyph that this thread found in a cache. A cache keeps each glyph while it
// lives, so a thread finds the glyph again here with no lock.
struct FoundGlyph {
  uint64_t cache_number = 0;
  uint32_t glyph_index = 0;
  size_t key_size = 0;
  std::array<uint8_t, 40> key = {};
  CFX_GlyphBitmap* bitmap = nullptr;
};

constinit thread_local std::array<FoundGlyph, 256> g_found_glyphs;

FoundGlyph& FoundGlyphSlot(pdfium::span<const uint8_t> key,
                           uint32_t glyph_index) {
  uint32_t hash = glyph_index * 2654435761u;
  for (uint8_t byte : key) {
    hash = (hash ^ byte) * 16777619u;
  }
  return g_found_glyphs[hash % g_found_glyphs.size()];
}

class UniqueKeyGen {
 public:
  UniqueKeyGen(const CFX_Font* font,
               bool is_cid_font,
               const CFX_Matrix& matrix,
               int dest_width,
               FontAntiAliasingMode anti_alias,
               bool bNative);

  pdfium::span<const uint8_t> span() const;

 private:
  void Initialize(std::initializer_list<const int> args);

  size_t key_len_;
  uint32_t key_[32];
};

void UniqueKeyGen::Initialize(std::initializer_list<const int32_t> args) {
  auto key_span = pdfium::span<uint32_t, pdfium::dynamic_extent>(key_);
  for (const auto& arg : args) {
    key_span.front() = arg;
    key_span = key_span.subspan<1u>();
  }
  key_len_ = args.size();
}

pdfium::span<const uint8_t> UniqueKeyGen::span() const {
  return pdfium::as_bytes(pdfium::span(key_).first(key_len_));
}

// A substitute font keys on the weight and the skew that its glyphs draw
// with, which differ for a CID font.
UniqueKeyGen::UniqueKeyGen(const CFX_Font* font,
                           bool is_cid_font,
                           const CFX_Matrix& matrix,
                           int dest_width,
                           FontAntiAliasingMode anti_alias,
                           bool bNative) {
  int nMatrixA = pdfium::saturated_cast<int>(matrix.a * 10000);
  int nMatrixB = pdfium::saturated_cast<int>(matrix.b * 10000);
  int nMatrixC = pdfium::saturated_cast<int>(matrix.c * 10000);
  int nMatrixD = pdfium::saturated_cast<int>(matrix.d * 10000);

#if BUILDFLAG(IS_APPLE)
  if (bNative) {
    if (font->GetSubstFont()) {
      Initialize({nMatrixA, nMatrixB, nMatrixC, nMatrixD, dest_width,
                  fxcrt::to_underlying(anti_alias),
                  font->GetSubstFont()->GetEffectiveWeight(is_cid_font),
                  font->GetSubstFont()->GetEffectiveSkew(is_cid_font),
                  font->IsVertical(), 3});
    } else {
      Initialize({nMatrixA, nMatrixB, nMatrixC, nMatrixD, dest_width,
                  fxcrt::to_underlying(anti_alias), 3});
    }
    return;
  }
#endif

  CHECK(!bNative);
  if (font->GetSubstFont()) {
    Initialize({nMatrixA, nMatrixB, nMatrixC, nMatrixD, dest_width,
                fxcrt::to_underlying(anti_alias),
                font->GetSubstFont()->GetEffectiveWeight(is_cid_font),
                font->GetSubstFont()->GetEffectiveSkew(is_cid_font),
                font->IsVertical()});
  } else {
    Initialize({nMatrixA, nMatrixB, nMatrixC, nMatrixD, dest_width,
                fxcrt::to_underlying(anti_alias)});
  }
}

}  // namespace

CFX_GlyphCache::CFX_GlyphCache(RetainPtr<CFX_Face> face)
    : face_(std::move(face)),
      number_(g_next_cache_number.fetch_add(1, std::memory_order_relaxed)) {}

CFX_GlyphCache::~CFX_GlyphCache() {
  // The font manager looks up its caches under this lock.
  std::lock_guard<std::mutex> lock(CFX_FontMgr::GlyphCacheLock());
  NotifyObservers();
}

std::unique_ptr<CFX_GlyphBitmap> CFX_GlyphCache::RenderGlyph(
    uint32_t glyph_index,
    bool is_cid_font,
    bool is_vertical,
    const CFX_Matrix& matrix,
    int dest_width,
    FontAntiAliasingMode anti_alias,
    const CFX_SubstFont* subst_font) {
  if (!face_) {
    return nullptr;
  }
  return face_->RenderGlyph(glyph_index, is_cid_font, is_vertical, matrix,
                            dest_width, anti_alias, subst_font);
}

const CFX_Path* CFX_GlyphCache::LoadGlyphPath(const CFX_Font* font,
                                              uint32_t glyph_index,
                                              int dest_width) {
  if (!face_ || glyph_index == kInvalidGlyphIndex) {
    return nullptr;
  }

  const auto* pSubstFont = font->GetSubstFont();
  int weight = pSubstFont ? pSubstFont->GetWeight() : 0;
  int angle = pSubstFont ? pSubstFont->GetItalicAngle() : 0;
  bool vertical = pSubstFont && font->IsVertical();
  const PathMapKey key =
      std::make_tuple(glyph_index, dest_width, weight, angle, vertical);
  if (const CFX_Path* found = fxcrt::FindLocked(lock_, path_map_, key)) {
    return found;
  }

  std::unique_ptr<CFX_Path> path =
      font->LoadGlyphPathImpl(glyph_index, dest_width);
  return fxcrt::KeepFirst(lock_, path_map_, key, std::move(path));
}

const CFX_GlyphBitmap* CFX_GlyphCache::LoadGlyphBitmap(
    const CFX_Font* font,
    uint32_t glyph_index,
    bool is_cid_font,
    const CFX_Matrix& matrix,
    int dest_width,
    FontAntiAliasingMode anti_alias,
    CFX_TextRenderOptions* text_options) {
  if (glyph_index == kInvalidGlyphIndex) {
    return nullptr;
  }

#if BUILDFLAG(IS_APPLE)
  const bool bNative = text_options->native_text;
#else
  const bool bNative = false;
#endif
  UniqueKeyGen keygen(font, is_cid_font, matrix, dest_width, anti_alias,
                      bNative);
  auto FaceGlyphsKey = ByteString(ByteStringView(keygen.span()));

#if BUILDFLAG(IS_APPLE)
  bool bDoLookUp = !text_options->native_text;
#if defined(PDF_USE_SKIA)
  bDoLookUp = bDoLookUp || CFX_GEModule::IsSkiaRenderer();
#endif  // defined(PDF_USE_SKIA)
#else   // BUILDFLAG(IS_APPLE)
  const bool bDoLookUp = true;
#endif  // BUILDFLAG(IS_APPLE)
  if (bDoLookUp) {
    return LookUpGlyphBitmap(font, matrix, FaceGlyphsKey, glyph_index,
                             is_cid_font, dest_width, anti_alias);
  }

#if BUILDFLAG(IS_APPLE)
#if defined(PDF_USE_SKIA)
  DCHECK(!CFX_GEModule::IsSkiaRenderer());
#endif  // defined(PDF_USE_SKIA)

  {
    std::lock_guard<std::mutex> lock(lock_);
    auto it = size_map_.find(FaceGlyphsKey);
    if (it != size_map_.end()) {
      SizeToGlyphMap& size_glyph_cache = it->second;
      auto size_glyph_it = size_glyph_cache.find(glyph_index);
      if (size_glyph_it != size_glyph_cache.end()) {
        return size_glyph_it->second.get();
      }
    }
  }
  UniqueKeyGen keygen2(font, is_cid_font, matrix, dest_width, anti_alias,
                       /*bNative=*/false);
  auto FaceGlyphsKey2 = ByteString(ByteStringView(keygen2.span()));
  text_options->native_text = false;
  return LookUpGlyphBitmap(font, matrix, FaceGlyphsKey2, glyph_index,
                           is_cid_font, dest_width, anti_alias);
#endif  // BUILDFLAG(IS_APPLE)
}

int CFX_GlyphCache::GetGlyphWidth(const CFX_Font* font,
                                  uint32_t glyph_index,
                                  int dest_width,
                                  int weight) {
  const WidthMapKey key = std::make_tuple(glyph_index, dest_width, weight);
  if (std::optional<int> found = fxcrt::FindLocked(lock_, width_map_, key)) {
    return *found;
  }

  int width = font->GetGlyphWidthImpl(glyph_index, dest_width, weight);
  return fxcrt::KeepFirst(lock_, width_map_, key, width);
}

CFX_GlyphBitmap* CFX_GlyphCache::LookUpGlyphBitmap(
    const CFX_Font* font,
    const CFX_Matrix& matrix,
    const ByteString& FaceGlyphsKey,
    uint32_t glyph_index,
    bool is_cid_font,
    int dest_width,
    FontAntiAliasingMode anti_alias) {
  pdfium::span<const uint8_t> key = FaceGlyphsKey.unsigned_span();
  FoundGlyph& found = FoundGlyphSlot(key, glyph_index);
  if (found.cache_number == number_ && found.glyph_index == glyph_index &&
      pdfium::span(found.key).first(found.key_size) == key) {
    return found.bitmap;
  }
  auto remember = [&](CFX_GlyphBitmap* bitmap) {
    if (key.size() <= found.key.size()) {
      found.cache_number = number_;
      found.glyph_index = glyph_index;
      found.key_size = key.size();
      std::ranges::copy(key, found.key.begin());
      found.bitmap = bitmap;
    }
    return bitmap;
  };
  {
    std::lock_guard<std::mutex> lock(lock_);
    auto it = size_map_.find(FaceGlyphsKey);
    if (it != size_map_.end()) {
      auto it2 = it->second.find(glyph_index);
      if (it2 != it->second.end()) {
        return remember(it2->second.get());
      }
    }
  }

  std::unique_ptr<CFX_GlyphBitmap> pGlyphBitmap =
      RenderGlyph(glyph_index, is_cid_font, font->IsVertical(), matrix,
                  dest_width, anti_alias, font->GetSubstFont());
  // The cache keeps each glyph while the font lives, so each new glyph counts.
  if (pGlyphBitmap) {
    RetainPtr<const CFX_DIBitmap> bitmap = pGlyphBitmap->GetBitmap();
    if (!fxcrt::WorkMeter::Count(
            fxcrt::WorkMeter::kImageBytes,
            uint64_t{bitmap->GetPitch()} *
                static_cast<uint32_t>(bitmap->GetHeight()))) {
      return nullptr;
    }
  }
  // A loser dies after the unlock.
  std::lock_guard<std::mutex> lock(lock_);
  return remember(size_map_[FaceGlyphsKey]
                      .try_emplace(glyph_index, std::move(pGlyphBitmap))
                      .first->second.get());
}
