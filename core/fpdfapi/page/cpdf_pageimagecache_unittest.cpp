// Copyright 2023 The PDFium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "core/fpdfapi/page/cpdf_pageimagecache.h"

#include <atomic>
#include <memory>
#include <string>
#include <utility>

#include "core/fpdfapi/page/cpdf_docpagedata.h"
#include "core/fpdfapi/page/cpdf_image.h"
#include "core/fpdfapi/page/cpdf_imageloader.h"
#include "core/fpdfapi/page/cpdf_imageobject.h"
#include "core/fpdfapi/page/cpdf_page.h"
#include "core/fpdfapi/page/cpdf_pagemodule.h"
#include "core/fpdfapi/page/test_with_page_module.h"
#include "core/fpdfapi/parser/cpdf_dictionary.h"
#include "core/fpdfapi/parser/cpdf_name.h"
#include "core/fpdfapi/parser/cpdf_number.h"
#include "core/fpdfapi/parser/cpdf_parser.h"
#include "core/fpdfapi/parser/cpdf_stream.h"
#include "core/fpdfapi/parser/cpdf_test_document.h"
#include "core/fpdfapi/render/cpdf_docrenderdata.h"
#include "core/fxcrt/cfx_fileaccess_stream.h"
#include "core/fxcrt/work_meter.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "testing/utils/path_service.h"

