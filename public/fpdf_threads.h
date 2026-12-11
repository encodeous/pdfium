// Copyright 2026 The PDFium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef PUBLIC_FPDF_THREADS_H_
#define PUBLIC_FPDF_THREADS_H_

// NOLINTNEXTLINE(build/include)
#include "fpdfview.h"

// Experimental API.
// Several threads can use one document at once. The embedder holds a
// reader-writer lock for each document around each call on the document, its
// pages and its objects. A thread that holds the lock does not take it again.
//
// The lock is shared for these calls. They run at once, also on one page:
// - The calls with a work: FPDF_LoadPageWithWork(),
//   FPDF_RenderPageBitmapWithWork(), FPDF_FFLDrawWithWork() and
//   FPDFText_LoadUnrotatedPage().
// - The reads of a page: FPDF_GetPageWidthF(), FPDF_GetPageHeightF(),
//   FPDF_GetPageBoundingBox(), FPDF_PageToDevice(), FPDFPage_GetRotation(),
//   FPDFPage_CountObjects(), FPDFPage_GetObject(),
//   FPDFPage_GetWorkLimitExceeded(), FPDFPage_GetAnnotCount(),
//   FPDFPage_GetAnnot() and FPDFPage_CloseAnnot().
// - The reads of an object: FPDFPageObj_Get*(), FPDFPageObj_Has*(),
//   FPDFPath_CountSegments(), FPDFPath_Get*(), FPDFPathSegment_Get*(),
//   FPDFClipPath_Count*(), FPDFClipPath_GetPathSegment(),
//   FPDFFormObj_CountObjects(), FPDFFormObj_GetObject(),
//   FPDFTextObj_CountCharCodes(),
//   FPDFTextObj_GetFont(), FPDFTextObj_GetFontSize(),
//   FPDFTextObj_GetTextRenderMode(), FPDFFont_Get*(), FPDFGlyphPath_*(),
//   FPDFImageObj_GetBitmap(), FPDFImageObj_GetImageDataRaw(),
//   FPDFImageObj_GetImageFilterCount(), FPDFImageObj_GetImageFilter() and
//   FPDFImageObj_GetImagePixelSize().
// - The reads of an annotation, a link, an action, a destination and the
//   outline: FPDFAnnot_GetSubtype(), FPDFAnnot_HasKey(), FPDFAnnot_GetRect(),
//   FPDFLink_Enumerate(), FPDFLink_GetAnnotRect(), FPDFLink_GetAction(),
//   FPDFAction_GetType(), FPDFAction_GetURIPath(),
//   FPDFDest_GetLocationInPage(), FPDFDest_GetView(),
//   FPDFBookmark_GetFirstChild(), FPDFBookmark_GetNextSibling(),
//   FPDFBookmark_GetTitle() and FPDFBookmark_GetAction().
// - The text: FPDFText_LoadPage(), FPDFText_CountChars(), FPDFText_Get*(),
//   FPDFText_Is*() and FPDFText_ClosePage().
// - FPDF_GetPageCount(), FPDF_GetSecurityHandlerRevision() and
//   FPDF_GetDocumentWork().
//
// The lock is exclusive for each other call. Some of them only read, but
// write to the document:
// - FPDF_LoadPage(), FPDF_GetPageSizeByIndexF() and
//   FPDFDest_GetDestPageIndex() walk the page tree.
// - FPDFLink_GetDest(), FPDFAction_GetDest() and FPDFBookmark_GetDest() can
//   repair a name tree.
// Others write:
// - FPDF_ClosePage(), FPDF_CloseDocument() and FPDFPage_PrepareAnnots().
// - Each edit, also an edit only in memory: FPDFPage_SetRotation(),
//   FPDFPageObj_SetIsActive() and FPDFPage_Flatten().
// - The settings of a document: FPDF_SetPageWorkLimits() and
//   FPDFText_SetTextOnlyFonts().
// - The form fill module: FPDFDOC_InitFormFillEnvironment(),
//   FPDFDOC_ExitFormFillEnvironment() and each FORM_*() call.
// - The draws with no work, such as FPDF_RenderPageBitmap() and
//   FPDF_FFLDraw(), and the saves, such as FPDF_SaveAsCopy().
//
// Some calls need no lock of a document:
// - The calls on a bitmap: FPDFBitmap_Create(), FPDFBitmap_CreateEx(),
//   FPDFBitmap_Destroy(), FPDFBitmap_FillRect(), FPDFBitmap_GetBuffer(),
//   FPDFBitmap_GetFormat(), FPDFBitmap_GetWidth(), FPDFBitmap_GetHeight() and
//   FPDFBitmap_GetStride(). They use no document.
// - The calls that open a document: FPDF_LoadDocument(),
//   FPDF_LoadMemDocument(), FPDF_LoadMemDocument64(),
//   FPDF_LoadCustomDocument() and FPDF_CreateNewDocument(). No other thread
//   has the document before they return.
//
// Before it takes the lock exclusive, the embedder cancels each work that a
// call under the shared lock uses (FPDFWork_Cancel()), so that the call ends
// soon. No thread can cancel a call with no work, so the exclusive lock waits
// for its end.
//
// One call at a time uses a bitmap, a text page or a work.
// FPDFText_CountRects() fills a cache of the text page.
//
// The draws with a work of one page that run at once,
// FPDF_RenderPageBitmapWithWork() and FPDF_FFLDrawWithWork(), count on one
// tally of the page. Together they stay within the limits of
// FPDF_SetPageWorkLimits(), as one draw of the page alone does. A draw whose
// count does not fit stops, and FPDFWork_GetLimitExceeded() reports the
// limit. A cancel stops only the call of its work.
//
// A decoded image that a draw keeps for the draws after it stays on the tally
// while a draw uses it. Only FPDFPage_PrepareAnnots() and
// FORM_OnAfterLoadPage() keep the appearances that they parse, under one
// budget. The draws of k pages at once stay within k times the limits.
//
// The bound needs FPDF_RENDER_LIMITEDIMAGECACHE on the draws, which holds the
// decodes that no draw uses to 100 MB. A load counts alone, because the page
// or the text page that it makes stays. FPDFImageObj_GetBitmap() counts alone
// too, because an object does not know its page, so each such call in flight
// can hold one more image budget.
//
// FPDF_InitLibrary(), FPDF_InitLibraryWithConfig(), FPDF_DestroyLibrary(),
// FPDF_SetSystemFontInfo() and FPDF_SetDefaultWorkLimits() run alone in the
// process. Calls on two documents run at once.
//
// The callbacks of the embedder:
// - PDFium calls FPDF_FILEACCESS::m_GetBlock() of a document on each thread
//   that calls on the document, one call at a time. The callback calls no
//   PDFium function.
// - The FPDF_SYSFONTINFO callbacks run under one lock of the process. The
//   first substitute font scans the system fonts while other threads wait.
// - The embedder calls the TimerCallback that FPDF_FORMFILLINFO::FFI_SetTimer()
//   gives with the lock of the document of the form exclusive, as for a
//   FORM_*() call. The timers of two documents fire at once. The callback
//   gets only the ID of the timer, so FFI_SetTimer() returns an ID that no
//   other live timer of the process has, also a timer of another form.
// - FPDF_FFLDrawWithWork() can call FPDF_FORMFILLINFO::FFI_OutputSelectedRect()
//   on its own thread, for a text field with a selection. Two draws can call
//   it at once.
// - The opens of two documents can call the handler of
//   FSDK_SetUnSpObjProcessHandler() at once.
//
// With AGG, text draws with the glyphs of FreeType on each platform, whatever
// the flags of a draw: on Apple, Core Graphics would make the platform font of
// a font that threads share with no lock. Skia without FPDF_NO_NATIVETEXT draws
// text of its own, with a typeface that it makes under the lock of the face.
//
// FPDF_GetLastError() gives the last error of the thread that asks.
// FPDF_GetDocumentWork() adds up the work of each thread.

