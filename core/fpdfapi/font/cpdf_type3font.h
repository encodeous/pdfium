// Copyright 2016 The PDFium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// Original code copyright 2014 Foxit Software Inc. http://www.foxitsoftware.com

#ifndef CORE_FPDFAPI_FONT_CPDF_TYPE3FONT_H_
#define CORE_FPDFAPI_FONT_CPDF_TYPE3FONT_H_

#include <stdint.h>

#include <array>
#include <map>
#include <memory>

#include "core/fpdfapi/font/cpdf_simplefont.h"
#include "core/fxcrt/fx_coordinates.h"
#include "core/fxcrt/retain_ptr.h"
#include "core/fxcrt/unowned_ptr.h"

class CPDF_Dictionary;
class CPDF_Document;
class CPDF_Type3Char;

class CPDF_Type3Font final : public CPDF_SimpleFont {
 public:
  // While it lives, a glyph that this thread loads for a font with no
  // /Resources parses with `resources`: those of the content that the thread
  // parses or draws.
  class ScopedContentResources {
   public:
    explicit ScopedContentResources(RetainPtr<CPDF_Dictionary> resources);
    ScopedContentResources(const ScopedContentResources&) = delete;
    ScopedContentResources& operator=(const ScopedContentResources&) = delete;
    ~ScopedContentResources();

   private:
    RetainPtr<CPDF_Dictionary> const resources_;
    CPDF_Dictionary* const previous_;
  };

  CONSTRUCT_VIA_MAKE_RETAIN;
  ~CPDF_Type3Font() override;

  // CPDF_Font:
  CPDF_Type3Font* AsType3Font() override;
  void WillBeDestroyed() override;
  int GetCharWidth(uint32_t charcode) override;
  FX_RECT GetCharBBox(uint32_t charcode) override;

  // The resources of the content that named the font last, for a glyph that
  // loads with no ScopedContentResources.
  void SetPageResources(CPDF_Dictionary* pResources) {
    std::scoped_lock lock(lock_);
    page_resources_.Reset(pResources);
  }
  CPDF_Type3Char* LoadChar(uint32_t charcode);
  void CheckType3FontMetrics();

  CFX_Matrix& GetFontMatrix() { return font_matrix_; }

 private:
  CPDF_Type3Font(CPDF_Document* document,
                 RetainPtr<CPDF_Dictionary> font_dict,
                 FormFactoryIface* pFormFactory);

  // CPDF_Font:
  bool Load() override;

  // The depth char loading is in, to avoid recurive calling LoadChar().
  // The depth of nested char loads on this thread, for all Type 3 fonts.
  static inline thread_local int char_loading_depth_ = 0;
  static inline thread_local CPDF_Dictionary* content_resources_ = nullptr;
  CFX_Matrix font_matrix_;
  UnownedPtr<FormFactoryIface> const form_factory_;
  RetainPtr<CPDF_Dictionary> char_procs_;
  // Covered by `lock_`, as `metrics_checked_` is.
  RetainPtr<CPDF_Dictionary> page_resources_;
  bool metrics_checked_ = false;
  RetainPtr<CPDF_Dictionary> font_resources_;
  std::map<uint32_t, std::unique_ptr<CPDF_Type3Char>> cache_map_;
  std::array<int, 256> char_width_l_ = {};
};

#endif  // CORE_FPDFAPI_FONT_CPDF_TYPE3FONT_H_