namespace pdfium {

using CPDFPageImageCacheTest = TestWithPageModule;

namespace {

// Draws `image` through the cache of `page`, as a render does.
std::unique_ptr<CPDF_ImageLoader> Draw(CPDF_Page* page,
                                       const CPDF_ImageObject* image,
                                       CPDF_ColorSpace::Family family,
                                       bool load_mask,
                                       const CFX_Size& size) {
  auto loader = std::make_unique<CPDF_ImageLoader>();
  bool should_continue = loader->Start(
      image, page->GetPageImageCache(), nullptr,
      page->GetMutablePageResources().Get(), true, family, load_mask, size);
  while (should_continue) {
    should_continue = loader->Continue(nullptr);
  }
  return loader;
}

}  // namespace

TEST_F(CPDFPageImageCacheTest, RenderBug1924) {
  // If you render a page with a JPEG2000 image as a thumbnail (small picture)
  // first, the image that gets cached has a low resolution. If you afterwards
  // render it full-size, you should get a larger image - the image cache will
  // be regenerate.
  {
    std::string file_path = PathService::GetTestFilePath("jpx_lzw.pdf");
    ASSERT_FALSE(file_path.empty());
    auto document =
        std::make_unique<CPDF_Document>(std::make_unique<CPDF_DocRenderData>(),
                                        std::make_unique<CPDF_DocPageData>());
    ASSERT_EQ(document->LoadDoc(
                  CFX_FileAccessStream::CreateFromFilename(file_path.c_str()),
                  nullptr),
              CPDF_Parser::SUCCESS);

    RetainPtr<CPDF_Dictionary> page_dict =
        document->GetMutablePageDictionary(0);
    ASSERT_TRUE(page_dict);
    auto page =
        pdfium::MakeRetain<CPDF_Page>(document.get(), std::move(page_dict));
    page->AddPageImageCache();
    page->ParseContent();

    CPDF_PageImageCache* page_image_cache = page->GetPageImageCache();
    ASSERT_TRUE(page_image_cache);

    CPDF_PageObject* page_obj = page->GetPageObjectByIndex(0);
    ASSERT_TRUE(page_obj);
    CPDF_ImageObject* image = page_obj->AsImage();
    ASSERT_TRUE(image);

    // Render with small scale.
    RetainPtr<CFX_DIBBase> bitmap_small =
        Draw(page.Get(), image, CPDF_ColorSpace::Family::kICCBased, false,
             {50, 50})
            ->GetBitmap();

    // And render with large scale.
    RetainPtr<CFX_DIBBase> bitmap_large =
        Draw(page.Get(), image, CPDF_ColorSpace::Family::kICCBased, false,
             {100, 100})
            ->GetBitmap();

    ASSERT_GT(bitmap_large->GetWidth(), bitmap_small->GetWidth());
    ASSERT_GT(bitmap_large->GetHeight(), bitmap_small->GetHeight());

    ASSERT_TRUE(page->AsPDFPage());
    page->AsPDFPage()->ClearView();
  }
}

TEST_F(CPDFPageImageCacheTest, RenderReducedDctThenFullSize) {
  // A DCTDecode (JPEG) image drawn small is decoded at reduced resolution via
  // libjpeg's scale_denom (like the JPEG2000 path above). If it is then drawn
  // larger, the cache must re-decode at a higher resolution rather than
  // upscaling the cached low-resolution bitmap. The image is 400x400 and a
  // multiple of the MCU size, so reduced decoding is allowed.
  std::string file_path = PathService::GetTestFilePath("jpeg_reduced_size.pdf");
  ASSERT_FALSE(file_path.empty());
  auto document =
      std::make_unique<CPDF_Document>(std::make_unique<CPDF_DocRenderData>(),
                                      std::make_unique<CPDF_DocPageData>());
  ASSERT_EQ(
      document->LoadDoc(
          CFX_FileAccessStream::CreateFromFilename(file_path.c_str()), nullptr),
      CPDF_Parser::SUCCESS);

  RetainPtr<CPDF_Dictionary> page_dict = document->GetMutablePageDictionary(0);
  ASSERT_TRUE(page_dict);
  auto page =
      pdfium::MakeRetain<CPDF_Page>(document.get(), std::move(page_dict));
  page->AddPageImageCache();
  page->ParseContent();

  CPDF_PageImageCache* page_image_cache = page->GetPageImageCache();
  ASSERT_TRUE(page_image_cache);

  CPDF_PageObject* page_obj = page->GetPageObjectByIndex(0);
  ASSERT_TRUE(page_obj);
  CPDF_ImageObject* image = page_obj->AsImage();
  ASSERT_TRUE(image);

  // Render with small scale: 400/50 -> 1/8, so a 50x50 bitmap.
  RetainPtr<CFX_DIBBase> bitmap_small =
      Draw(page.Get(), image, CPDF_ColorSpace::Family::kUnknown, false,
           {50, 50})
          ->GetBitmap();
  ASSERT_TRUE(bitmap_small);
  EXPECT_EQ(bitmap_small->GetWidth(), 50);
  EXPECT_EQ(bitmap_small->GetHeight(), 50);

  // Render with large scale: 400/100 -> 1/4, so a 100x100 bitmap. The cached
  // 50x50 bitmap is too small, so this forces a higher-resolution re-decode.
  RetainPtr<CFX_DIBBase> bitmap_large =
      Draw(page.Get(), image, CPDF_ColorSpace::Family::kUnknown, false,
           {100, 100})
          ->GetBitmap();
  ASSERT_TRUE(bitmap_large);

  EXPECT_EQ(bitmap_large->GetWidth(), 100);
  EXPECT_EQ(bitmap_large->GetHeight(), 100);

  ASSERT_TRUE(page->AsPDFPage());
  page->AsPDFPage()->ClearView();
}

TEST_F(CPDFPageImageCacheTest, RenderReducedDctWithSMask) {
  // The base image (DCTDecode) reduces when drawn small, but its soft mask is
  // always loaded at full resolution (StartLoadMaskDIB passes a zero max size).
  // The base and mask therefore have different dimensions; this exercises that
  // path and confirms both are produced without a dimension-mismatch failure.
  std::string file_path =
      PathService::GetTestFilePath("jpeg_reduced_size_with_smask.pdf");
  ASSERT_FALSE(file_path.empty());
  auto document =
      std::make_unique<CPDF_Document>(std::make_unique<CPDF_DocRenderData>(),
                                      std::make_unique<CPDF_DocPageData>());
  ASSERT_EQ(
      document->LoadDoc(
          CFX_FileAccessStream::CreateFromFilename(file_path.c_str()), nullptr),
      CPDF_Parser::SUCCESS);

  RetainPtr<CPDF_Dictionary> page_dict = document->GetMutablePageDictionary(0);
  ASSERT_TRUE(page_dict);
  auto page =
      pdfium::MakeRetain<CPDF_Page>(document.get(), std::move(page_dict));
  page->AddPageImageCache();
  page->ParseContent();

  CPDF_PageImageCache* page_image_cache = page->GetPageImageCache();
  ASSERT_TRUE(page_image_cache);

  CPDF_PageObject* page_obj = page->GetPageObjectByIndex(0);
  ASSERT_TRUE(page_obj);
  CPDF_ImageObject* image = page_obj->AsImage();
  ASSERT_TRUE(image);

  // Draw small so the 400x400 base is decoded at reduced resolution.
  std::unique_ptr<CPDF_ImageLoader> loader =
      Draw(page.Get(), image, CPDF_ColorSpace::Family::kUnknown,
           /*load_mask=*/true, {50, 50});
  RetainPtr<CFX_DIBBase> bitmap = loader->GetBitmap();
  RetainPtr<CFX_DIBBase> mask = loader->GetMask();
  ASSERT_TRUE(bitmap);
  ASSERT_TRUE(mask);

  // The base is reduced; the mask is loaded at full resolution. The compositor
  // scales each to the destination independently, so the differing sizes are
  // expected and handled.
  EXPECT_EQ(bitmap->GetWidth(), 50);
  EXPECT_EQ(bitmap->GetHeight(), 50);
  EXPECT_EQ(mask->GetWidth(), 400);
  EXPECT_EQ(mask->GetHeight(), 400);

  ASSERT_TRUE(page->AsPDFPage());
  page->AsPDFPage()->ClearView();
}

TEST_F(CPDFPageImageCacheTest, NonMcuAlignedDctIsNotReduced) {
  // Reduced-size decoding is only safe when the image dimensions are a multiple
  // of the MCU size (otherwise padded edge blocks would contaminate the
  // result). This 408x408 image is 4:2:0, so its MCU is 16x16 and 408 is not a
  // multiple of it (408 % 16 == 8), even though 408 % 8 == 0. Drawing it small
  // must therefore still decode it at full resolution rather than reducing it.
  std::string file_path =
      PathService::GetTestFilePath("jpeg_unaligned_no_reduce.pdf");
  ASSERT_FALSE(file_path.empty());
  auto document =
      std::make_unique<CPDF_Document>(std::make_unique<CPDF_DocRenderData>(),
                                      std::make_unique<CPDF_DocPageData>());
  ASSERT_EQ(
      document->LoadDoc(
          CFX_FileAccessStream::CreateFromFilename(file_path.c_str()), nullptr),
      CPDF_Parser::SUCCESS);

  RetainPtr<CPDF_Dictionary> page_dict = document->GetMutablePageDictionary(0);
  ASSERT_TRUE(page_dict);
  auto page =
      pdfium::MakeRetain<CPDF_Page>(document.get(), std::move(page_dict));
  page->AddPageImageCache();
  page->ParseContent();

  CPDF_PageImageCache* page_image_cache = page->GetPageImageCache();
  ASSERT_TRUE(page_image_cache);

  CPDF_PageObject* page_obj = page->GetPageObjectByIndex(0);
  ASSERT_TRUE(page_obj);
  CPDF_ImageObject* image = page_obj->AsImage();
  ASSERT_TRUE(image);

  // Draw small: an MCU-aligned image would be reduced here, but this one must
  // not be, so the decoded bitmap stays at the full 408x408.
  RetainPtr<CFX_DIBBase> bitmap =
      Draw(page.Get(), image, CPDF_ColorSpace::Family::kUnknown, false,
           {50, 50})
          ->GetBitmap();
  ASSERT_TRUE(bitmap);
  EXPECT_EQ(bitmap->GetWidth(), 408);
  EXPECT_EQ(bitmap->GetHeight(), 408);

  ASSERT_TRUE(page->AsPDFPage());
  page->AsPDFPage()->ClearView();
}

// Fork: a full-size decode is reused when the image is drawn into a bitmap
// larger than the image itself (a tile or page of a high-resolution render),
// instead of being decoded again on every render; a reduced decode is still
// replaced by a larger one.
TEST_F(CPDFPageImageCacheTest, FullSizeDecodeIsReusedForLargerBitmaps) {
  std::string file_path = PathService::GetTestFilePath("jpeg_reduced_size.pdf");
  ASSERT_FALSE(file_path.empty());
  auto document =
      std::make_unique<CPDF_Document>(std::make_unique<CPDF_DocRenderData>(),
                                      std::make_unique<CPDF_DocPageData>());
  ASSERT_EQ(
      document->LoadDoc(
          CFX_FileAccessStream::CreateFromFilename(file_path.c_str()), nullptr),
      CPDF_Parser::SUCCESS);

  RetainPtr<CPDF_Dictionary> page_dict = document->GetMutablePageDictionary(0);
  ASSERT_TRUE(page_dict);
  auto page =
      pdfium::MakeRetain<CPDF_Page>(document.get(), std::move(page_dict));
  page->AddPageImageCache();
  page->ParseContent();

  CPDF_PageImageCache* page_image_cache = page->GetPageImageCache();
  ASSERT_TRUE(page_image_cache);

  CPDF_PageObject* page_obj = page->GetPageObjectByIndex(0);
  ASSERT_TRUE(page_obj);
  CPDF_ImageObject* image = page_obj->AsImage();
  ASSERT_TRUE(image);

  auto draw = [&](const CFX_Size& size) {
    return Draw(page.Get(), image, CPDF_ColorSpace::Family::kUnknown, false,
                size)
        ->GetBitmap();
  };

  // Drawn small first: a reduced 50x50 decode.
  RetainPtr<CFX_DIBBase> reduced = draw({50, 50});
  ASSERT_TRUE(reduced);
  EXPECT_EQ(reduced->GetWidth(), 50);

  // Drawn larger than the 400x400 image: decoded again, at full size.
  RetainPtr<CFX_DIBBase> first = draw({800, 800});
  ASSERT_TRUE(first);
  EXPECT_EQ(first->GetWidth(), 400);
  EXPECT_EQ(first->GetHeight(), 400);

  // Drawn at that size, or any other, again: the same full-size decode.
  RetainPtr<CFX_DIBBase> second = draw({800, 800});
  EXPECT_EQ(first.Get(), second.Get());
  RetainPtr<CFX_DIBBase> third = draw({1600, 1200});
  EXPECT_EQ(first.Get(), third.Get());
  RetainPtr<CFX_DIBBase> fourth = draw({50, 50});
  EXPECT_EQ(first.Get(), fourth.Get());

  ASSERT_TRUE(page->AsPDFPage());
  page->AsPDFPage()->ClearView();
}

// The draws in flight share one decode, of one context. The cache keeps a
// huge decode only while a draw uses it.
TEST_F(CPDFPageImageCacheTest, DrawsShareADecodeOfOneContext) {
  CPDF_TestDocument document;
  document.CreateNewDoc();
  auto page =
      pdfium::MakeRetain<CPDF_Page>(&document, document.CreateNewPage(0));
  page->AddPageImageCache();
  auto make_image = [&](int side) {
    auto dict = document.New<CPDF_Dictionary>();
    dict->SetNewFor<CPDF_Name>("Type", "XObject");
    dict->SetNewFor<CPDF_Name>("Subtype", "Image");
    dict->SetNewFor<CPDF_Number>("Width", side);
    dict->SetNewFor<CPDF_Number>("Height", side);
    dict->SetNewFor<CPDF_Number>("BitsPerComponent", 8);
    dict->SetNewFor<CPDF_Name>("ColorSpace", "DeviceGray");
    auto stream = document.NewIndirect<CPDF_Stream>(
        DataVector<uint8_t>(side * side, 0x80), std::move(dict));
    auto object = std::make_unique<CPDF_ImageObject>();
    object->SetImage(
        pdfium::MakeRetain<CPDF_Image>(&document, stream->GetObjNum()));
    return object;
  };
  auto draw = [&](const CPDF_ImageObject* image,
                  CPDF_ColorSpace::Family family) {
    return Draw(page.Get(), image, family, false, {10000, 10000});
  };

  // A draw in another context decodes alone, and the decode of the first
  // context stays.
  std::unique_ptr<CPDF_ImageObject> small = make_image(16);
  RetainPtr<CFX_DIBBase> kept =
      draw(small.get(), CPDF_ColorSpace::Family::kUnknown)->GetBitmap();
  EXPECT_NE(
      kept,
      draw(small.get(), CPDF_ColorSpace::Family::kDeviceCMYK)->GetBitmap());
  EXPECT_EQ(kept,
            draw(small.get(), CPDF_ColorSpace::Family::kUnknown)->GetBitmap());

  // 7,810 lines of 7,810 bytes, past kHugeImageSize. The first draw counts
  // on the tally of the page. Its decode stays on the tally while a draw uses
  // it, also after the first draw ends.
  std::unique_ptr<CPDF_ImageObject> huge = make_image(7810);
  constexpr auto kGray = CPDF_ColorSpace::Family::kUnknown;
  const std::atomic<uint64_t>& tallied =
      (*page->draw_tally())[fxcrt::WorkMeter::kImageBytes];
  std::unique_ptr<CPDF_ImageLoader> first;
  {
    fxcrt::WorkMeter::Limits limits = {};
    limits[fxcrt::WorkMeter::kImageBytes] = 1u << 30;
    fxcrt::WorkMeter meter;
    fxcrt::WorkMeter::Shared shared(&meter, limits, page->draw_tally());
    fxcrt::WorkMeter::Scope scope(&meter);
    first = draw(huge.get(), kGray);
  }
  EXPECT_GE(tallied.load(), 7810u * 7810u);
  std::unique_ptr<CPDF_ImageLoader> second = draw(huge.get(), kGray);
  EXPECT_EQ(first->GetBitmap(), second->GetBitmap());
  first.reset();
  EXPECT_GE(tallied.load(), 7810u * 7810u);
  std::unique_ptr<CPDF_ImageLoader> third = draw(huge.get(), kGray);
  EXPECT_EQ(second->GetBitmap(), third->GetBitmap());
  RetainPtr<CFX_DIBBase> dropped = third->GetBitmap();
  second.reset();
  third.reset();
  EXPECT_EQ(0u, tallied.load());
  EXPECT_NE(dropped, draw(huge.get(), kGray)->GetBitmap());
}

}  // namespace pdfium