typedef struct fpdf_work_t__* FPDF_WORK;

#ifdef __cplusplus
extern "C" {
#endif  // __cplusplus

// Experimental API.
// Function: FPDFWork_Create
//          Create a work: the meter of one call, which any thread can cancel.
// Return value:
//          A handle to the work. Destroy it with FPDFWork_Destroy().
// Comments:
//          A call counts its work on the work under the limits of
//          FPDF_SetPageWorkLimits(), from 0 at its start. One call at a time
//          uses a work.
FPDF_EXPORT FPDF_WORK FPDF_CALLCONV FPDFWork_Create();

// Experimental API.
// Function: FPDFWork_Cancel
//          Cancel the work, from any thread.
// Parameters:
//          work        -   Handle to the work.
// Comments:
//          The call that uses the work stops at its next check, and returns.
//          The cancel lasts: each later call that uses the work stops at once.
//          A cancel keeps nothing that it cut in a cache of the document. A
//          cancel is not a limit: FPDFWork_GetLimitExceeded() does not report
//          it.
FPDF_EXPORT void FPDF_CALLCONV FPDFWork_Cancel(FPDF_WORK work);

// Experimental API.
// Function: FPDFWork_GetLimitExceeded
//          Get the work limit that the last call of the work passed.
// Parameters:
//          work        -   Handle to the work.
// Return value:
//          FPDF_PAGE_WORK_NONE, or the FPDF_PAGE_WORK_* value of the limit.
// Comments:
//          Call it after the call that used the work returns, and before the
//          next call, which counts from 0 again.
FPDF_EXPORT int FPDF_CALLCONV FPDFWork_GetLimitExceeded(FPDF_WORK work);

// Experimental API.
// Function: FPDFWork_Destroy
//          Destroy a work.
// Parameters:
//          work        -   Handle to the work, or NULL.
// Comments:
//          Destroy a work only when no call uses it and no thread can still
//          cancel it.
FPDF_EXPORT void FPDF_CALLCONV FPDFWork_Destroy(FPDF_WORK work);

// Experimental API.
// Function: FPDF_LoadPageWithWork
//          Load a page, as FPDF_LoadPage() does, with a work that another
//          thread can cancel.
// Parameters:
//          document    -   Handle to the document.
//          page_index  -   Index number of the page. 0 for the first page.
//          work        -   Handle to a work.
// Return value:
//          A handle to the page, or NULL. On NULL, FPDF_GetLastError() gives
//          FPDF_ERR_PAGE when the document did not find the page yet, when
//          the index is out of range, or when the dictionary of the page has
//          no /Type or another /Type. FPDF_LoadPage() decides each of these
//          cases, under the exclusive lock, once. FPDF_GetLastError() gives
//          FPDF_ERR_SUCCESS when a cancel stopped the load, or when the
//          document or the work is NULL.
// Comments:
//          The document finds a page with a walk of its page tree, which
//          writes to the document. FPDF_LoadPage() and each other call that
//          takes a page index walk as far as the page, under the exclusive
//          lock. This call does not walk: load a page that the document did not
//          find yet with FPDF_LoadPage(). A walk reads the page tree only as
//          far as the page, so it suits a document that
//          FPDFAvail_GetDocument() loads in parts. A limit of
//          FPDF_SetPageWorkLimits() stops the parse, and the page then holds
//          a part of its content, as FPDFWork_GetLimitExceeded() reports.
FPDF_EXPORT FPDF_PAGE FPDF_CALLCONV
FPDF_LoadPageWithWork(FPDF_DOCUMENT document, int page_index, FPDF_WORK work);

// Experimental API.
// Function: FPDF_RenderPageBitmapWithWork
//          Render contents of a page to a bitmap, as FPDF_RenderPageBitmap()
//          does, with a work that another thread can cancel.
// Parameters:
//          bitmap      -   As for FPDF_RenderPageBitmap().
//          page        -   As for FPDF_RenderPageBitmap().
//          start_x     -   As for FPDF_RenderPageBitmap().
//          start_y     -   As for FPDF_RenderPageBitmap().
//          size_x      -   As for FPDF_RenderPageBitmap().
//          size_y      -   As for FPDF_RenderPageBitmap().
//          rotate      -   As for FPDF_RenderPageBitmap().
//          flags       -   As for FPDF_RenderPageBitmap(). With FPDF_ANNOT,
//                          it draws the annotations that
//                          FPDFPage_PrepareAnnots() kept, and none if the
//                          page has none.
//          work        -   Handle to a work.
// Return value:
//          TRUE when the render drew the page to its end. FALSE when a cancel
//          or a limit stopped it, and the bitmap then holds a part of the
//          page, or when an argument is not valid.
// Comments:
//          The render keeps its state in the call, not in the page, so
//          threads can render one page at once, each with its own work and
//          bitmap. The render writes nothing to the document.
//          FPDFPage_GetWorkLimitExceeded() does not report it.
FPDF_EXPORT FPDF_BOOL FPDF_CALLCONV
FPDF_RenderPageBitmapWithWork(FPDF_BITMAP bitmap,
                              FPDF_PAGE page,
                              int start_x,
                              int start_y,
                              int size_x,
                              int size_y,
                              int rotate,
                              int flags,
                              FPDF_WORK work);

// Experimental API.
// Function: FPDFPage_PrepareAnnots
//          Make the annotations of a page ready for renders with a work.
// Parameters:
//          page        -   Handle to the page.
// Return value:
//          TRUE when the page keeps its annotations. FALSE when a limit of
//          FPDF_SetPageWorkLimits() stopped the call, and the page then keeps
//          none, or when the page is not valid.
// Comments:
//          The call generates the missing appearances and writes them to the
//          document, as a render with FPDF_ANNOT does. It parses each
//          appearance, and the page keeps the result for the renders of
//          FPDF_RenderPageBitmapWithWork() with FPDF_ANNOT. These renders draw
//          no annotation of a page that has no prepare. Call it again after a
//          change of the page or of its annotations.
FPDF_EXPORT FPDF_BOOL FPDF_CALLCONV FPDFPage_PrepareAnnots(FPDF_PAGE page);

// Experimental API.
// Function: FPDF_FFLDrawWithWork
//          Draw the form fields of a page, as FPDF_FFLDraw() does, with a work
//          that another thread can cancel.
// Parameters:
//          hHandle     -   Handle to the form fill module, as returned by
//                          FPDFDOC_InitFormFillEnvironment().
//          bitmap      -   As for FPDF_FFLDraw().
//          page        -   As for FPDF_FFLDraw().
//          start_x     -   As for FPDF_FFLDraw().
//          start_y     -   As for FPDF_FFLDraw().
//          size_x      -   As for FPDF_FFLDraw().
//          size_y      -   As for FPDF_FFLDraw().
//          rotate      -   As for FPDF_FFLDraw().
//          flags       -   As for FPDF_FFLDraw().
//          work        -   Handle to a work.
// Return value:
//          TRUE when the call drew the fields to their end. FALSE when a cancel
//          or a limit stopped it, or when an argument is not valid.
// Comments:
//          The call draws a page only after FORM_OnAfterLoadPage() for it,
//          which parses the appearances of the fields. A field whose
//          appearance changed after that parses it again at each draw.
//          Threads can draw one page at once:
//          the draws of one page take turns, and other pages draw beside
//          them.
FPDF_EXPORT FPDF_BOOL FPDF_CALLCONV
FPDF_FFLDrawWithWork(FPDF_FORMHANDLE hHandle,
                     FPDF_BITMAP bitmap,
                     FPDF_PAGE page,
                     int start_x,
                     int start_y,
                     int size_x,
                     int size_y,
                     int rotate,
                     int flags,
                     FPDF_WORK work);

// Experimental API.
// Function: FPDFText_LoadUnrotatedPage
//          Load the text of a page, as FPDFText_LoadPage() does, as if the
//          page had no /Rotate, with a work that another thread can cancel.
// Parameters:
//          page        -   Handle to the page.
//          work        -   Handle to a work.
// Return value:
//          A handle to the text page, or NULL when a cancel stopped the load
//          or an argument is not valid. Close it with FPDFText_ClosePage().
// Comments:
//          The text page is that of FPDFText_LoadPage() after
//          FPDFPage_SetRotation() to 0, but the call writes nothing to the
//          page, so it runs under the shared lock.
FPDF_EXPORT FPDF_TEXTPAGE FPDF_CALLCONV
FPDFText_LoadUnrotatedPage(FPDF_PAGE page, FPDF_WORK work);

#ifdef __cplusplus
}  // extern "C"
#endif  // __cplusplus

#endif  // PUBLIC_FPDF_THREADS_H_
