// Copyright 2016 The PDFium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// Original code copyright 2014 Foxit Software Inc. http://www.foxitsoftware.com

#ifndef CORE_FPDFDOC_CPDF_ANNOTLIST_H_
#define CORE_FPDFDOC_CPDF_ANNOTLIST_H_

#include <stddef.h>
#include <stdint.h>

#include <memory>
#include <vector>

#include "core/fpdfapi/render/cpdf_pagerendercontext.h"
#include "core/fxcrt/fx_coordinates.h"
#include "core/fxcrt/unowned_ptr.h"

class CPDF_Annot;
class CPDF_Document;
class CPDF_Page;
class CPDF_RenderContext;
class CPDF_RenderOptions;

class CPDF_AnnotList final : public CPDF_PageRenderContext::AnnotListIface {
 public:
  explicit CPDF_AnnotList(CPDF_Page* pPage);
  ~CPDF_AnnotList() override;

  // Does not draw an annotation whose /OC is off in the optional content of
  // `options`.
  // With `generate_ap`, generates the missing appearances, which writes to
  // the document. Without it, threads display one list at once.
  void DisplayAnnots(CPDF_RenderContext* context,
                     const CPDF_RenderOptions& options,
                     bool bPrinting,
                     const CFX_Matrix& mtUser2Device,
                     bool bShowWidget,
                     bool generate_ap);

  size_t Count() const { return annot_list_.size(); }
  CPDF_Annot* GetAt(size_t index) const { return annot_list_[index].get(); }
  bool Contains(const CPDF_Annot* pAnnot) const;

 private:
  void DisplayPass(CPDF_RenderContext* context,
                   const CPDF_RenderOptions& options,
                   bool bPrinting,
                   const CFX_Matrix& mtMatrix,
                   bool bWidget,
                   bool generate_ap);

  UnownedPtr<CPDF_Page> const page_;
  UnownedPtr<CPDF_Document> const document_;

  // The first |annot_count_| elements are from the PDF itself. The rest are
  // generated pop-up annotations.
  std::vector<std::unique_ptr<CPDF_Annot>> annot_list_;
  size_t annot_count_ = 0;
};

#endif  // CORE_FPDFDOC_CPDF_ANNOTLIST_H_
