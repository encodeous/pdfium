// Copyright 2016 The PDFium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// Original code copyright 2014 Foxit Software Inc. http://www.foxitsoftware.com

#include "core/fpdfapi/render/cpdf_type3cache.h"

#include <math.h>

#include <limits>
#include <memory>
#include <utility>

#include "core/fpdfapi/font/cpdf_type3char.h"
#include "core/fpdfapi/font/cpdf_type3font.h"
#include "core/fpdfapi/render/cpdf_docrenderdata.h"
#include "core/fpdfapi/render/cpdf_type3glyphmap.h"
#include "core/fxcrt/fx_coordinates.h"
#include "core/fxcrt/fx_safe_types.h"
#include "core/fxcrt/numerics/safe_conversions.h"
#include "core/fxcrt/work_meter.h"
#include "core/fxge/cfx_glyphbitmap.h"
#include "core/fxge/dib/cfx_dibitmap.h"
#include "core/fxge/dib/fx_dib.h"

namespace {

bool IsScanLine1bpp(pdfium::span<const uint8_t> line, size_t width) {
  for (uint8_t val : line.first(width / 8)) {
    if (val) {
      return true;
    }
  }
  return (width % 8) && (line[width / 8] & (0xff << (8 - width % 8)));
}

bool IsScanLine8bpp(pdfium::span<const uint8_t> line, size_t width) {
  for (uint8_t val : line.first(width)) {
    if (val > 0x40) {
      return true;
    }
  }
  return false;
}

bool IsScanLineBpp(int bpp, pdfium::span<const uint8_t> line, size_t width) {
  if (bpp == 1) {
    return IsScanLine1bpp(line, width);
  }
  if (bpp > 8) {
    width *= bpp / 8;
  }
  return IsScanLine8bpp(line, width);
}

int DetectFirstScan(const RetainPtr<CFX_DIBitmap>& bitmap) {
  const int height = bitmap->GetHeight();
  const size_t width = pdfium::checked_cast<size_t>(bitmap->GetWidth());
  const int bpp = bitmap->GetBPP();
  for (int i = 0; i < height; ++i) {
    if (IsScanLineBpp(bpp, bitmap->GetScanline(i), width)) {
      return i;
    }
  }
  return -1;
}

int DetectLastScan(const RetainPtr<CFX_DIBitmap>& bitmap) {
  const int height = bitmap->GetHeight();
  const int bpp = bitmap->GetBPP();
  const int width = bitmap->GetWidth();
  for (int i = height - 1; i >= 0; --i) {
    if (IsScanLineBpp(bpp, bitmap->GetScanline(i), width)) {
      return i;
    }
  }
  return -1;
}

}  // namespace

CPDF_Type3Cache::CPDF_Type3Cache(CPDF_Type3Font* font) : font_(font) {}

CPDF_Type3Cache::~CPDF_Type3Cache() {
  std::lock_guard<std::mutex> lock(CPDF_DocRenderData::MapLock());
  NotifyObservers();
}

const CFX_GlyphBitmap* CPDF_Type3Cache::LoadGlyphBitmap(
    uint32_t charcode,
    const CFX_Matrix& mtMatrix) {
  SizeKey keygen = {
      FXSYS_roundf(mtMatrix.a * 10000),
      FXSYS_roundf(mtMatrix.b * 10000),
      FXSYS_roundf(mtMatrix.c * 10000),
      FXSYS_roundf(mtMatrix.d * 10000),
  };
  CPDF_Type3GlyphMap* pSizeCache;
  {
    std::lock_guard<std::mutex> lock(lock_);
    auto it = size_map_.find(keygen);
    if (it == size_map_.end()) {
      auto pNew = std::make_unique<CPDF_Type3GlyphMap>();
      pSizeCache = pNew.get();
      size_map_[keygen] = std::move(pNew);
    } else {
      pSizeCache = it->second.get();
    }
    const CFX_GlyphBitmap* pExisting = pSizeCache->GetBitmap(charcode);
    if (pExisting) {
      return pExisting;
    }
  }

  // The glyph draws with no lock held, and the first glyph kept wins.
  std::unique_ptr<CFX_GlyphBitmap> pNewBitmap =
      RenderGlyph(pSizeCache, charcode, mtMatrix);
  // A glyph that the work limits cut is not kept.
  if (fxcrt::WorkMeter::Stopped()) {
    return nullptr;
  }
  std::lock_guard<std::mutex> lock(lock_);
  if (const CFX_GlyphBitmap* pExisting = pSizeCache->GetBitmap(charcode)) {
    return pExisting;
  }
  CFX_GlyphBitmap* pGlyphBitmap = pNewBitmap.get();
  pSizeCache->SetBitmap(charcode, std::move(pNewBitmap));
  return pGlyphBitmap;
}

