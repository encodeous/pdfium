// Copyright 2026 The PDFium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "public/fpdf_threads.h"

#include <memory>
#include <utility>

#include "core/fpdfapi/page/cpdf_page.h"
#include "core/fpdfapi/parser/cpdf_dictionary.h"
#include "core/fpdfapi/parser/cpdf_document.h"
#include "core/fpdfapi/render/cpdf_pagerendercontext.h"
#include "core/fpdfapi/render/cpdf_rendercontext.h"
#include "core/fpdfapi/render/cpdf_renderoptions.h"
#include "core/fpdfdoc/cpdf_annotlist.h"
#include "core/fpdfdoc/cpdf_viewerpreferences.h"
#include "core/fpdftext/cpdf_textpage.h"
#include "core/fxcrt/retain_ptr.h"
#include "core/fxcrt/work_meter.h"
#include "core/fxge/cfx_renderdevice.h"
#include "core/fxge/dib/cfx_dibitmap.h"
#include "fpdfsdk/cpdfsdk_helpers.h"
#include "fpdfsdk/cpdfsdk_renderpage.h"

FPDF_EXPORT FPDF_WORK FPDF_CALLCONV FPDFWork_Create() {
  return FPDFWorkFromWorkMeter(new fxcrt::WorkMeter());
}

FPDF_EXPORT void FPDF_CALLCONV FPDFWork_Cancel(FPDF_WORK work) {
  if (work) {
    WorkMeterFromFPDFWork(work)->Cancel();
  }
}

FPDF_EXPORT int FPDF_CALLCONV FPDFWork_GetLimitExceeded(FPDF_WORK work) {
  return work ? WorkMeterFromFPDFWork(work)->stopped_by() : FPDF_PAGE_WORK_NONE;
}

FPDF_EXPORT void FPDF_CALLCONV FPDFWork_Destroy(FPDF_WORK work) {
  delete WorkMeterFromFPDFWork(work);
}

FPDF_EXPORT FPDF_PAGE FPDF_CALLCONV
FPDF_LoadPageWithWork(FPDF_DOCUMENT document, int page_index, FPDF_WORK work) {
  FXSYS_SetLastError(FPDF_ERR_SUCCESS);
  CPDF_Document* doc = CPDFDocumentFromFPDFDocument(document);
  fxcrt::WorkMeter* meter = WorkMeterFromFPDFWork(work);
  if (!doc || !meter) {
    return nullptr;
  }
  meter->Reset(doc->page_work_limits());
  RetainPtr<CPDF_Dictionary> dict;
  {
    fxcrt::WorkMeter::Scope scope(meter);
    dict = doc->GetFoundPageDictionary(page_index);
  }
  if (meter->cancelled()) {
    return nullptr;
  }
  // A page that no walk found, or whose /Type a load writes, loads under the
  // exclusive lock.
  if (!CPDF_Page::IsValidPageDict(dict)) {
    FXSYS_SetLastError(FPDF_ERR_PAGE);
    return nullptr;
  }
  auto page = pdfium::MakeRetain<CPDF_Page>(doc, std::move(dict));
  page->AddPageImageCache();
  page->ParseContent(meter);
  if (meter->cancelled()) {
    return nullptr;
  }
  return FPDFPageFromIPDFPage(page.Leak());
}

FPDF_EXPORT FPDF_BOOL FPDF_CALLCONV
FPDF_RenderPageBitmapWithWork(FPDF_BITMAP bitmap,
                              FPDF_PAGE page,
                              int start_x,
                              int start_y,
                              int size_x,
                              int size_y,
                              int rotate,
                              int flags,
                              FPDF_WORK work) {
  CPDF_Page* pPage = CPDFPageFromFPDFPage(page);
  RetainPtr<CFX_DIBitmap> pBitmap(CFXDIBitmapFromFPDFBitmap(bitmap));
  fxcrt::WorkMeter* meter = WorkMeterFromFPDFWork(work);
  if (!pPage || !pBitmap || !meter) {
    return false;
  }
  ValidateBitmapPremultiplyState(pBitmap);
  fxcrt::WorkMeter::Shared shared(
      meter, pPage->GetDocument()->page_work_limits(), pPage->draw_tally());

  // The context is of the call, not of the page.
  CPDF_PageRenderContext context;
  context.work_ = meter;
#if defined(PDF_USE_SKIA)
  CFX_DIBitmap::ScopedPremultiplier scoped_premultiplier(pBitmap);
#endif
  context.device_ = CFX_RenderDevice::CreateForBitmap(
      std::move(pBitmap), /*backdrop_bitmap=*/nullptr,
      !!(flags & FPDF_REVERSE_BYTE_ORDER));
  if (!context.device_) {
    return false;
  }
  CPDFSDK_RenderPageWithContext(&context, pPage, start_x, start_y, size_x,
                                size_y, rotate, flags, /*color_scheme=*/nullptr,
                                /*need_to_restore=*/true, /*pause=*/nullptr);
  return !meter->cancelled() && !meter->stopped_by();
}

FPDF_EXPORT FPDF_BOOL FPDF_CALLCONV FPDFPage_PrepareAnnots(FPDF_PAGE page) {
  CPDF_Page* pPage = CPDFPageFromFPDFPage(page);
  if (!pPage) {
    return false;
  }
  pPage->SetSharedRenderContext(nullptr);
  fxcrt::WorkMeter::Scope work(pPage->StartRenderWork());
  auto list = std::make_unique<CPDF_AnnotList>(pPage);
  // Generates and parses each appearance that a render draws, under one
  // budget, so that the renders keep no form of their own.
  CPDF_RenderContext context(pPage->GetDocument(),
                             pPage->GetMutablePageResources(),
                             pPage->GetPageImageCache());
  for (bool printing : {false, true}) {
    // With no optional content, so also those that a layer hides now.
    list->DisplayAnnots(&context, CPDF_RenderOptions(), printing, CFX_Matrix(),
                        /*bShowWidget=*/false, /*generate_ap=*/true);
  }
  if (fxcrt::WorkMeter::Stopped()) {
    return false;
  }
  auto shared = std::make_unique<CPDF_PageRenderContext>();
  shared->annots_ = std::move(list);
  pPage->SetSharedRenderContext(std::move(shared));
  return true;
}

FPDF_EXPORT FPDF_TEXTPAGE FPDF_CALLCONV
FPDFText_LoadUnrotatedPage(FPDF_PAGE page, FPDF_WORK work) {
  CPDF_Page* pdf_page = CPDFPageFromFPDFPage(page);
  fxcrt::WorkMeter* meter = WorkMeterFromFPDFWork(work);
  if (!pdf_page || !meter) {
    return nullptr;
  }
  meter->Reset(pdf_page->GetDocument()->page_work_limits());
  fxcrt::WorkMeter::Scope scope(meter);
  CPDF_ViewerPreferences preferences(pdf_page->GetDocument());
  auto text_page = std::make_unique<CPDF_TextPage>(
      pdf_page, preferences.IsDirectionR2L(), /*unrotated=*/true);
  if (meter->cancelled()) {
    return nullptr;
  }
  return FPDFTextPageFromCPDFTextPage(text_page.release());
}