std::unique_ptr<CFX_GlyphBitmap> CPDF_Type3Cache::RenderGlyph(
    CPDF_Type3GlyphMap* pSize,
    uint32_t charcode,
    const CFX_Matrix& mtMatrix) {
  CPDF_Type3Char* pChar = font_->LoadChar(charcode);
  if (!pChar) {
    return nullptr;
  }

  RetainPtr<CFX_DIBitmap> pBitmap = pChar->GetBitmap();
  if (!pBitmap) {
    return nullptr;
  }

  CFX_Matrix text_matrix(mtMatrix.a, mtMatrix.b, mtMatrix.c, mtMatrix.d, 0, 0);
  CFX_Matrix image_matrix = pChar->matrix() * text_matrix;
  // The glyph draws into a mask of its whole box.
  const CFX_FloatRect box = image_matrix.GetUnitRect();
  if (!fxcrt::WorkMeter::Count(
          fxcrt::WorkMeter::kImageBytes,
          pdfium::saturated_cast<uint64_t>(double{box.Width()} *
                                           box.Height()))) {
    return nullptr;
  }

  RetainPtr<CFX_DIBitmap> pResBitmap;
  int left = 0;
  int top = 0;
  if (fabs(image_matrix.b) < fabs(image_matrix.a) / 100 &&
      fabs(image_matrix.c) < fabs(image_matrix.d) / 100) {
    int top_line = DetectFirstScan(pBitmap);
    int bottom_line = DetectLastScan(pBitmap);
    if (top_line == 0 && bottom_line == pBitmap->GetHeight() - 1) {
      float top_y = image_matrix.d + image_matrix.f;
      float bottom_y = image_matrix.f;
      bool bFlipped = top_y > bottom_y;
      if (bFlipped) {
        std::swap(top_y, bottom_y);
      }
      {
        std::lock_guard<std::mutex> lock(lock_);
        std::tie(top_line, bottom_line) = pSize->AdjustBlue(top_y, bottom_y);
      }
      FX_SAFE_INT32 safe_height = bFlipped ? top_line : bottom_line;
      safe_height -= bFlipped ? bottom_line : top_line;
      if (!safe_height.IsValid()) {
        return nullptr;
      }

      pResBitmap = pBitmap->StretchTo(static_cast<int>(image_matrix.a),
                                      safe_height.ValueOrDie(),
                                      FXDIB_ResampleOptions(), nullptr);
      top = top_line;
      if (image_matrix.a < 0) {
        left = FXSYS_roundf(image_matrix.e + image_matrix.a);
      } else {
        left = FXSYS_roundf(image_matrix.e);
      }
    }
  }
  if (!pResBitmap) {
    pResBitmap = pBitmap->TransformTo(image_matrix, &left, &top);
  }
  // A glyph whose top is INT_MIN has no place that an int can hold.
  if (!pResBitmap || top == std::numeric_limits<int>::min()) {
    return nullptr;
  }
  return std::make_unique<CFX_GlyphBitmap>(CFX_Point(left, -top),
                                           std::move(pResBitmap));
}
