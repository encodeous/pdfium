// Copyright 2015 The PDFium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <math.h>

#include <algorithm>
#include <array>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "build/build_config.h"
#include "core/fpdfapi/font/cpdf_font.h"
#include "core/fpdfapi/page/cpdf_docpagedata.h"
#include "core/fpdfapi/parser/cpdf_document.h"
#include "core/fxge/cfx_gemodule.h"
#include "fpdfsdk/cpdfsdk_helpers.h"
#include "fpdfsdk/fpdf_view_c_api_test.h"
#include "public/cpp/fpdf_scopers.h"
#include "public/fpdf_doc.h"
#include "public/fpdf_edit.h"
#include "public/fpdf_progressive.h"
#include "public/fpdfview.h"
#include "testing/embedder_test.h"
#include "testing/embedder_test_constants.h"
#include "testing/embedder_test_environment.h"
#include "testing/fx_string_testhelpers.h"
#include "testing/gmock/include/gmock/gmock.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "testing/utils/file_util.h"
#include "testing/utils/hash.h"
#include "testing/utils/path_service.h"

#if defined(PDF_USE_SKIA)
#include "third_party/skia/include/core/SkCanvas.h"           // nogncheck
#include "third_party/skia/include/core/SkColor.h"            // nogncheck
#include "third_party/skia/include/core/SkColorType.h"        // nogncheck
#include "third_party/skia/include/core/SkImage.h"            // nogncheck
#include "third_party/skia/include/core/SkImageInfo.h"        // nogncheck
#include "third_party/skia/include/core/SkPicture.h"          // nogncheck
#include "third_party/skia/include/core/SkPictureRecorder.h"  // nogncheck
#include "third_party/skia/include/core/SkRefCnt.h"           // nogncheck
#include "third_party/skia/include/core/SkSize.h"             // nogncheck
#include "third_party/skia/include/core/SkSurface.h"          // nogncheck
#endif  // defined(PDF_USE_SKIA)

namespace {

constexpr char kFirstAlternate[] = "FirstAlternate";
constexpr char kLastAlternate[] = "LastAlternate";

#if BUILDFLAG(IS_WIN)
const char kExpectedRectanglePostScript[] = R"(
save
/im/initmatrix load def
/n/newpath load def/m/moveto load def/l/lineto load def/c/curveto load def/h/closepath load def
/f/fill load def/F/eofill load def/s/stroke load def/W/clip load def/W*/eoclip load def
/rg/setrgbcolor load def/k/setcmykcolor load def
/J/setlinecap load def/j/setlinejoin load def/w/setlinewidth load def/M/setmiterlimit load def/d/setdash load def
/q/gsave load def/Q/grestore load def/iM/imagemask load def
/Tj/show load def/Ff/findfont load def/Fs/scalefont load def/Sf/setfont load def
/cm/concat load def/Cm/currentmatrix load def/mx/matrix load def/sm/setmatrix load def
0 300 m 0 0 l 200 0 l 200 300 l 0 300 l h W n
q
0 300 m 0 0 l 200 0 l 200 300 l 0 300 l h W n
q
0 J
[]0 d
0 j
1 w
10 M
mx Cm [1 0 0 -1 0 300]cm 0 290 m 10 290 l 10 300 l 0 300 l 0 290 l h 0 0 0 rg
q F Q s sm
mx Cm [1 0 0 -1 0 300]cm 10 150 m 60 150 l 60 180 l 10 180 l 10 150 l h q F Q s sm
mx Cm [1 0 0 -1 0 300]cm 190 290 m 200 290 l 200 300 l 190 300 l 190 290 l h 0 0 1 rg
q F Q 0 0 0 rg
s sm
mx Cm [1 0 0 -1 0 300]cm 70 232 m 120 232 l 120 262 l 70 262 l 70 232 l h 0 0 1 rg
q F Q 0 0 0 rg
s sm
mx Cm [1 0 0 -1 0 300]cm 190 0 m 200 0 l 200 10 l 190 10 l 190 0 l h 0 1 0 rg
q F Q 0 0 0 rg
s sm
mx Cm [1 0 0 -1 0 300]cm 130 150 m 180 150 l 180 180 l 130 180 l 130 150 l h 0 1 0 rg
q F Q 0 0 0 rg
s sm
mx Cm [1 0 0 -1 0 300]cm 0 0 m 10 0 l 10 10 l 0 10 l 0 0 l h 1 0 0 rg
q F Q 0 0 0 rg
s sm
mx Cm [1 0 0 -1 0 300]cm 70 67 m 120 67 l 120 97 l 70 97 l 70 67 l h 1 0 0 rg
q F Q 0 0 0 rg
s sm
Q
Q
Q

restore
)";
#endif  // BUILDFLAG(IS_WIN)

class MockDownloadHints final : public FX_DOWNLOADHINTS {
 public:
  static void SAddSegment(FX_DOWNLOADHINTS* pThis, size_t offset, size_t size) {
  }

  MockDownloadHints() {
    FX_DOWNLOADHINTS::version = 1;
    FX_DOWNLOADHINTS::AddSegment = SAddSegment;
  }

  ~MockDownloadHints() = default;
};

#if defined(PDF_USE_SKIA)
ScopedFPDFBitmap SkImageToPdfiumBitmap(const SkImage& image) {
  ScopedFPDFBitmap bitmap(
      FPDFBitmap_Create(image.width(), image.height(), /*alpha=*/1));
  if (!bitmap) {
    ADD_FAILURE() << "Could not create FPDF_BITMAP";
    return nullptr;
  }

  if (!image.readPixels(/*context=*/nullptr,
                        image.imageInfo().makeColorType(kBGRA_8888_SkColorType),
                        FPDFBitmap_GetBuffer(bitmap.get()),
                        FPDFBitmap_GetStride(bitmap.get()),
                        /*srcX=*/0, /*srcY=*/0)) {
    ADD_FAILURE() << "Could not read pixels from SkImage";
    return nullptr;
  }

  return bitmap;
}

ScopedFPDFBitmap SkPictureToPdfiumBitmap(sk_sp<SkPicture> picture,
                                         const SkISize& size) {
  sk_sp<SkSurface> surface =
      SkSurfaces::Raster(SkImageInfo::MakeN32Premul(size));
  if (!surface) {
    ADD_FAILURE() << "Could not create SkSurface";
    return nullptr;
  }

  surface->getCanvas()->clear(SK_ColorWHITE);
  surface->getCanvas()->drawPicture(picture);
  sk_sp<SkImage> image = surface->makeImageSnapshot();
  if (!image) {
    ADD_FAILURE() << "Could not snapshot SkSurface";
    return nullptr;
  }

  return SkImageToPdfiumBitmap(*image);
}
#endif  // defined(PDF_USE_SKIA)

}  // namespace

TEST(fpdf, CApiTest) {
  EXPECT_TRUE(CheckPDFiumCApi());
}

class FPDFViewEmbedderTest : public EmbedderTest {
 protected:
  void TestRenderPageBitmapWithMatrix(FPDF_PAGE page,
                                      int bitmap_width,
                                      int bitmap_height,
                                      const FS_MATRIX& matrix,
                                      const FS_RECTF& rect,
                                      std::string_view expectation_png_name) {
    ScopedFPDFBitmap bitmap(FPDFBitmap_Create(bitmap_width, bitmap_height, 0));
    EXPECT_TRUE(FPDFBitmap_FillRect(bitmap.get(), 0, 0, bitmap_width,
                                    bitmap_height, 0xFFFFFFFF));
    FPDF_RenderPageBitmapWithMatrix(bitmap.get(), page, &matrix, &rect, 0);
    CompareBitmapWithExpectationSuffix(bitmap.get(), expectation_png_name);
  }

  void TestRenderPageBitmapWithFlags(FPDF_PAGE page,
                                     int flags,
                                     std::string_view expectation_png_name) {
    ScopedFPDFBitmap bitmap = TestRenderPageBitmapWithFlagsImpl(page, flags);
    ASSERT_TRUE(bitmap);
    CompareBitmapWithExpectationSuffix(bitmap.get(), expectation_png_name);
  }

  void TestRenderPageBitmapWithInternalMemory(
      FPDF_PAGE page,
      int format,
      std::string_view expectation_png_name,
      bool fuzzy = false) {
    TestRenderPageBitmapWithInternalMemoryAndStride(
        page, format, /*bitmap_stride=*/0, expectation_png_name, fuzzy);
  }

  void TestRenderPageBitmapWithInternalMemoryAndStride(
      FPDF_PAGE page,
      int format,
      int bitmap_stride,
      std::string_view expectation_png_name,
      bool fuzzy = false) {
    int bitmap_width = static_cast<int>(FPDF_GetPageWidth(page));
    int bitmap_height = static_cast<int>(FPDF_GetPageHeight(page));
    int bytes_per_pixel = BytesPerPixelForFormat(format);
    EXPECT_NE(0, bytes_per_pixel);

    ScopedFPDFBitmap bitmap(FPDFBitmap_CreateEx(
        bitmap_width, bitmap_height, format, nullptr, bitmap_stride));
    ASSERT_TRUE(bitmap);
    RenderPageToBitmapAndCheck(page, bitmap.get(), expectation_png_name, fuzzy);
  }

  int GetBitmapStride(FPDF_PAGE page, int format) {
    int bitmap_width = static_cast<int>(FPDF_GetPageWidth(page));
    int bytes_per_pixel = BytesPerPixelForFormat(format);
    EXPECT_NE(0, bytes_per_pixel);

    int bitmap_stride = bytes_per_pixel * bitmap_width;
    return bitmap_stride;
  }

  void TestRenderPageBitmapWithExternalMemory(
      FPDF_PAGE page,
      int format,
      std::string_view expectation_png_name,
      bool fuzzy = false) {
    int bitmap_stride = GetBitmapStride(page, format);
    return TestRenderPageBitmapWithExternalMemoryImpl(
        page, format, bitmap_stride, expectation_png_name, fuzzy);
  }

  void TestRenderPageBitmapWithExternalMemoryAndNoStride(
      FPDF_PAGE page,
      int format,
      std::string_view expectation_png_name,
      bool fuzzy = false) {
    return TestRenderPageBitmapWithExternalMemoryImpl(
        page, format, /*bitmap_stride=*/0, expectation_png_name, fuzzy);
  }

#if defined(PDF_USE_SKIA)
  void TestRenderPageSkp(FPDF_PAGE page, std::string_view png_name) {
    int width = static_cast<int>(FPDF_GetPageWidth(page));
    int height = static_cast<int>(FPDF_GetPageHeight(page));

    sk_sp<SkPicture> picture;
    {
      auto recorder = std::make_unique<SkPictureRecorder>();
      recorder->beginRecording(width, height);

      FPDF_RenderPageSkia(
          FPDFSkiaCanvasFromSkCanvas(recorder->getRecordingCanvas()), page,
          width, height);
      picture = recorder->finishRecordingAsPicture();
      EXPECT_TRUE(picture);
    }

    ScopedFPDFBitmap bitmap = SkPictureToPdfiumBitmap(
        std::move(picture), SkISize::Make(width, height));
    CompareBitmapWithExpectationSuffix(bitmap.get(), png_name);
  }
#endif  // defined(PDF_USE_SKIA)

 private:
  ScopedFPDFBitmap TestRenderPageBitmapWithFlagsImpl(FPDF_PAGE page,
                                                     int flags) {
    int bitmap_width = static_cast<int>(FPDF_GetPageWidth(page));
    int bitmap_height = static_cast<int>(FPDF_GetPageHeight(page));
    ScopedFPDFBitmap bitmap(FPDFBitmap_Create(bitmap_width, bitmap_height, 0));
    if (!FPDFBitmap_FillRect(bitmap.get(), 0, 0, bitmap_width, bitmap_height,
                             0xFFFFFFFF)) {
      return nullptr;
    }
    FPDF_RenderPageBitmap(bitmap.get(), page, 0, 0, bitmap_width, bitmap_height,
                          0, flags);
    return bitmap;
  }

  void TestRenderPageBitmapWithExternalMemoryImpl(
      FPDF_PAGE page,
      int format,
      int bitmap_stride,
      std::string_view expectation_png_name,
      bool fuzzy = false) {
    int bitmap_width = static_cast<int>(FPDF_GetPageWidth(page));
    int bitmap_height = static_cast<int>(FPDF_GetPageHeight(page));

    std::vector<uint8_t> external_memory(bitmap_stride * bitmap_height);
    ScopedFPDFBitmap bitmap(FPDFBitmap_CreateEx(bitmap_width, bitmap_height,
                                                format, external_memory.data(),
                                                bitmap_stride));
    RenderPageToBitmapAndCheck(page, bitmap.get(), expectation_png_name, fuzzy);
  }

  void RenderPageToBitmap(FPDF_PAGE page, FPDF_BITMAP bitmap) {
    int bitmap_width = FPDFBitmap_GetWidth(bitmap);
    int bitmap_height = FPDFBitmap_GetHeight(bitmap);
    EXPECT_EQ(bitmap_width, static_cast<int>(FPDF_GetPageWidth(page)));
    EXPECT_EQ(bitmap_height, static_cast<int>(FPDF_GetPageHeight(page)));
    ASSERT_TRUE(FPDFBitmap_FillRect(bitmap, 0, 0, bitmap_width, bitmap_height,
                                    0xFFFFFFFF));
    FPDF_RenderPageBitmap(bitmap, page, 0, 0, bitmap_width, bitmap_height, 0,
                          FPDF_ANNOT);
  }
  void RenderPageToBitmapAndCheck(FPDF_PAGE page,
                                  FPDF_BITMAP bitmap,
                                  std::string_view expectation_png_name,
                                  bool fuzzy = false) {
    RenderPageToBitmap(page, bitmap);
    CompareBitmapWithExpectationSuffix(
        bitmap, expectation_png_name,
        fuzzy ? kFuzzyDiffOptions : kExactDiffOptions);
  }
};

// Test for conversion of a point in device coordinates to page coordinates
TEST_F(FPDFViewEmbedderTest, DeviceCoordinatesToPageCoordinates) {
  ASSERT_TRUE(OpenDocument("about_blank.pdf"));
  ScopedPage page = LoadScopedPage(0);
  EXPECT_TRUE(page);

  // Error tolerance for floating point comparison
  const double kTolerance = 0.0001;

  // Display bounds in device coordinates
  int start_x = 0;
  int start_y = 0;
  int size_x = 640;
  int size_y = 480;

  // Page Orientation normal
  int rotate = 0;

  // Device coordinate to be converted
  int device_x = 10;
  int device_y = 10;

  double page_x = 0.0;
  double page_y = 0.0;
  EXPECT_TRUE(FPDF_DeviceToPage(page.get(), start_x, start_y, size_x, size_y,
                                rotate, device_x, device_y, &page_x, &page_y));
  EXPECT_NEAR(9.5625, page_x, kTolerance);
  EXPECT_NEAR(775.5, page_y, kTolerance);

  // Rotate 90 degrees clockwise
  rotate = 1;
  EXPECT_TRUE(FPDF_DeviceToPage(page.get(), start_x, start_y, size_x, size_y,
                                rotate, device_x, device_y, &page_x, &page_y));
  EXPECT_NEAR(12.75, page_x, kTolerance);
  EXPECT_NEAR(12.375, page_y, kTolerance);

  // Rotate 180 degrees
  rotate = 2;
  EXPECT_TRUE(FPDF_DeviceToPage(page.get(), start_x, start_y, size_x, size_y,
                                rotate, device_x, device_y, &page_x, &page_y));
  EXPECT_NEAR(602.4374, page_x, kTolerance);
  EXPECT_NEAR(16.5, page_y, kTolerance);

  // Rotate 90 degrees counter-clockwise
  rotate = 3;
  EXPECT_TRUE(FPDF_DeviceToPage(page.get(), start_x, start_y, size_x, size_y,
                                rotate, device_x, device_y, &page_x, &page_y));
  EXPECT_NEAR(599.25, page_x, kTolerance);
  EXPECT_NEAR(779.625, page_y, kTolerance);

  // FPDF_DeviceToPage() converts |rotate| into legal rotation by taking
  // modulo by 4. A value of 4 is expected to be converted into 0 (normal
  // rotation)
  rotate = 4;
  EXPECT_TRUE(FPDF_DeviceToPage(page.get(), start_x, start_y, size_x, size_y,
                                rotate, device_x, device_y, &page_x, &page_y));
  EXPECT_NEAR(9.5625, page_x, kTolerance);
  EXPECT_NEAR(775.5, page_y, kTolerance);

  // FPDF_DeviceToPage returns untransformed coordinates if |rotate| % 4 is
  // negative.
  rotate = -1;
  EXPECT_TRUE(FPDF_DeviceToPage(page.get(), start_x, start_y, size_x, size_y,
                                rotate, device_x, device_y, &page_x, &page_y));
  EXPECT_NEAR(device_x, page_x, kTolerance);
  EXPECT_NEAR(device_y, page_y, kTolerance);

  // Negative case - invalid page
  page_x = 1234.0;
  page_y = 5678.0;
  EXPECT_FALSE(FPDF_DeviceToPage(nullptr, start_x, start_y, size_x, size_y,
                                 rotate, device_x, device_y, &page_x, &page_y));
  // Out parameters are expected to remain unchanged
  EXPECT_NEAR(1234.0, page_x, kTolerance);
  EXPECT_NEAR(5678.0, page_y, kTolerance);

  // Negative case - invalid output parameters
  EXPECT_FALSE(FPDF_DeviceToPage(page.get(), start_x, start_y, size_x, size_y,
                                 rotate, device_x, device_y, nullptr, nullptr));
}

// Test for conversion of a point in page coordinates to device coordinates.
TEST_F(FPDFViewEmbedderTest, PageCoordinatesToDeviceCoordinates) {
  ASSERT_TRUE(OpenDocument("about_blank.pdf"));
  ScopedPage page = LoadScopedPage(0);
  EXPECT_TRUE(page);

  // Display bounds in device coordinates
  int start_x = 0;
  int start_y = 0;
  int size_x = 640;
  int size_y = 480;

  // Page Orientation normal
  int rotate = 0;

  // Page coordinate to be converted
  double page_x = 9.0;
  double page_y = 775.0;

  int device_x = 0;
  int device_y = 0;
  EXPECT_TRUE(FPDF_PageToDevice(page.get(), start_x, start_y, size_x, size_y,
                                rotate, page_x, page_y, &device_x, &device_y));

  EXPECT_EQ(9, device_x);
  EXPECT_EQ(10, device_y);

  // Rotate 90 degrees clockwise
  rotate = 1;
  EXPECT_TRUE(FPDF_PageToDevice(page.get(), start_x, start_y, size_x, size_y,
                                rotate, page_x, page_y, &device_x, &device_y));
  EXPECT_EQ(626, device_x);
  EXPECT_EQ(7, device_y);

  // Rotate 180 degrees
  rotate = 2;
  EXPECT_TRUE(FPDF_PageToDevice(page.get(), start_x, start_y, size_x, size_y,
                                rotate, page_x, page_y, &device_x, &device_y));
  EXPECT_EQ(631, device_x);
  EXPECT_EQ(470, device_y);

  // Rotate 90 degrees counter-clockwise
  rotate = 3;
  EXPECT_TRUE(FPDF_PageToDevice(page.get(), start_x, start_y, size_x, size_y,
                                rotate, page_x, page_y, &device_x, &device_y));
  EXPECT_EQ(14, device_x);
  EXPECT_EQ(473, device_y);

  // FPDF_PageToDevice() converts |rotate| into legal rotation by taking
  // modulo by 4. A value of 4 is expected to be converted into 0 (normal
  // rotation)
  rotate = 4;
  EXPECT_TRUE(FPDF_PageToDevice(page.get(), start_x, start_y, size_x, size_y,
                                rotate, page_x, page_y, &device_x, &device_y));
  EXPECT_EQ(9, device_x);
  EXPECT_EQ(10, device_y);

  // FPDF_PageToDevice() returns untransformed coordinates if |rotate| % 4 is
  // negative.
  rotate = -1;
  EXPECT_TRUE(FPDF_PageToDevice(page.get(), start_x, start_y, size_x, size_y,
                                rotate, page_x, page_y, &device_x, &device_y));
  EXPECT_EQ(start_x, device_x);
  EXPECT_EQ(start_y, device_y);

  // Negative case - invalid page
  device_x = 1234;
  device_y = 5678;
  EXPECT_FALSE(FPDF_PageToDevice(nullptr, start_x, start_y, size_x, size_y,
                                 rotate, page_x, page_y, &device_x, &device_y));
  // Out parameters are expected to remain unchanged
  EXPECT_EQ(1234, device_x);
  EXPECT_EQ(5678, device_y);

  // Negative case - invalid output parameters
  EXPECT_FALSE(FPDF_PageToDevice(page.get(), start_x, start_y, size_x, size_y,
                                 rotate, page_x, page_y, nullptr, nullptr));
}

TEST_F(FPDFViewEmbedderTest, MultipleInitDestroy) {
  FPDF_InitLibrary();  // Redundant given SetUp() in environment, but safe.
  FPDF_InitLibrary();  // Doubly-redundant even, but safe.

  ASSERT_TRUE(OpenDocument("about_blank.pdf"));
  CloseDocument();
  CloseDocument();  // Redundant given above, but safe.
  CloseDocument();  // Doubly-redundant even, but safe.

  FPDF_DestroyLibrary();  // Doubly-Redundant even, but safe.
  FPDF_DestroyLibrary();  // Redundant given call to TearDown(), but safe.

  EmbedderTestEnvironment::GetInstance()->TearDown();
  EmbedderTestEnvironment::GetInstance()->SetUp();
}

TEST_F(FPDFViewEmbedderTest, RepeatedInitDestroy) {
  for (int i = 0; i < 4400; ++i) {
    if (!OpenDocument("about_blank.pdf")) {
      ADD_FAILURE();
    }
    CloseDocument();

    FPDF_DestroyLibrary();
    FPDF_InitLibrary();
  }

  // Puts the test environment back the way it was.
  EmbedderTestEnvironment::GetInstance()->TearDown();
  EmbedderTestEnvironment::GetInstance()->SetUp();
}

TEST_F(FPDFViewEmbedderTest, Document) {
  ASSERT_TRUE(OpenDocument("about_blank.pdf"));
  EXPECT_EQ(1, GetPageCount());
  EXPECT_EQ(0, GetFirstPageNum());

  int version;
  EXPECT_TRUE(FPDF_GetFileVersion(document(), &version));
  EXPECT_EQ(14, version);

  // 0xFFFFFFFF because no security handler present
  EXPECT_EQ(0xFFFFFFFF, FPDF_GetDocPermissions(document()));
  EXPECT_EQ(0xFFFFFFFF, FPDF_GetDocUserPermissions(document()));
  EXPECT_EQ(-1, FPDF_GetSecurityHandlerRevision(document()));
  CloseDocument();

  // Safe to open again and do the same things all over again.
  ASSERT_TRUE(OpenDocument("about_blank.pdf"));
  EXPECT_EQ(1, GetPageCount());
  EXPECT_EQ(0, GetFirstPageNum());

  version = 42;
  EXPECT_TRUE(FPDF_GetFileVersion(document(), &version));
  EXPECT_EQ(14, version);

  // 0xFFFFFFFF because no security handler present
  EXPECT_EQ(0xFFFFFFFF, FPDF_GetDocPermissions(document()));
  EXPECT_EQ(0xFFFFFFFF, FPDF_GetDocUserPermissions(document()));
  EXPECT_EQ(-1, FPDF_GetSecurityHandlerRevision(document()));
  // CloseDocument() called by TearDown().
}

TEST_F(FPDFViewEmbedderTest, LoadDocument64) {
  std::string file_path = PathService::GetTestFilePath("about_blank.pdf");
  ASSERT_FALSE(file_path.empty());

  std::vector<uint8_t> file_contents = GetFileContents(file_path.c_str());
  ASSERT_FALSE(file_contents.empty());
  ScopedFPDFDocument doc(FPDF_LoadMemDocument64(file_contents.data(),
                                                file_contents.size(), nullptr));
  ASSERT_TRUE(doc);

  int version;
  EXPECT_TRUE(FPDF_GetFileVersion(doc.get(), &version));
  EXPECT_EQ(14, version);
}

TEST_F(FPDFViewEmbedderTest, LoadNonexistentDocument) {
  FPDF_DOCUMENT doc = FPDF_LoadDocument("nonexistent_document.pdf", "");
  ASSERT_FALSE(doc);
  EXPECT_EQ(static_cast<int>(FPDF_GetLastError()), FPDF_ERR_FILE);
}

TEST_F(FPDFViewEmbedderTest, DocumentWithNoPageCount) {
  ASSERT_TRUE(OpenDocument("no_page_count.pdf"));
  ASSERT_EQ(6, FPDF_GetPageCount(document()));
}

TEST_F(FPDFViewEmbedderTest, DocumentWithEmptyPageTreeNode) {
  ASSERT_TRUE(OpenDocument("page_tree_empty_node.pdf"));
  ASSERT_EQ(2, FPDF_GetPageCount(document()));
}

// See https://crbug.com/42271445
TEST_F(FPDFViewEmbedderTest, EmptyDocument) {
  CreateEmptyDocument();
  {
    int version = 42;
    EXPECT_FALSE(FPDF_GetFileVersion(document(), &version));
    EXPECT_EQ(0, version);
  }
  EXPECT_EQ(0U, FPDF_GetDocPermissions(document()));
  EXPECT_EQ(-1, FPDF_GetSecurityHandlerRevision(document()));
  EXPECT_EQ(0, FPDF_GetPageCount(document()));
  EXPECT_TRUE(FPDF_VIEWERREF_GetPrintScaling(document()));
  EXPECT_EQ(1, FPDF_VIEWERREF_GetNumCopies(document()));
  EXPECT_EQ(DuplexUndefined, FPDF_VIEWERREF_GetDuplex(document()));

  char buf[100];
  EXPECT_EQ(0U, FPDF_VIEWERREF_GetName(document(), "foo", nullptr, 0));
  EXPECT_EQ(0U, FPDF_VIEWERREF_GetName(document(), "foo", buf, sizeof(buf)));
  EXPECT_EQ(0u, FPDF_CountNamedDests(document()));
}

TEST_F(FPDFViewEmbedderTest, SandboxDocument) {
  uint16_t buf[200];
  unsigned long len;

  CreateEmptyDocument();
  len = FPDF_GetMetaText(document(), "CreationDate", buf, sizeof(buf));
  EXPECT_GT(len, 2u);  // Not just "double NUL" end-of-string indicator.
  EXPECT_NE(0u, buf[0]);
  CloseDocument();

  FPDF_SetSandBoxPolicy(FPDF_POLICY_MACHINETIME_ACCESS, false);
  CreateEmptyDocument();
  len = FPDF_GetMetaText(document(), "CreationDate", buf, sizeof(buf));
  EXPECT_EQ(2u, len);  // Only a "double NUL" end-of-string indicator.
  EXPECT_EQ(0u, buf[0]);
  CloseDocument();

  static constexpr unsigned long kNoSuchPolicy = 102;
  FPDF_SetSandBoxPolicy(kNoSuchPolicy, true);
  CreateEmptyDocument();
  len = FPDF_GetMetaText(document(), "CreationDate", buf, sizeof(buf));
  EXPECT_EQ(2u, len);  // Only a "double NUL" end-of-string indicator.
  EXPECT_EQ(0u, buf[0]);
  CloseDocument();

  FPDF_SetSandBoxPolicy(FPDF_POLICY_MACHINETIME_ACCESS, true);
  CreateEmptyDocument();
  len = FPDF_GetMetaText(document(), "CreationDate", buf, sizeof(buf));
  EXPECT_GT(len, 2u);  // Not just "double NUL" end-of-string indicator.
  EXPECT_NE(0u, buf[0]);
  CloseDocument();
}

TEST_F(FPDFViewEmbedderTest, LinearizedDocument) {
  ASSERT_TRUE(OpenDocumentLinearized("feature_linearized_loading.pdf"));
  int version;
  EXPECT_TRUE(FPDF_GetFileVersion(document(), &version));
  EXPECT_EQ(16, version);
}

TEST_F(FPDFViewEmbedderTest, LoadCustomDocumentWithoutFileAccess) {
  EXPECT_FALSE(FPDF_LoadCustomDocument(nullptr, ""));
}

// See https://crbug.com/42270260
TEST_F(FPDFViewEmbedderTest, LoadCustomDocumentWithShortLivedFileAccess) {
  std::string file_contents_string;  // Must outlive |doc|.
  ScopedFPDFDocument doc;
  {
    // Read a PDF, and copy it into |file_contents_string|.
    std::string pdf_path = PathService::GetTestFilePath("rectangles.pdf");
    ASSERT_FALSE(pdf_path.empty());
    std::vector<uint8_t> file_contents = GetFileContents(pdf_path.c_str());
    ASSERT_FALSE(file_contents.empty());
    std::copy(file_contents.begin(), file_contents.end(),
              std::back_inserter(file_contents_string));

    // Define a FPDF_FILEACCESS object that will go out of scope, while the
    // loaded document in |doc| remains valid.
    FPDF_FILEACCESS file_access = {};
    file_access.m_FileLen = file_contents_string.size();
    file_access.m_GetBlock = GetBlockFromString;
    file_access.m_Param = &file_contents_string;
    doc.reset(FPDF_LoadCustomDocument(&file_access, nullptr));
    ASSERT_TRUE(doc);
  }

  // Now try to access |doc| and make sure it still works.
  ScopedFPDFPage page(FPDF_LoadPage(doc.get(), 0));
  ASSERT_TRUE(page);
  EXPECT_FLOAT_EQ(200.0f, FPDF_GetPageWidthF(page.get()));
  EXPECT_FLOAT_EQ(300.0f, FPDF_GetPageHeightF(page.get()));
}

TEST_F(FPDFViewEmbedderTest, Page) {
  ASSERT_TRUE(OpenDocument("about_blank.pdf"));
  ScopedPage page = LoadScopedPage(0);
  EXPECT_TRUE(page);

  EXPECT_FLOAT_EQ(612.0f, FPDF_GetPageWidthF(page.get()));
  EXPECT_FLOAT_EQ(792.0f, FPDF_GetPageHeightF(page.get()));

  FS_RECTF rect;
  EXPECT_TRUE(FPDF_GetPageBoundingBox(page.get(), &rect));
  EXPECT_EQ(0.0, rect.left);
  EXPECT_EQ(0.0, rect.bottom);
  EXPECT_EQ(612.0, rect.right);
  EXPECT_EQ(792.0, rect.top);

  // Null arguments return errors rather than crashing,
  EXPECT_EQ(0.0, FPDF_GetPageWidth(nullptr));
  EXPECT_EQ(0.0, FPDF_GetPageHeight(nullptr));
  EXPECT_FALSE(FPDF_GetPageBoundingBox(nullptr, &rect));
  EXPECT_FALSE(FPDF_GetPageBoundingBox(page.get(), nullptr));

  EXPECT_FALSE(LoadScopedPage(1));
}

TEST_F(FPDFViewEmbedderTest, ViewerRefDummy) {
  ASSERT_TRUE(OpenDocument("about_blank.pdf"));
  EXPECT_TRUE(FPDF_VIEWERREF_GetPrintScaling(document()));
  EXPECT_EQ(1, FPDF_VIEWERREF_GetNumCopies(document()));
  EXPECT_EQ(DuplexUndefined, FPDF_VIEWERREF_GetDuplex(document()));

  char buf[100];
  EXPECT_EQ(0U, FPDF_VIEWERREF_GetName(document(), "foo", nullptr, 0));
  EXPECT_EQ(0U, FPDF_VIEWERREF_GetName(document(), "foo", buf, sizeof(buf)));

  FPDF_PAGERANGE page_range = FPDF_VIEWERREF_GetPrintPageRange(document());
  EXPECT_FALSE(page_range);
  EXPECT_EQ(0U, FPDF_VIEWERREF_GetPrintPageRangeCount(page_range));
  EXPECT_EQ(-1, FPDF_VIEWERREF_GetPrintPageRangeElement(page_range, 0));
  EXPECT_EQ(-1, FPDF_VIEWERREF_GetPrintPageRangeElement(page_range, 1));
}

TEST_F(FPDFViewEmbedderTest, ViewerRef) {
  ASSERT_TRUE(OpenDocument("viewer_ref.pdf"));
  EXPECT_TRUE(FPDF_VIEWERREF_GetPrintScaling(document()));
  EXPECT_EQ(5, FPDF_VIEWERREF_GetNumCopies(document()));
  EXPECT_EQ(DuplexUndefined, FPDF_VIEWERREF_GetDuplex(document()));

  // Test some corner cases.
  char buf[100];
  EXPECT_EQ(0U, FPDF_VIEWERREF_GetName(document(), "", buf, sizeof(buf)));
  EXPECT_EQ(0U, FPDF_VIEWERREF_GetName(document(), "foo", nullptr, 0));
  EXPECT_EQ(0U, FPDF_VIEWERREF_GetName(document(), "foo", buf, sizeof(buf)));

  // Make sure |buf| does not get written into when it appears to be too small.
  // NOLINTNEXTLINE(runtime/printf)
  UNSAFE_TODO(strcpy(buf, "ABCD"));
  EXPECT_EQ(4U, FPDF_VIEWERREF_GetName(document(), "Foo", buf, 1));
  EXPECT_STREQ("ABCD", buf);

  // Note "Foo" is a different key from "foo".
  EXPECT_EQ(4U, FPDF_VIEWERREF_GetName(document(), "Foo", nullptr, 0));
  ASSERT_EQ(4U, FPDF_VIEWERREF_GetName(document(), "Foo", buf, sizeof(buf)));
  EXPECT_STREQ("foo", buf);

  // Try to retrieve a boolean and an integer.
  EXPECT_EQ(
      0U, FPDF_VIEWERREF_GetName(document(), "HideToolbar", buf, sizeof(buf)));
  EXPECT_EQ(0U,
            FPDF_VIEWERREF_GetName(document(), "NumCopies", buf, sizeof(buf)));

  // Try more valid cases.
  ASSERT_EQ(4U,
            FPDF_VIEWERREF_GetName(document(), "Direction", buf, sizeof(buf)));
  EXPECT_STREQ("R2L", buf);
  ASSERT_EQ(8U,
            FPDF_VIEWERREF_GetName(document(), "ViewArea", buf, sizeof(buf)));
  EXPECT_STREQ("CropBox", buf);

  FPDF_PAGERANGE page_range = FPDF_VIEWERREF_GetPrintPageRange(document());
  EXPECT_TRUE(page_range);
  EXPECT_EQ(4U, FPDF_VIEWERREF_GetPrintPageRangeCount(page_range));
  EXPECT_EQ(0, FPDF_VIEWERREF_GetPrintPageRangeElement(page_range, 0));
  EXPECT_EQ(2, FPDF_VIEWERREF_GetPrintPageRangeElement(page_range, 1));
  EXPECT_EQ(4, FPDF_VIEWERREF_GetPrintPageRangeElement(page_range, 2));
  EXPECT_EQ(4, FPDF_VIEWERREF_GetPrintPageRangeElement(page_range, 3));
  EXPECT_EQ(-1, FPDF_VIEWERREF_GetPrintPageRangeElement(page_range, 4));
}

TEST_F(FPDFViewEmbedderTest, NamedDests) {
  ASSERT_TRUE(OpenDocument("named_dests.pdf"));
  EXPECT_EQ(6u, FPDF_CountNamedDests(document()));

  long buffer_size;
  char fixed_buffer[512];
  FPDF_DEST dest;

  // Query the size of the first item.
  buffer_size = 2000000;  // Absurdly large, check not used for this case.
  dest = FPDF_GetNamedDest(document(), 0, nullptr, &buffer_size);
  EXPECT_TRUE(dest);
  EXPECT_EQ(12, buffer_size);

  // Try to retrieve the first item with too small a buffer.
  buffer_size = 10;
  dest = FPDF_GetNamedDest(document(), 0, fixed_buffer, &buffer_size);
  EXPECT_TRUE(dest);
  EXPECT_EQ(-1, buffer_size);

  // Try to retrieve the first item with correctly sized buffer. Item is
  // taken from Dests NameTree in named_dests.pdf.
  buffer_size = 12;
  dest = FPDF_GetNamedDest(document(), 0, fixed_buffer, &buffer_size);
  EXPECT_TRUE(dest);
  EXPECT_EQ(12, buffer_size);
  EXPECT_EQ("First",
            GetPlatformString(reinterpret_cast<FPDF_WIDESTRING>(fixed_buffer)));

  // Try to retrieve the second item with ample buffer. Item is taken
  // from Dests NameTree but has a sub-dictionary in named_dests.pdf.
  buffer_size = sizeof(fixed_buffer);
  dest = FPDF_GetNamedDest(document(), 1, fixed_buffer, &buffer_size);
  EXPECT_TRUE(dest);
  EXPECT_EQ(10, buffer_size);
  EXPECT_EQ("Next",
            GetPlatformString(reinterpret_cast<FPDF_WIDESTRING>(fixed_buffer)));

  // Try to retrieve third item with ample buffer. Item is taken
  // from Dests NameTree but has a bad sub-dictionary in named_dests.pdf.
  // in named_dests.pdf).
  buffer_size = sizeof(fixed_buffer);
  dest = FPDF_GetNamedDest(document(), 2, fixed_buffer, &buffer_size);
  EXPECT_FALSE(dest);
  EXPECT_EQ(sizeof(fixed_buffer),
            static_cast<size_t>(buffer_size));  // unmodified.

  // Try to retrieve the forth item with ample buffer. Item is taken
  // from Dests NameTree but has a vale of the wrong type in named_dests.pdf.
  buffer_size = sizeof(fixed_buffer);
  dest = FPDF_GetNamedDest(document(), 3, fixed_buffer, &buffer_size);
  EXPECT_FALSE(dest);
  EXPECT_EQ(sizeof(fixed_buffer),
            static_cast<size_t>(buffer_size));  // unmodified.

  // Try to retrieve fifth item with ample buffer. Item taken from the
  // old-style Dests dictionary object in named_dests.pdf.
  buffer_size = sizeof(fixed_buffer);
  dest = FPDF_GetNamedDest(document(), 4, fixed_buffer, &buffer_size);
  EXPECT_TRUE(dest);
  EXPECT_EQ(30, buffer_size);
  EXPECT_EQ(kFirstAlternate,
            GetPlatformString(reinterpret_cast<FPDF_WIDESTRING>(fixed_buffer)));

  // Try to retrieve sixth item with ample buffer. Item istaken from the
  // old-style Dests dictionary object but has a sub-dictionary in
  // named_dests.pdf.
  buffer_size = sizeof(fixed_buffer);
  dest = FPDF_GetNamedDest(document(), 5, fixed_buffer, &buffer_size);
  EXPECT_TRUE(dest);
  EXPECT_EQ(28, buffer_size);
  EXPECT_EQ(kLastAlternate,
            GetPlatformString(reinterpret_cast<FPDF_WIDESTRING>(fixed_buffer)));

  // Try to retrieve non-existent item with ample buffer.
  buffer_size = sizeof(fixed_buffer);
  dest = FPDF_GetNamedDest(document(), 6, fixed_buffer, &buffer_size);
  EXPECT_FALSE(dest);
  EXPECT_EQ(sizeof(fixed_buffer),
            static_cast<size_t>(buffer_size));  // unmodified.

  // Try to underflow/overflow the integer index.
  buffer_size = sizeof(fixed_buffer);
  dest = FPDF_GetNamedDest(document(), std::numeric_limits<int>::max(),
                           fixed_buffer, &buffer_size);
  EXPECT_FALSE(dest);
  EXPECT_EQ(sizeof(fixed_buffer),
            static_cast<size_t>(buffer_size));  // unmodified.

  buffer_size = sizeof(fixed_buffer);
  dest = FPDF_GetNamedDest(document(), std::numeric_limits<int>::min(),
                           fixed_buffer, &buffer_size);
  EXPECT_FALSE(dest);
  EXPECT_EQ(sizeof(fixed_buffer),
            static_cast<size_t>(buffer_size));  // unmodified.

  buffer_size = sizeof(fixed_buffer);
  dest = FPDF_GetNamedDest(document(), -1, fixed_buffer, &buffer_size);
  EXPECT_FALSE(dest);
  EXPECT_EQ(sizeof(fixed_buffer),
            static_cast<size_t>(buffer_size));  // unmodified.
}

TEST_F(FPDFViewEmbedderTest, NamedDestsByName) {
  ASSERT_TRUE(OpenDocument("named_dests.pdf"));

  // Null pointer returns nullptr.
  FPDF_DEST dest = FPDF_GetNamedDestByName(document(), nullptr);
  EXPECT_FALSE(dest);

  // Empty string returns nullptr.
  dest = FPDF_GetNamedDestByName(document(), "");
  EXPECT_FALSE(dest);

  // Item from Dests NameTree.
  dest = FPDF_GetNamedDestByName(document(), "First");
  EXPECT_TRUE(dest);

  long ignore_len = 0;
  FPDF_DEST dest_by_index =
      FPDF_GetNamedDest(document(), 0, nullptr, &ignore_len);
  EXPECT_EQ(dest_by_index, dest);

  // Item from Dests dictionary.
  dest = FPDF_GetNamedDestByName(document(), kFirstAlternate);
  EXPECT_TRUE(dest);

  ignore_len = 0;
  dest_by_index = FPDF_GetNamedDest(document(), 4, nullptr, &ignore_len);
  EXPECT_EQ(dest_by_index, dest);

  // Bad value type for item from Dests NameTree array.
  dest = FPDF_GetNamedDestByName(document(), "WrongType");
  EXPECT_FALSE(dest);

  // No such destination in either Dest NameTree or dictionary.
  dest = FPDF_GetNamedDestByName(document(), "Bogus");
  EXPECT_FALSE(dest);
}

TEST_F(FPDFViewEmbedderTest, NamedDestsOldStyle) {
  ASSERT_TRUE(OpenDocument("named_dests_old_style.pdf"));
  EXPECT_EQ(2u, FPDF_CountNamedDests(document()));

  // Test bad parameters.
  EXPECT_FALSE(FPDF_GetNamedDestByName(document(), nullptr));
  EXPECT_FALSE(FPDF_GetNamedDestByName(document(), ""));
  EXPECT_FALSE(FPDF_GetNamedDestByName(document(), "NoSuchName"));

  // These should return a valid destination.
  EXPECT_TRUE(FPDF_GetNamedDestByName(document(), kFirstAlternate));
  EXPECT_TRUE(FPDF_GetNamedDestByName(document(), kLastAlternate));

  char buffer[512];
  static constexpr long kBufferSize = sizeof(buffer);
  long size = kBufferSize;

  // Test bad indices.
  EXPECT_FALSE(FPDF_GetNamedDest(document(), -1, buffer, &size));
  EXPECT_EQ(kBufferSize, size);
  size = kBufferSize;
  EXPECT_FALSE(FPDF_GetNamedDest(document(), 2, buffer, &size));
  EXPECT_EQ(kBufferSize, size);

  // These should return a valid destination.
  size = kBufferSize;
  ASSERT_TRUE(FPDF_GetNamedDest(document(), 0, buffer, &size));
  ASSERT_EQ(static_cast<int>(sizeof(kFirstAlternate) * 2), size);
  EXPECT_EQ(kFirstAlternate,
            GetPlatformString(reinterpret_cast<FPDF_WIDESTRING>(buffer)));
  size = kBufferSize;
  ASSERT_TRUE(FPDF_GetNamedDest(document(), 1, buffer, &size));
  ASSERT_EQ(static_cast<int>(sizeof(kLastAlternate) * 2), size);
  EXPECT_EQ(kLastAlternate,
            GetPlatformString(reinterpret_cast<FPDF_WIDESTRING>(buffer)));
}

TEST_F(FPDFViewEmbedderTest, NamedDestsOldStyleIndirect) {
  ASSERT_TRUE(OpenDocument("named_dests_old_style_indirect.pdf"));
  EXPECT_EQ(3u, FPDF_CountNamedDests(document()));

  static constexpr char kIndirectArray[] = "IndirectArray";
  static constexpr char kIndirectDangling[] = "IndirectDangling";
  static constexpr char kIndirectDict[] = "IndirectDict";

  char buffer[512];
  static constexpr long kBufferSize = sizeof(buffer);
  long size = kBufferSize;

  // The first entry is an indirect destination array for the second page.
  // Looking it up by index must give the same destination as by name.
  FPDF_DEST dest = FPDF_GetNamedDestByName(document(), kIndirectArray);
  ASSERT_TRUE(dest);
  EXPECT_EQ(1, FPDFDest_GetDestPageIndex(document(), dest));
  EXPECT_EQ(dest, FPDF_GetNamedDest(document(), 0, nullptr, &size));
  ASSERT_EQ(static_cast<int>(sizeof(kIndirectArray) * 2), size);
  ASSERT_EQ(dest, FPDF_GetNamedDest(document(), 0, buffer, &size));
  ASSERT_EQ(static_cast<int>(sizeof(kIndirectArray) * 2), size);
  EXPECT_EQ(kIndirectArray,
            GetPlatformString(reinterpret_cast<FPDF_WIDESTRING>(buffer)));

  // The second entry is a dangling reference, so neither lookup finds a
  // destination, and FPDF_GetNamedDest() does not report the name.
  EXPECT_FALSE(FPDF_GetNamedDestByName(document(), kIndirectDangling));
  size = kBufferSize;
  EXPECT_FALSE(FPDF_GetNamedDest(document(), 1, nullptr, &size));
  EXPECT_EQ(0, size);
  static constexpr char kPattern = 'X';
  std::ranges::fill(buffer, kPattern);
  size = kBufferSize;
  EXPECT_FALSE(FPDF_GetNamedDest(document(), 1, buffer, &size));
  EXPECT_EQ(kBufferSize, size);  // unmodified.
  EXPECT_THAT(buffer, testing::Each(kPattern));

  // The third entry is an indirect destination dictionary, whose /D array is
  // for the third page.
  dest = FPDF_GetNamedDestByName(document(), kIndirectDict);
  ASSERT_TRUE(dest);
  EXPECT_EQ(2, FPDFDest_GetDestPageIndex(document(), dest));
  size = kBufferSize;
  EXPECT_EQ(dest, FPDF_GetNamedDest(document(), 2, nullptr, &size));
  ASSERT_EQ(static_cast<int>(sizeof(kIndirectDict) * 2), size);
  ASSERT_EQ(dest, FPDF_GetNamedDest(document(), 2, buffer, &size));
  ASSERT_EQ(static_cast<int>(sizeof(kIndirectDict) * 2), size);
  EXPECT_EQ(kIndirectDict,
            GetPlatformString(reinterpret_cast<FPDF_WIDESTRING>(buffer)));
}

// The following tests pass if the document opens without crashing.
TEST_F(FPDFViewEmbedderTest, Crasher113) {
  ASSERT_TRUE(OpenDocument("bug_113.pdf"));
}

TEST_F(FPDFViewEmbedderTest, Crasher451830) {
  // Document is damaged and can't be opened.
  EXPECT_FALSE(OpenDocument("bug_451830.pdf"));
}

TEST_F(FPDFViewEmbedderTest, Crasher452455) {
  ASSERT_TRUE(OpenDocument("bug_452455.pdf"));
  ScopedPage page = LoadScopedPage(0);
  EXPECT_TRUE(page);
}

TEST_F(FPDFViewEmbedderTest, Crasher454695) {
  // Document is damaged and can't be opened.
  EXPECT_FALSE(OpenDocument("bug_454695.pdf"));
}

TEST_F(FPDFViewEmbedderTest, Crasher572871) {
  ASSERT_TRUE(OpenDocument("bug_572871.pdf"));
}

// It tests that document can still be loaded even the trailer has no 'Size'
// field if other information is right.
TEST_F(FPDFViewEmbedderTest, Failed213) {
  ASSERT_TRUE(OpenDocument("bug_213.pdf"));
}

// The following tests pass if the document opens without infinite looping.
TEST_F(FPDFViewEmbedderTest, Hang298) {
  EXPECT_FALSE(OpenDocument("bug_298.pdf"));
}

TEST_F(FPDFViewEmbedderTest, Crasher773229) {
  ASSERT_TRUE(OpenDocument("bug_773229.pdf"));
}

// Test if the document opens without infinite looping.
// Previously this test will hang in a loop inside LoadAllCrossRefV4. After
// the fix, LoadAllCrossRefV4 will return false after detecting a cross
// reference loop. Cross references will be rebuilt successfully.
TEST_F(FPDFViewEmbedderTest, CrossRefV4Loop) {
  ASSERT_TRUE(OpenDocument("bug_xrefv4_loop.pdf"));
  MockDownloadHints hints;

  // Make sure calling FPDFAvail_IsDocAvail() on this file does not infinite
  // loop either. See bug 875.
  int ret = PDF_DATA_NOTAVAIL;
  while (ret == PDF_DATA_NOTAVAIL) {
    ret = FPDFAvail_IsDocAvail(avail(), &hints);
  }
  EXPECT_EQ(PDF_DATA_AVAIL, ret);
}

// The test should pass when circular references to ParseIndirectObject will not
// cause infinite loop.
TEST_F(FPDFViewEmbedderTest, Hang343) {
  EXPECT_FALSE(OpenDocument("bug_343.pdf"));
}

// The test should pass when the absence of 'Contents' field in a signature
// dictionary will not cause an infinite loop in CPDF_SyntaxParser::GetObject().
TEST_F(FPDFViewEmbedderTest, Hang344) {
  EXPECT_FALSE(OpenDocument("bug_344.pdf"));
}

// The test should pass when there is no infinite recursion in
// CPDF_SyntaxParser::GetString().
TEST_F(FPDFViewEmbedderTest, Hang355) {
  EXPECT_FALSE(OpenDocument("bug_355.pdf"));
}
// The test should pass even when the file has circular references to pages.
TEST_F(FPDFViewEmbedderTest, Hang360) {
  EXPECT_FALSE(OpenDocument("bug_360.pdf"));
}

// Deliberately damaged version of linearized.pdf with bad data in the shared
// object hint table.
TEST_F(FPDFViewEmbedderTest, Hang1055) {
  ASSERT_TRUE(OpenDocumentLinearized("linearized_bug_1055.pdf"));
  int version;
  EXPECT_TRUE(FPDF_GetFileVersion(document(), &version));
  EXPECT_EQ(16, version);
}

TEST_F(FPDFViewEmbedderTest, FPDFRenderPageBitmapWithMatrix) {
  constexpr char kClippedRectanglesBasename[] = "rectangles_clipped";
  constexpr char kRectanglesTopLeftBasename[] = "rectangles_top_left";
  constexpr char kRotated90ClockwiseBasename[] = "rectangles_clockwise_90";
  constexpr char kRotated180ClockwiseBasename[] = "rectangles_clockwise_180";
  constexpr char kRotated270ClockwiseBasename[] = "rectangles_clockwise_270";
  constexpr char kMirrorHoriBasename[] = "rectangles_mirrored_horizontal";
  constexpr char kMirrorVertBasename[] = "rectangles_mirrored_vertical";
  constexpr char kLargerTopLeftQuarterBasename[] = "rectangles_large_top_left";
  constexpr char kLargerRotatedDiagonalBasename[] =
      "rectangles_large_rotated_diagonal";
  constexpr char kTileBasename[] = "rectangles_tile";
  constexpr char kHoriStretchedBasename[] = "rectangles_stretched_horizontal";
  constexpr char kLargerBasename[] = "rectangles_larger";
  constexpr char kLargerClippedBasename[] = "rectangles_clipped_larger";
  constexpr char kLargerRotatedBasename[] = "rectangles_rotated_larger";
  constexpr char kLargerRotatedLandscapeBasename[] =
      "rectangles_landscape_rotated_larger";

  ASSERT_TRUE(OpenDocument("rectangles.pdf"));
  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);
  const float page_width = FPDF_GetPageWidthF(page.get());
  const float page_height = FPDF_GetPageHeightF(page.get());
  EXPECT_FLOAT_EQ(200, page_width);
  EXPECT_FLOAT_EQ(300, page_height);

  ScopedFPDFBitmap bitmap = RenderLoadedPage(page.get());
  CompareBitmapWithExpectationSuffix(bitmap.get(), pdfium::kRectanglesPng);

  FS_RECTF page_rect{0, 0, page_width, page_height};

  // Try rendering with an identity matrix. The output should be the same as
  // the RenderLoadedPage() output.
  FS_MATRIX identity_matrix{1, 0, 0, 1, 0, 0};
  TestRenderPageBitmapWithMatrix(page.get(), page_width, page_height,
                                 identity_matrix, page_rect,
                                 pdfium::kRectanglesPng);

  // Again render with an identity matrix but with a smaller clipping rect.
  FS_RECTF middle_of_page_rect{page_width / 4, page_height / 4,
                               page_width * 3 / 4, page_height * 3 / 4};
  TestRenderPageBitmapWithMatrix(page.get(), page_width, page_height,
                                 identity_matrix, middle_of_page_rect,
                                 kClippedRectanglesBasename);

  // Now render again with the image scaled smaller.
  FS_MATRIX half_scale_matrix{0.5, 0, 0, 0.5, 0, 0};
  TestRenderPageBitmapWithMatrix(page.get(), page_width, page_height,
                                 half_scale_matrix, page_rect,
                                 kRectanglesTopLeftBasename);

  // Now render again with the image scaled larger horizontally (the right half
  // will be clipped).
  FS_MATRIX stretch_x_matrix{2, 0, 0, 1, 0, 0};
  TestRenderPageBitmapWithMatrix(page.get(), page_width, page_height,
                                 stretch_x_matrix, page_rect,
                                 kHoriStretchedBasename);

  // Try a 90 degree rotation clockwise but with the same bitmap size, so part
  // will be clipped.
  FS_MATRIX rotate_90_matrix{0, 1, -1, 0, page_width, 0};
  TestRenderPageBitmapWithMatrix(page.get(), page_width, page_height,
                                 rotate_90_matrix, page_rect,
                                 kRotated90ClockwiseBasename);

  // 180 degree rotation clockwise.
  FS_MATRIX rotate_180_matrix{-1, 0, 0, -1, page_width, page_height};
  TestRenderPageBitmapWithMatrix(page.get(), page_width, page_height,
                                 rotate_180_matrix, page_rect,
                                 kRotated180ClockwiseBasename);

  // 270 degree rotation clockwise.
  FS_MATRIX rotate_270_matrix{0, -1, 1, 0, 0, page_width};
  TestRenderPageBitmapWithMatrix(page.get(), page_width, page_height,
                                 rotate_270_matrix, page_rect,
                                 kRotated270ClockwiseBasename);

  // Mirror horizontally.
  FS_MATRIX mirror_hori_matrix{-1, 0, 0, 1, page_width, 0};
  TestRenderPageBitmapWithMatrix(page.get(), page_width, page_height,
                                 mirror_hori_matrix, page_rect,
                                 kMirrorHoriBasename);

  // Mirror vertically.
  FS_MATRIX mirror_vert_matrix{1, 0, 0, -1, 0, page_height};
  TestRenderPageBitmapWithMatrix(page.get(), page_width, page_height,
                                 mirror_vert_matrix, page_rect,
                                 kMirrorVertBasename);

  // Tests rendering to a larger bitmap
  const float bitmap_width = page_width * 2;
  const float bitmap_height = page_height * 2;

  // Render using an identity matrix and the whole bitmap area as clipping rect.
  FS_RECTF bitmap_rect{0, 0, bitmap_width, bitmap_height};
  TestRenderPageBitmapWithMatrix(page.get(), bitmap_width, bitmap_height,
                                 identity_matrix, bitmap_rect,
                                 kLargerTopLeftQuarterBasename);

  // Render using a scaling matrix to fill the larger bitmap.
  FS_MATRIX double_scale_matrix{2, 0, 0, 2, 0, 0};
  TestRenderPageBitmapWithMatrix(page.get(), bitmap_width, bitmap_height,
                                 double_scale_matrix, bitmap_rect,
                                 kLargerBasename);

  // Render the larger image again but with clipping.
  FS_RECTF middle_of_bitmap_rect{bitmap_width / 4, bitmap_height / 4,
                                 bitmap_width * 3 / 4, bitmap_height * 3 / 4};
  TestRenderPageBitmapWithMatrix(page.get(), bitmap_width, bitmap_height,
                                 double_scale_matrix, middle_of_bitmap_rect,
                                 kLargerClippedBasename);

  // On the larger bitmap, try a 90 degree rotation but with the same bitmap
  // size, so part will be clipped.
  FS_MATRIX rotate_90_scale_2_matrix{0, 2, -2, 0, bitmap_width, 0};
  TestRenderPageBitmapWithMatrix(page.get(), bitmap_width, bitmap_height,
                                 rotate_90_scale_2_matrix, bitmap_rect,
                                 kLargerRotatedBasename);

  // On the larger bitmap, apply 90 degree rotation to a bitmap with the
  // appropriate dimensions.
  const float landscape_bitmap_width = bitmap_height;
  const float landscape_bitmap_height = bitmap_width;
  FS_RECTF landscape_bitmap_rect{0, 0, landscape_bitmap_width,
                                 landscape_bitmap_height};
  FS_MATRIX landscape_rotate_90_scale_2_matrix{
      0, 2, -2, 0, landscape_bitmap_width, 0};
  TestRenderPageBitmapWithMatrix(
      page.get(), landscape_bitmap_width, landscape_bitmap_height,
      landscape_rotate_90_scale_2_matrix, landscape_bitmap_rect,
      kLargerRotatedLandscapeBasename);

  // On the larger bitmap, apply 45 degree rotation to a bitmap with the
  // appropriate dimensions.
  const float sqrt2 = 1.41421356f;
  const float diagonal_bitmap_size =
      ceil((bitmap_width + bitmap_height) / sqrt2);
  FS_RECTF diagonal_bitmap_rect{0, 0, diagonal_bitmap_size,
                                diagonal_bitmap_size};
  FS_MATRIX rotate_45_scale_2_matrix{
      sqrt2, sqrt2, -sqrt2, sqrt2, bitmap_height / sqrt2, 0};
  TestRenderPageBitmapWithMatrix(page.get(), diagonal_bitmap_size,
                                 diagonal_bitmap_size, rotate_45_scale_2_matrix,
                                 diagonal_bitmap_rect,
                                 kLargerRotatedDiagonalBasename);

  // Render the (2, 1) tile of the page (third column, second row) when the page
  // is divided in 50x50 pixel tiles. The tile is scaled by a factor of 7.
  const float scale = 7.0;
  const int tile_size = 50;
  const int tile_x = 2;
  const int tile_y = 1;
  float tile_bitmap_size = scale * tile_size;
  FS_RECTF tile_bitmap_rect{0, 0, tile_bitmap_size, tile_bitmap_size};
  FS_MATRIX tile_2_1_matrix{scale,
                            0,
                            0,
                            scale,
                            -tile_x * tile_bitmap_size,
                            -tile_y * tile_bitmap_size};
  TestRenderPageBitmapWithMatrix(page.get(), tile_bitmap_size, tile_bitmap_size,
                                 tile_2_1_matrix, tile_bitmap_rect,
                                 kTileBasename);
}

TEST_F(FPDFViewEmbedderTest, FPDFGetPageSizeByIndexF) {
  ASSERT_TRUE(OpenDocument("rectangles.pdf"));

  FS_SIZEF size;
  EXPECT_FALSE(FPDF_GetPageSizeByIndexF(nullptr, 0, &size));
  EXPECT_FALSE(FPDF_GetPageSizeByIndexF(document(), 0, nullptr));

  // Page -1 doesn't exist.
  EXPECT_FALSE(FPDF_GetPageSizeByIndexF(document(), -1, &size));

  // Page 1 doesn't exist.
  EXPECT_FALSE(FPDF_GetPageSizeByIndexF(document(), 1, &size));

  // Page 0 exists.
  EXPECT_TRUE(FPDF_GetPageSizeByIndexF(document(), 0, &size));
  EXPECT_FLOAT_EQ(200.0f, size.width);
  EXPECT_FLOAT_EQ(300.0f, size.height);

  CPDF_Document* doc = CPDFDocumentFromFPDFDocument(document());
#ifdef PDF_ENABLE_XFA
  // TODO(tsepez): XFA must obtain this size without parsing.
  EXPECT_EQ(1u, doc->GetParsedPageCountForTesting());
#else   // PDF_ENABLE_XFA
  EXPECT_EQ(0u, doc->GetParsedPageCountForTesting());
#endif  // PDF_ENABLE_XFA

  // Double-check against values from when page is actually parsed.
  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);
  EXPECT_FLOAT_EQ(size.width, FPDF_GetPageWidthF(page.get()));
  EXPECT_FLOAT_EQ(size.height, FPDF_GetPageHeightF(page.get()));
  EXPECT_EQ(1u, doc->GetParsedPageCountForTesting());
}

// The expression of the layer /A names itself three times, so a read of each
// name would take 3^33 steps. /B names one array two times.
TEST_F(FPDFViewEmbedderTest, OptionalContentReadsEachExpressionOnce) {
  auto hash_of = [](const std::string& content) {
    const std::string file =
        "%PDF-1.7\n"
        "1 0 obj\n<< /Type /Catalog /Pages 2 0 R /OCProperties "
        "<< /OCGs [8 0 R] /D << /OFF [8 0 R] >> >> >>\nendobj\n"
        "2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n"
        "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 20 20] "
        "/Contents 4 0 R /Resources << /Properties "
        "<< /A 5 0 R /B 7 0 R >> >> >>\nendobj\n"
        "4 0 obj\n<< /Length " +
        std::to_string(content.size()) + " >>\nstream\n" + content +
        "\nendstream\nendobj\n"
        "5 0 obj\n<< /Type /OCMD /VE 6 0 R >>\nendobj\n"
        "6 0 obj\n[/Or 6 0 R 6 0 R 6 0 R]\nendobj\n"
        "7 0 obj\n<< /Type /OCMD /VE [/And 9 0 R 9 0 R] >>\nendobj\n"
        "8 0 obj\n<< /Type /OCG /Name (Off) >>\nendobj\n"
        "9 0 obj\n[/Not 8 0 R]\nendobj\n"
        "trailer\n<< /Root 1 0 R >>\n";
    ScopedFPDFDocument doc(
        FPDF_LoadMemDocument64(file.data(), file.size(), nullptr));
    ScopedFPDFPage page(FPDF_LoadPage(doc.get(), 0));
    return HashBitmap(RenderPage(page.get()).get());
  };
  const std::string blue = "0 0 1 rg 10 0 10 20 re f";
  EXPECT_NE(hash_of(""), hash_of(blue));
  EXPECT_EQ(hash_of(blue), hash_of("/OC /A BDC 1 0 0 rg 0 0 10 20 re f EMC "
                                   "/OC /B BDC " +
                                   blue + " EMC"));
}

// Each entry of /Configs names one dictionary, and its /Intent is not for the
// view. So a read of the intent at each entry would take 10^10 steps, and /D
// counts.
TEST_F(FPDFViewEmbedderTest, OptionalContentReadsEachIntentOnce) {
  auto hash_of = [](const std::string& content) {
    constexpr int kCount = 100000;
    std::string configs;
    std::string intents;
    for (int i = 0; i < kCount; ++i) {
      configs += "6 0 R ";
      intents += "/A ";
    }
    const std::string file =
        "%PDF-1.7\n"
        "1 0 obj\n<< /Type /Catalog /Pages 2 0 R /OCProperties "
        "<< /OCGs [5 0 R] /D << /OFF [5 0 R] >> /Configs [" +
        configs +
        "] >> >>\nendobj\n"
        "2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n"
        "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 20 20] "
        "/Contents 4 0 R /Resources << /Properties << /A 5 0 R >> >> >>\n"
        "endobj\n"
        "4 0 obj\n<< /Length " +
        std::to_string(content.size()) + " >>\nstream\n" + content +
        "\nendstream\nendobj\n"
        "5 0 obj\n<< /Type /OCG /Name (Off) >>\nendobj\n"
        "6 0 obj\n<< /Intent 7 0 R >>\nendobj\n"
        "7 0 obj\n[" + intents + "]\nendobj\n"
        "trailer\n<< /Root 1 0 R >>\n";
    ScopedFPDFDocument doc(
        FPDF_LoadMemDocument64(file.data(), file.size(), nullptr));
    ScopedFPDFPage page(FPDF_LoadPage(doc.get(), 0));
    return HashBitmap(RenderPage(page.get()).get());
  };
  const std::string red = "1 0 0 rg 0 0 10 20 re f";
  EXPECT_NE(hash_of(""), hash_of(red));
  EXPECT_EQ(hash_of(""), hash_of("/OC /A BDC " + red + " EMC"));
}

// Column 0 to 15 give each policy with each list of groups. In the last column,
// each form field has a membership dictionary of its own. They name one long
// list, so a read of the list for each field would take 10^9 steps.
TEST_F(FPDFViewEmbedderTest, OptionalContentReadsEachListOnce) {
  auto column = [](int i) { return std::to_string(i) + " 0 1 20 re f "; };
  auto hash_of = [](const std::string& content, int fields) {
    std::string refs;
    std::string objects;
    for (int i = 0; i < fields; ++i) {
      const std::string number = std::to_string(100 + i);
      refs += number + " 0 R ";
      objects += number +
                 " 0 obj\n<< /Type /Annot /Subtype /Widget /FT /Tx /T (a" +
                 number +
                 ") /Rect [19 0 20 20] /F 4 /AP << /N 8 0 R >> "
                 "/OC << /Type /OCMD /P /AllOff /OCGs 14 0 R >> >>\nendobj\n";
    }
    std::string properties;
    int marks = 0;
    for (const char* policy : {"AnyOn", "AnyOff", "AllOn", "AllOff"}) {
      for (int list = 10; list < 14; ++list) {
        properties += "/L" + std::to_string(marks++) + " << /Type /OCMD /P /" +
                      policy + " /OCGs " + std::to_string(list) + " 0 R >> ";
      }
    }
    std::string long_list;
    for (int i = 0; fields && i < 500000; ++i) {
      long_list += "5 0 R ";
    }
    const std::string file =
        "%PDF-1.7\n"
        "1 0 obj\n<< /Type /Catalog /Pages 2 0 R /AcroForm << /Fields [" +
        refs +
        "] >> /OCProperties << /OCGs [5 0 R 6 0 R] /D << /OFF [5 0 R] >> >> "
        ">>\nendobj\n"
        "2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n"
        "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 20 20] "
        "/Contents 4 0 R /Annots [" + refs +
        "] /Resources << /Properties << " + properties +
        ">> >> >>\nendobj\n"
        "4 0 obj\n<< /Length " +
        std::to_string(content.size()) + " >>\nstream\n" + content +
        "\nendstream\nendobj\n"
        "5 0 obj\n<< /Type /OCG /Name (Off) >>\nendobj\n"
        "6 0 obj\n<< /Type /OCG /Name (On) >>\nendobj\n"
        "8 0 obj\n<< /Type /XObject /Subtype /Form /BBox [0 0 1 20] "
        "/Length 22 >>\nstream\n1 0 0 rg 0 0 1 20 re f\nendstream\nendobj\n"
        "10 0 obj\n[5 0 R]\nendobj\n"
        "11 0 obj\n[6 0 R]\nendobj\n"
        "12 0 obj\n[5 0 R 6 0 R]\nendobj\n"
        "13 0 obj\n[null]\nendobj\n"
        "14 0 obj\n[" + long_list + "]\nendobj\n" + objects +
        "trailer\n<< /Root 1 0 R >>\n";
    ScopedFPDFDocument doc(
        FPDF_LoadMemDocument64(file.data(), file.size(), nullptr));
    FPDF_FORMFILLINFO form_info = {};
    form_info.version = 1;
    ScopedFPDFFormHandle form(
        FPDFDOC_InitFormFillEnvironment(doc.get(), &form_info));
    ScopedFPDFPage page(FPDF_LoadPage(doc.get(), 0));
    FORM_OnAfterLoadPage(page.get(), form.get());
    const std::string hash = HashBitmap(
        RenderPageWithFlags(page.get(), form.get(), FPDF_ANNOT).get());
    FORM_OnBeforeClosePage(page.get(), form.get());
    return hash;
  };

  constexpr std::string_view kVisible = "0111101101011001";
  std::string marked;
  std::string expected;
  for (int i = 0; i < 16; ++i) {
    marked += "/OC /L" + std::to_string(i) + " BDC " + column(i) + "EMC ";
    if (kVisible[i] == '1') {
      expected += column(i);
    }
  }
  EXPECT_EQ(hash_of(expected + "1 0 0 rg " + column(19), 0),
            hash_of(marked, 2000));
}

TEST_F(FPDFViewEmbedderTest, OptionalContentStates) {
  // Each group has a column of its own.
  auto hash_of = [](std::string_view columns, const std::string& config) {
    std::string content;
    std::string groups;
    for (char name : columns) {
      const std::string letter(1, name);
      content += "/OC /" + letter + " BDC " +
                 std::to_string(2 * (name - 'A')) + " 0 1 20 re f EMC ";
    }
    for (int i = 0; i < 6; ++i) {
      groups += std::to_string(5 + i) +
                " 0 obj\n<< /Type /OCG /Name (a) >>\nendobj\n";
    }
    const std::string file =
        "%PDF-1.7\n"
        "1 0 obj\n<< /Type /Catalog /Pages 2 0 R /OCProperties << /OCGs "
        "[5 0 R 6 0 R 7 0 R 8 0 R 9 0 R] /D << " +
        config +
        " >> >> >>\nendobj\n"
        "2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n"
        "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 20 20] "
        "/Contents 4 0 R /Resources << /Properties << /A 5 0 R /B 6 0 R "
        "/C 7 0 R /D 8 0 R /E 9 0 R /F 10 0 R >> >> >>\nendobj\n"
        "4 0 obj\n<< /Length " +
        std::to_string(content.size()) + " >>\nstream\n" + content +
        "\nendstream\nendobj\n" + groups +
        "trailer\n<< /Root 1 0 R >>\n";
    ScopedFPDFDocument doc(
        FPDF_LoadMemDocument64(file.data(), file.size(), nullptr));
    ScopedFPDFPage page(FPDF_LoadPage(doc.get(), 0));
    return HashBitmap(RenderPage(page.get()).get());
  };
  // /OFF counts more than /ON, the last entry of /AS counts more than both,
  // and the document does not list F.
  const std::string on = "/View << /ViewState /ON >>";
  const std::string off = "/View << /ViewState /OFF >>";
  EXPECT_EQ(hash_of("ADEF", ""),
            hash_of("ABCDEF",
                    "/ON [6 0 R] /OFF [6 0 R 7 0 R 8 0 R 10 0 R] /AS ["
                    "<< /Event /View /OCGs [8 0 R 9 0 R 7 0 R] " + on + " >> "
                    "<< /Event /View /OCGs [7 0 R] " + off + " >> "
                    "<< /Event /Print /OCGs [5 0 R] " + off + " >>]"));
  EXPECT_EQ(hash_of("BF", ""),
            hash_of("ABCDEF", "/BaseState /OFF /ON [6 0 R]"));
}

// A file with no cross-reference data, which the document rebuilds. The object 5
// stands two times, and an object stream holds the objects 7 and 8.
TEST_F(FPDFViewEmbedderTest, GetObjectPlaces) {
  const std::string objects =
      "%PDF-1.7\n"
      "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n"
      "2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n"
      "3 1 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 9 9] >>\nendobj\n"
      "5 0 obj\n(old)\nendobj\n"
      "5 0 obj\n(new)\nendobj\n"
      "6 0 obj\n<< /Type /ObjStm /N 2 /First 8 /Length 11 >>\nstream\n"
      "8 0 7 2 1 2\nendstream\nendobj\n";
  const std::string file = objects + "trailer\n<< /Root 1 0 R /Info 5 0 R >>\n";
  ScopedFPDFDocument doc(
      FPDF_LoadMemDocument64(file.data(), file.size(), nullptr));
  ASSERT_TRUE(doc);

  unsigned int root = 0;
  unsigned int info = 0;
  FPDF_BOOL rebuilt = false;
  EXPECT_FALSE(FPDF_GetFileTable(nullptr, &root, &info, &rebuilt));
  EXPECT_FALSE(FPDF_GetFileTable(doc.get(), nullptr, &info, &rebuilt));
  ASSERT_TRUE(FPDF_GetFileTable(doc.get(), &root, &info, &rebuilt));
  EXPECT_EQ(1u, root);
  EXPECT_EQ(5u, info);
  EXPECT_TRUE(rebuilt);

  std::array<FPDF_OBJECT_PLACE, 8> places = {};
  EXPECT_EQ(0u, FPDF_GetObjectPlaces(nullptr, 0, places.data(), 8));
  EXPECT_EQ(0u, FPDF_GetObjectPlaces(doc.get(), 0, nullptr, 8));
  EXPECT_EQ(0u, FPDF_GetObjectPlaces(doc.get(), 9, places.data(), 8));
  // The places in two parts.
  ASSERT_EQ(3u, FPDF_GetObjectPlaces(doc.get(), 0, places.data(), 3));
  EXPECT_EQ(0u, places[3].number);
  ASSERT_EQ(4u, FPDF_GetObjectPlaces(doc.get(), 4, &places[3], 5));

  EXPECT_EQ(1u, places[0].number);
  EXPECT_EQ(static_cast<unsigned int>(FPDF_PLACE_IN_FILE), places[0].type);
  EXPECT_EQ(file.find("1 0 obj"), places[0].place);
  EXPECT_EQ(3u, places[2].number);
  EXPECT_EQ(1u, places[2].generation);
  EXPECT_EQ(file.find("3 1 obj"), places[2].place);
  // The last definition counts.
  EXPECT_EQ(5u, places[3].number);
  EXPECT_EQ(file.rfind("5 0 obj"), places[3].place);
  EXPECT_EQ(7u, places[5].number);
  EXPECT_EQ(static_cast<unsigned int>(FPDF_PLACE_IN_STREAM), places[5].type);
  EXPECT_EQ(6u, places[5].stream);
  EXPECT_EQ(1u, places[5].place);
  EXPECT_EQ(8u, places[6].number);
  EXPECT_EQ(6u, places[6].stream);
  EXPECT_EQ(0u, places[6].place);
}

// The cross-reference data is right in form, and it does not list the root of
// the page tree. The document reads the catalog before it rebuilds the file.
TEST_F(FPDFViewEmbedderTest, GetFileTableTellsALateRebuild) {
  for (const bool lists_pages : {true, false}) {
    std::string file =
        "%PDF-1.7\n"
        "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n"
        "2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n"
        "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 9 9] >>\nendobj\n";
    const size_t start = file.size();
    file += "xref\n0 4\n0000000000 65535 f \n";
    for (int number = 1; number <= 3; ++number) {
      const size_t place = file.find(std::to_string(number) + " 0 obj");
      std::string digits = std::to_string(place);
      digits.insert(0, 10 - digits.size(), '0');
      const bool in_use = number != 2 || lists_pages;
      file += digits + " 00000 " + (in_use ? "n" : "f") + " \n";
    }
    file += "trailer\n<< /Size 4 /Root 1 0 R >>\nstartxref\n" +
            std::to_string(start) + "\n%%EOF\n";
    ScopedFPDFDocument doc(
        FPDF_LoadMemDocument64(file.data(), file.size(), nullptr));
    ASSERT_TRUE(doc);

    unsigned int root = 0;
    unsigned int info = 0;
    FPDF_BOOL rebuilt = false;
    ASSERT_TRUE(FPDF_GetFileTable(doc.get(), &root, &info, &rebuilt));
    EXPECT_EQ(1u, root);
    EXPECT_EQ(0u, info);
    EXPECT_EQ(!lists_pages, !!rebuilt);
  }
}

TEST_F(FPDFViewEmbedderTest, FPDFGetPageSizeByIndex) {
  ASSERT_TRUE(OpenDocument("rectangles.pdf"));

  double width = 0;
  double height = 0;

  EXPECT_FALSE(FPDF_GetPageSizeByIndex(nullptr, 0, &width, &height));
  EXPECT_FALSE(FPDF_GetPageSizeByIndex(document(), 0, nullptr, &height));
  EXPECT_FALSE(FPDF_GetPageSizeByIndex(document(), 0, &width, nullptr));

  // Page -1 doesn't exist.
  EXPECT_FALSE(FPDF_GetPageSizeByIndex(document(), -1, &width, &height));

  // Page 1 doesn't exist.
  EXPECT_FALSE(FPDF_GetPageSizeByIndex(document(), 1, &width, &height));

  // Page 0 exists.
  EXPECT_TRUE(FPDF_GetPageSizeByIndex(document(), 0, &width, &height));
  EXPECT_EQ(200.0, width);
  EXPECT_EQ(300.0, height);

  CPDF_Document* doc = CPDFDocumentFromFPDFDocument(document());
#ifdef PDF_ENABLE_XFA
  // TODO(tsepez): XFA must obtain this size without parsing.
  EXPECT_EQ(1u, doc->GetParsedPageCountForTesting());
#else   // PDF_ENABLE_XFA
  EXPECT_EQ(0u, doc->GetParsedPageCountForTesting());
#endif  // PDF_ENABLE_XFA

  // Double-check against values from when page is actually parsed.
  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);
  EXPECT_EQ(width, FPDF_GetPageWidth(page.get()));
  EXPECT_EQ(height, FPDF_GetPageHeight(page.get()));
  EXPECT_EQ(1u, doc->GetParsedPageCountForTesting());
}

TEST_F(FPDFViewEmbedderTest, CroppedTextPageSize) {
  ASSERT_TRUE(OpenDocument("cropped_text.pdf"));
  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);
  EXPECT_FLOAT_EQ(100.0f, FPDF_GetPageWidthF(page.get()));
  EXPECT_FLOAT_EQ(100.0f, FPDF_GetPageHeightF(page.get()));

  double width = 1.0;
  double height = 1.0;
  ASSERT_TRUE(FPDF_GetPageSizeByIndex(document(), 0, &width, &height));
  EXPECT_DOUBLE_EQ(100.0, width);
  EXPECT_DOUBLE_EQ(100.0, height);
}

TEST_F(FPDFViewEmbedderTest, CroppedNoOverlapPageSize) {
  ASSERT_TRUE(OpenDocument("cropped_no_overlap.pdf"));
  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);
  EXPECT_FLOAT_EQ(0.0f, FPDF_GetPageWidthF(page.get()));
  EXPECT_FLOAT_EQ(0.0f, FPDF_GetPageHeightF(page.get()));

  double width = 1.0;
  double height = 1.0;
  ASSERT_TRUE(FPDF_GetPageSizeByIndex(document(), 0, &width, &height));
  EXPECT_DOUBLE_EQ(0.0, width);
  EXPECT_DOUBLE_EQ(0.0, height);
}

TEST_F(FPDFViewEmbedderTest, GetXFAArrayData) {
  static constexpr struct {
    int index;
    const char* name;
    size_t content_length;
    const char* content_checksum;
  } kTestCases[]{
      {0, "preamble", 124u, "71be364e53292596412242bfcdb46eab"},
      {1, "config", 642u, "bcd1ca1d420ee31a561273a54a06435f"},
      {2, "template", 541u, "0f48cb2fa1bb9cbf9eee802d66e81bf4"},
      {3, "localeSet", 3455u, "bb1f253d3e5c719ac0da87d055bc164e"},
      {4, "postamble", 11u, "6b79e25da35d86634ea27c38f64cf243"},
  };

  ASSERT_TRUE(OpenDocument("simple_xfa.pdf"));
  ASSERT_EQ(static_cast<int>(std::size(kTestCases)),
            FPDF_GetXFAPacketCount(document()));

  for (const auto& testcase : kTestCases) {
    char name_buffer[20] = {};
    ASSERT_EQ(strlen(testcase.name) + 1,
              FPDF_GetXFAPacketName(document(), testcase.index, nullptr, 0));
    EXPECT_EQ(strlen(testcase.name) + 1,
              FPDF_GetXFAPacketName(document(), testcase.index, name_buffer,
                                    sizeof(name_buffer)));
    EXPECT_STREQ(testcase.name, name_buffer);

    unsigned long buflen;
    ASSERT_TRUE(FPDF_GetXFAPacketContent(document(), testcase.index, nullptr, 0,
                                         &buflen));
    ASSERT_EQ(testcase.content_length, buflen);
    std::vector<uint8_t> data_buffer(buflen);
    EXPECT_TRUE(FPDF_GetXFAPacketContent(document(), testcase.index,
                                         data_buffer.data(), data_buffer.size(),
                                         &buflen));
    EXPECT_EQ(testcase.content_length, buflen);
    EXPECT_EQ(testcase.content_checksum, GenerateMD5Base16(data_buffer));
  }

  // Test bad parameters.
  EXPECT_EQ(-1, FPDF_GetXFAPacketCount(nullptr));

  EXPECT_EQ(0u, FPDF_GetXFAPacketName(nullptr, 0, nullptr, 0));
  EXPECT_EQ(0u, FPDF_GetXFAPacketName(document(), -1, nullptr, 0));
  EXPECT_EQ(
      0u, FPDF_GetXFAPacketName(document(), std::size(kTestCases), nullptr, 0));

  unsigned long buflen = 123;
  EXPECT_FALSE(FPDF_GetXFAPacketContent(nullptr, 0, nullptr, 0, &buflen));
  EXPECT_EQ(123u, buflen);
  EXPECT_FALSE(FPDF_GetXFAPacketContent(document(), -1, nullptr, 0, &buflen));
  EXPECT_EQ(123u, buflen);
  EXPECT_FALSE(FPDF_GetXFAPacketContent(document(), std::size(kTestCases),
                                        nullptr, 0, &buflen));
  EXPECT_EQ(123u, buflen);
  EXPECT_FALSE(FPDF_GetXFAPacketContent(document(), 0, nullptr, 0, nullptr));
}

TEST_F(FPDFViewEmbedderTest, GetXFAStreamData) {
  ASSERT_TRUE(OpenDocument("bug_1265.pdf"));

  ASSERT_EQ(1, FPDF_GetXFAPacketCount(document()));

  char name_buffer[20] = {};
  ASSERT_EQ(1u, FPDF_GetXFAPacketName(document(), 0, nullptr, 0));
  EXPECT_EQ(1u, FPDF_GetXFAPacketName(document(), 0, name_buffer,
                                      sizeof(name_buffer)));
  EXPECT_STREQ("", name_buffer);

  unsigned long buflen;
  ASSERT_TRUE(FPDF_GetXFAPacketContent(document(), 0, nullptr, 0, &buflen));
  ASSERT_EQ(121u, buflen);
  std::vector<uint8_t> data_buffer(buflen);
  EXPECT_TRUE(FPDF_GetXFAPacketContent(document(), 0, data_buffer.data(),
                                       data_buffer.size(), &buflen));
  EXPECT_EQ(121u, buflen);
  EXPECT_EQ("8f912eaa1e66c9341cb3032ede71e147", GenerateMD5Base16(data_buffer));
}

TEST_F(FPDFViewEmbedderTest, GetXFADataForNoForm) {
  ASSERT_TRUE(OpenDocument("hello_world.pdf"));

  EXPECT_EQ(0, FPDF_GetXFAPacketCount(document()));
}

TEST_F(FPDFViewEmbedderTest, GetXFADataForAcroForm) {
  ASSERT_TRUE(OpenDocument("text_form.pdf"));

  EXPECT_EQ(0, FPDF_GetXFAPacketCount(document()));
}

class RecordUnsupportedErrorDelegate final : public EmbedderTest::Delegate {
 public:
  RecordUnsupportedErrorDelegate() = default;
  ~RecordUnsupportedErrorDelegate() override = default;

  void UnsupportedHandler(int type) override { type_ = type; }

  int type_ = -1;
};

TEST_F(FPDFViewEmbedderTest, UnSupportedOperationsNotFound) {
  auto& delegate = SetOwnedDelegate<RecordUnsupportedErrorDelegate>();
  ASSERT_TRUE(OpenDocument("hello_world.pdf"));
  EXPECT_EQ(delegate.type_, -1);
}

TEST_F(FPDFViewEmbedderTest, UnSupportedOperationsLoadCustomDocument) {
  auto& delegate = SetOwnedDelegate<RecordUnsupportedErrorDelegate>();
  ASSERT_TRUE(OpenDocument("unsupported_feature.pdf"));
  EXPECT_EQ(FPDF_UNSP_DOC_PORTABLECOLLECTION, delegate.type_);
}

TEST_F(FPDFViewEmbedderTest, UnSupportedOperationsLoadDocument) {
  std::string file_path =
      PathService::GetTestFilePath("unsupported_feature.pdf");
  ASSERT_FALSE(file_path.empty());

  auto& delegate = SetOwnedDelegate<RecordUnsupportedErrorDelegate>();
  {
    ScopedFPDFDocument doc(FPDF_LoadDocument(file_path.c_str(), ""));
    EXPECT_TRUE(doc);
    EXPECT_EQ(FPDF_UNSP_DOC_PORTABLECOLLECTION, delegate.type_);
  }
}

TEST_F(FPDFViewEmbedderTest, DocumentHasValidCrossReferenceTable) {
  ASSERT_TRUE(OpenDocument("hello_world.pdf"));
  EXPECT_TRUE(FPDF_DocumentHasValidCrossReferenceTable(document()));
}

TEST_F(FPDFViewEmbedderTest, DocumentHasInvalidCrossReferenceTable) {
  EXPECT_FALSE(FPDF_DocumentHasValidCrossReferenceTable(nullptr));

  ASSERT_TRUE(OpenDocument("bug_664284.pdf"));
  EXPECT_FALSE(FPDF_DocumentHasValidCrossReferenceTable(document()));
}

// Related to https://crbug.com/42270189
TEST_F(FPDFViewEmbedderTest, LoadDocumentWithEmptyXRefConsistently) {
  ASSERT_TRUE(OpenDocument("empty_xref.pdf"));
  EXPECT_TRUE(FPDF_DocumentHasValidCrossReferenceTable(document()));

  std::string file_path = PathService::GetTestFilePath("empty_xref.pdf");
  ASSERT_FALSE(file_path.empty());
  {
    ScopedFPDFDocument doc(FPDF_LoadDocument(file_path.c_str(), ""));
    ASSERT_TRUE(doc);
    EXPECT_TRUE(FPDF_DocumentHasValidCrossReferenceTable(doc.get()));
  }
  {
    std::vector<uint8_t> file_contents = GetFileContents(file_path.c_str());
    ASSERT_FALSE(file_contents.empty());
    ScopedFPDFDocument doc(
        FPDF_LoadMemDocument(file_contents.data(), file_contents.size(), ""));
    ASSERT_TRUE(doc);
    EXPECT_TRUE(FPDF_DocumentHasValidCrossReferenceTable(doc.get()));
  }
}

TEST_F(FPDFViewEmbedderTest, RenderBug664284WithNoNativeText) {
  // For Skia, since the font used in bug_664284.pdf is not a CID font,
  // ShouldDrawDeviceText() will always return true. Therefore
  // FPDF_NO_NATIVETEXT and the font widths defined in the PDF determines
  // whether to go through the rendering path in
  // CFX_SkiaDeviceDriver::DrawDeviceText(). In this case, it returns false and
  // affects the rendering results across all platforms.

  // For AGG, CFX_AggDeviceDriver::DrawDeviceText() draws no text on any
  // platform, so FPDF_NO_NATIVETEXT does not affect the rendering results,
  // which remain the same as rendering with no flags.
  static constexpr char kOriginalBasename[] = "bug_664284";
  static constexpr char kNoNativeTextFilename[] = "bug_664284_no_native_text";
  ASSERT_TRUE(OpenDocument("bug_664284.pdf"));
  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);

  TestRenderPageBitmapWithFlags(page.get(), 0, kOriginalBasename);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_NO_NATIVETEXT,
                                kNoNativeTextFilename);
}

TEST_F(FPDFViewEmbedderTest, RenderAnnotationWithPrintingFlag) {
  static constexpr char kAnnotationBasename[] = "bug_1658_annot";
  static constexpr char kPrintingFilename[] = "bug_1658_print";
  ASSERT_TRUE(OpenDocument("bug_1658.pdf"));
  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);

  // A yellow highlight is rendered with `FPDF_ANNOT` flag.
  TestRenderPageBitmapWithFlags(page.get(), FPDF_ANNOT, kAnnotationBasename);

  // After adding `FPDF_PRINTING` flag, the yellow highlight is not rendered.
  TestRenderPageBitmapWithFlags(page.get(), FPDF_PRINTING | FPDF_ANNOT,
                                kPrintingFilename);
}

// TODO(crbug.com/41480203): Remove this test once pixel tests can pass with
// `reverse-byte-order` option.
TEST_F(FPDFViewEmbedderTest, RenderBlueAndRedImagesWithReverByteOrderFlag) {
  // When rendering with `FPDF_REVERSE_BYTE_ORDER` flag, the blue and red
  // channels should be reversed.
  ASSERT_TRUE(OpenDocument("bug_1396264.pdf"));
  ScopedFPDFPage page(FPDF_LoadPage(document(), 0));
  ASSERT_TRUE(page);

  TestRenderPageBitmapWithFlags(page.get(), 0, "bug_1396264");
  TestRenderPageBitmapWithFlags(page.get(), FPDF_REVERSE_BYTE_ORDER,
                                "bug_1396264_reverse_byte");
}

TEST_F(FPDFViewEmbedderTest, RenderJpxLzwImageWithFlags) {
  static const char kNormalFilename[] = "jpx_lzw";
  static const char kGrayscaleFilename[] = "jpx_lzw_grayscale";

  ASSERT_TRUE(OpenDocument("jpx_lzw.pdf"));
  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);

  TestRenderPageBitmapWithFlags(page.get(), 0, kNormalFilename);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_ANNOT, kNormalFilename);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_LCD_TEXT, kNormalFilename);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_NO_NATIVETEXT,
                                kNormalFilename);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_GRAYSCALE, kGrayscaleFilename);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_RENDER_LIMITEDIMAGECACHE,
                                kNormalFilename);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_RENDER_FORCEHALFTONE,
                                kNormalFilename);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_PRINTING, kNormalFilename);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_RENDER_NO_SMOOTHTEXT,
                                kNormalFilename);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_RENDER_NO_SMOOTHIMAGE,
                                kNormalFilename);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_RENDER_NO_SMOOTHPATH,
                                kNormalFilename);
}

TEST_F(FPDFViewEmbedderTest, JpxImageWithTooFewChannels) {
  // Each page draws a JPX image that has fewer channels than the components of
  // its colour space. The decode used to fail a CHECK. Now the image fails,
  // and the page is blank.
  ASSERT_TRUE(OpenDocument("jpx_fewer_channels.pdf"));
  for (int i = 0; i < 3; ++i) {
    ScopedPage page = LoadScopedPage(i);
    ASSERT_TRUE(page);
    ScopedFPDFBitmap bitmap = RenderLoadedPage(page.get());
    CompareBitmap(bitmap.get(), pdfium::kBlankPage200x200Png);
  }
}

TEST_F(FPDFViewEmbedderTest, JpxImageWithMoreComponentsThanPixelBytes) {
  // A /DeviceGray image of 1 by 1 pixel, in six components. The bitmap of the
  // decode holds 4 bytes, and the decode used to fail a CHECK at the fifth
  // component. The image draws from its first component, which decodes to
  // grey 128 over the whole page.
  ASSERT_TRUE(OpenDocument("jpx_many_components.pdf"));
  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);
  ScopedFPDFBitmap bitmap = RenderLoadedPage(page.get());
  ASSERT_EQ(200, FPDFBitmap_GetHeight(bitmap.get()));
  const size_t stride = FPDFBitmap_GetStride(bitmap.get());
  auto pixels = UNSAFE_TODO(pdfium::span(
      static_cast<const uint8_t*>(FPDFBitmap_GetBuffer(bitmap.get())),
      200 * stride));
  EXPECT_EQ(0x80, pixels[100 * stride + 100 * 4]);
}

TEST_F(FPDFViewEmbedderTest, RenderManyRectanglesWithFlags) {
  constexpr char kGrayscaleFilename[] = "many_rectangles_grayscale";
  constexpr char kNoSmoothpathFilename[] = "many_rectangles_no_smoothpath";

  ASSERT_TRUE(OpenDocument("many_rectangles.pdf"));
  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);

  TestRenderPageBitmapWithFlags(page.get(), 0, pdfium::kManyRectanglesPng);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_ANNOT,
                                pdfium::kManyRectanglesPng);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_LCD_TEXT,
                                pdfium::kManyRectanglesPng);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_NO_NATIVETEXT,
                                pdfium::kManyRectanglesPng);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_GRAYSCALE, kGrayscaleFilename);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_RENDER_LIMITEDIMAGECACHE,
                                pdfium::kManyRectanglesPng);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_RENDER_FORCEHALFTONE,
                                pdfium::kManyRectanglesPng);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_PRINTING,
                                pdfium::kManyRectanglesPng);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_RENDER_NO_SMOOTHTEXT,
                                pdfium::kManyRectanglesPng);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_RENDER_NO_SMOOTHIMAGE,
                                pdfium::kManyRectanglesPng);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_RENDER_NO_SMOOTHPATH,
                                kNoSmoothpathFilename);
}

TEST_F(FPDFViewEmbedderTest, RenderManyRectanglesWithAndWithoutExternalMemory) {
  ASSERT_TRUE(OpenDocument("many_rectangles.pdf"));
  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);

  constexpr char kBGRBasename[] = "many_rectangles_bgr";
  static constexpr int kBgrStride = 600;  // Width of 200 * 24 bits per pixel.
  TestRenderPageBitmapWithInternalMemory(page.get(), FPDFBitmap_BGR,
                                         kBGRBasename);
  TestRenderPageBitmapWithInternalMemoryAndStride(page.get(), FPDFBitmap_BGR,
                                                  kBgrStride, kBGRBasename);
  TestRenderPageBitmapWithExternalMemory(page.get(), FPDFBitmap_BGR,
                                         kBGRBasename);
  TestRenderPageBitmapWithExternalMemoryAndNoStride(page.get(), FPDFBitmap_BGR,
                                                    kBGRBasename);

  constexpr char kGrayBasename[] = "many_rectangles_grayscale_memory";

  TestRenderPageBitmapWithInternalMemory(page.get(), FPDFBitmap_Gray,
                                         kGrayBasename, /*fuzzy=*/true);
  static constexpr int kGrayStride = 200;  // Width of 200 * 8 bits per pixel.
  TestRenderPageBitmapWithInternalMemoryAndStride(
      page.get(), FPDFBitmap_Gray, kGrayStride, kGrayBasename, /*fuzzy=*/true);
  TestRenderPageBitmapWithExternalMemory(page.get(), FPDFBitmap_Gray,
                                         kGrayBasename, /*fuzzy=*/true);
  TestRenderPageBitmapWithExternalMemoryAndNoStride(
      page.get(), FPDFBitmap_Gray, kGrayBasename, /*fuzzy=*/true);

  static constexpr int kBgrxStride = 800;  // Width of 200 * 32 bits per pixel.
  TestRenderPageBitmapWithInternalMemory(page.get(), FPDFBitmap_BGRx,
                                         pdfium::kManyRectanglesPng);
  TestRenderPageBitmapWithInternalMemoryAndStride(
      page.get(), FPDFBitmap_BGRx, kBgrxStride, pdfium::kManyRectanglesPng);
  TestRenderPageBitmapWithExternalMemory(page.get(), FPDFBitmap_BGRx,
                                         pdfium::kManyRectanglesPng);
  TestRenderPageBitmapWithExternalMemoryAndNoStride(page.get(), FPDFBitmap_BGRx,
                                                    pdfium::kManyRectanglesPng);

  TestRenderPageBitmapWithInternalMemory(page.get(), FPDFBitmap_BGRA,
                                         pdfium::kManyRectanglesPng);
  TestRenderPageBitmapWithInternalMemoryAndStride(
      page.get(), FPDFBitmap_BGRA, kBgrxStride, pdfium::kManyRectanglesPng);
  TestRenderPageBitmapWithExternalMemory(page.get(), FPDFBitmap_BGRA,
                                         pdfium::kManyRectanglesPng);
  TestRenderPageBitmapWithExternalMemoryAndNoStride(page.get(), FPDFBitmap_BGRA,
                                                    pdfium::kManyRectanglesPng);

#if defined(PDF_USE_SKIA)
  if (CFX_GEModule::IsSkiaRenderer()) {
    TestRenderPageBitmapWithInternalMemory(page.get(), FPDFBitmap_BGRA_Premul,
                                           pdfium::kManyRectanglesPng);
    TestRenderPageBitmapWithInternalMemoryAndStride(
        page.get(), FPDFBitmap_BGRA_Premul, kBgrxStride,
        pdfium::kManyRectanglesPng);
    TestRenderPageBitmapWithExternalMemory(page.get(), FPDFBitmap_BGRA_Premul,
                                           pdfium::kManyRectanglesPng);
    TestRenderPageBitmapWithExternalMemoryAndNoStride(
        page.get(), FPDFBitmap_BGRA_Premul, pdfium::kManyRectanglesPng);
  }
#endif
}

TEST_F(FPDFViewEmbedderTest, RenderHelloWorldWithFlags) {
  ASSERT_TRUE(OpenDocument("hello_world.pdf"));
  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);

  using pdfium::kHelloWorldPng;
  TestRenderPageBitmapWithFlags(page.get(), 0, kHelloWorldPng);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_ANNOT, kHelloWorldPng);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_GRAYSCALE, kHelloWorldPng);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_RENDER_LIMITEDIMAGECACHE,
                                kHelloWorldPng);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_RENDER_FORCEHALFTONE,
                                kHelloWorldPng);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_PRINTING, kHelloWorldPng);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_RENDER_NO_SMOOTHIMAGE,
                                kHelloWorldPng);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_RENDER_NO_SMOOTHPATH,
                                kHelloWorldPng);

  constexpr char kLCDTextBasename[] = "hello_world_lcd";
  constexpr char kNoSmoothTextBasename[] = "hello_world_no_smoothtext";

  TestRenderPageBitmapWithFlags(page.get(), FPDF_LCD_TEXT, kLCDTextBasename);
  TestRenderPageBitmapWithFlags(page.get(), FPDF_RENDER_NO_SMOOTHTEXT,
                                kNoSmoothTextBasename);

  // For text rendering, When anti-aliasing is disabled, LCD Optimization flag
  // will be ignored.
  TestRenderPageBitmapWithFlags(page.get(),
                                FPDF_LCD_TEXT | FPDF_RENDER_NO_SMOOTHTEXT,
                                kNoSmoothTextBasename);
}

// Deliberately disabled because this test case renders a large bitmap, which is
// very slow for debug and AddressSanitizer builds.
#if defined(NDEBUG) && !defined(ADDRESS_SANITIZER)
#define MAYBE_LargeImageDoesNotRenderBlank LargeImageDoesNotRenderBlank
#else
#define MAYBE_LargeImageDoesNotRenderBlank DISABLED_LargeImageDoesNotRenderBlank
#endif
TEST_F(FPDFViewEmbedderTest, MAYBE_LargeImageDoesNotRenderBlank) {
  static constexpr char kFilename[] = "bug_1646";

  ASSERT_TRUE(OpenDocument("bug_1646.pdf"));
  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);

  static constexpr int kWidth = 40000;
  static constexpr int kHeight = 100;
  TestRenderPageBitmapWithMatrix(page.get(), kWidth, kHeight,
                                 {1000, 0, 0, 1, 0, 0}, {0, 0, kWidth, kHeight},
                                 kFilename);
}

#if BUILDFLAG(IS_WIN)
TEST_F(FPDFViewEmbedderTest, FPDFRenderPageEmf) {
  ASSERT_TRUE(OpenDocument("rectangles.pdf"));
  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);

  std::vector<uint8_t> emf_normal = RenderPageWithFlagsToEmf(page.get(), 0);
  EXPECT_EQ(3772u, emf_normal.size());

  // FPDF_REVERSE_BYTE_ORDER is ignored since EMFs are always BGR.
  std::vector<uint8_t> emf_reverse_byte_order =
      RenderPageWithFlagsToEmf(page.get(), FPDF_REVERSE_BYTE_ORDER);
  EXPECT_EQ(emf_normal, emf_reverse_byte_order);
}

class PostScriptRenderEmbedderTestBase : public FPDFViewEmbedderTest {
 protected:
  ~PostScriptRenderEmbedderTestBase() override = default;

  // FPDFViewEmbedderTest:
  void TearDown() override {
    FPDF_SetPrintMode(FPDF_PRINTMODE_EMF);
    FPDFViewEmbedderTest::TearDown();
  }
};

class PostScriptLevel2EmbedderTest : public PostScriptRenderEmbedderTestBase {
 public:
  PostScriptLevel2EmbedderTest() = default;
  ~PostScriptLevel2EmbedderTest() override = default;

 protected:
  // FPDFViewEmbedderTest:
  void SetUp() override {
    FPDFViewEmbedderTest::SetUp();
    FPDF_SetPrintMode(FPDF_PRINTMODE_POSTSCRIPT2);
  }
};

class PostScriptLevel3EmbedderTest : public PostScriptRenderEmbedderTestBase {
 public:
  PostScriptLevel3EmbedderTest() = default;
  ~PostScriptLevel3EmbedderTest() override = default;

 protected:
  // FPDFViewEmbedderTest:
  void SetUp() override {
    FPDFViewEmbedderTest::SetUp();
    FPDF_SetPrintMode(FPDF_PRINTMODE_POSTSCRIPT3);
  }
};

TEST_F(PostScriptLevel2EmbedderTest, Rectangles) {
  ASSERT_TRUE(OpenDocument("rectangles.pdf"));
  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);

  std::vector<uint8_t> emf_normal = RenderPageWithFlagsToEmf(page.get(), 0);
  std::string ps_data = GetPostScriptFromEmf(emf_normal);
  EXPECT_EQ(kExpectedRectanglePostScript, ps_data);

  // FPDF_REVERSE_BYTE_ORDER is ignored since PostScript is not bitmap-based.
  std::vector<uint8_t> emf_reverse_byte_order =
      RenderPageWithFlagsToEmf(page.get(), FPDF_REVERSE_BYTE_ORDER);
  EXPECT_EQ(emf_normal, emf_reverse_byte_order);
}

TEST_F(PostScriptLevel3EmbedderTest, Rectangles) {
  ASSERT_TRUE(OpenDocument("rectangles.pdf"));
  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);

  std::vector<uint8_t> emf_normal = RenderPageWithFlagsToEmf(page.get(), 0);
  std::string ps_data = GetPostScriptFromEmf(emf_normal);
  EXPECT_EQ(kExpectedRectanglePostScript, ps_data);

  // FPDF_REVERSE_BYTE_ORDER is ignored since PostScript is not bitmap-based.
  std::vector<uint8_t> emf_reverse_byte_order =
      RenderPageWithFlagsToEmf(page.get(), FPDF_REVERSE_BYTE_ORDER);
  EXPECT_EQ(emf_normal, emf_reverse_byte_order);
}

TEST_F(PostScriptLevel2EmbedderTest, Image) {
  const char kExpected[] =
      "\n"
      "save\n"
      "/im/initmatrix load def\n"
      "/n/newpath load def/m/moveto load def/l/lineto load def/c/curveto load "
      "def/h/closepath load def\n"
      "/f/fill load def/F/eofill load def/s/stroke load def/W/clip load "
      "def/W*/eoclip load def\n"
      "/rg/setrgbcolor load def/k/setcmykcolor load def\n"
      "/J/setlinecap load def/j/setlinejoin load def/w/setlinewidth load "
      "def/M/setmiterlimit load def/d/setdash load def\n"
      "/q/gsave load def/Q/grestore load def/iM/imagemask load def\n"
      "/Tj/show load def/Ff/findfont load def/Fs/scalefont load def/Sf/setfont "
      "load def\n"
      "/cm/concat load def/Cm/currentmatrix load def/mx/matrix load "
      "def/sm/setmatrix load def\n"
      "0 792 m 0 0 l 612 0 l 612 792 l 0 792 l h W n\n"
      "q\n"
      "0 792 m 0 0 l 612 0 l 612 792 l 0 792 l h W n\n"
      "q\n"
      "Q\n"
      "q\n"
      "281 106.7 m 331 106.7 l 331 56.7 l 281 56.7 l 281 106.7 l h W* n\n"
      "q\n"
      "[49.9 0 0 -50 281.1 106.6]cm 50 50 8[50 0 0 -50 0 "
      "50]currentfile/ASCII85Decode filter /DCTDecode filter false 3 "
      "colorimage\n"
      "s4IA0!\"_al8O`[\\!<<*#!!*'\"s4[N@!!ic5#6k>;#6tJ?#m^kH'FbHY$Odmc'+Yct)"
      "BU\"@)B9_>\r\n"
      ",VCGe+tOrY*%3`p/2/e81c-:%3B]>W4>&EH1B6)/"
      "6NIK\"#n.1M(_$ok1*IV\\1,:U?1,:U?1,:U?\r\n"
      "1,:U?1,:U?1,:U?1,:U?1,:U?1,:U?1,:U?1,:U?1,:U?1,AmF!\"fJ:1&s'3!?qLF&HMtG!"
      "WU(<\r\n"
      "*rl9A\"T\\W)!<E3$z!!!!\"!WrQ/\"pYD?$4HmP!4<@<!W`B*!X&T/"
      "\"U\"r.!!.KK!WrE*&Hrdj0gQ!W\r\n"
      ";.0\\RE>10ZOeE%*6F\"?A;UOtZ1LbBV#mqFa(`=5<-7:2j.Ps\"@2`NfY6UX@47n?3D;"
      "cHat='/U/\r\n"
      "@q9._B4u!oF*)PJGBeCZK7nr5LPUeEP*;,qQC!u,R\\HRQV5C/"
      "hWN*81['d?O\\@K2f_o0O6a2lBF\r\n"
      "daQ^rf%8R-g>V&OjQ5OekiqC&o(2MHp@n@XqZ\"J6*ru?D!<E3%!<E3%!<<*\"!!!!\"!"
      "WrQ/\"pYD?\r\n"
      "$4HmP!4<C=!W`?*\"9Sc3\"U\"r.!<RHF!<N?8\"9fr'\"qj4!#@VTc+u4]T'LIqUZ,$_"
      "k1K*]W@WKj'\r\n"
      "(*k`q-1Mcg)&ahL-n-W'2E*TU3^Z;(7Rp!@8lJ\\h<``C+>%;)SAnPdkC3+K>G'A1VH@gd&"
      "KnbA=\r\n"
      "M2II[Pa.Q$R$jD;USO``Vl6SpZEppG[^WcW]#)A'`Q#s>ai`&\\eCE.%f\\,!<j5f="
      "akNM0qo(2MH\r\n"
      "p@n@XqZ#7L$j-M1!YGMH!'^JZre`+s!fAD!!fAD!!fAD!!fAD!!fAD!!fAD!!fAD!!fAD!!"
      "fAD!\r\n"
      "!fAD!!fAD!!fAD!!fAD!!fAD!!fAD!&-(;~>\n"
      "Q\n"
      "Q\n"
      "q\n"
      "q\n"
      "Q\n"
      "Q\n"
      "Q\n"
      "Q\n"
      "\n"
      "restore\n";

  ASSERT_TRUE(OpenDocument("tagged_alt_text.pdf"));
  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);

  std::vector<uint8_t> emf = RenderPageWithFlagsToEmf(page.get(), 0);
  std::string ps_data = GetPostScriptFromEmf(emf);
  EXPECT_EQ(kExpected, ps_data);
}

TEST_F(PostScriptLevel3EmbedderTest, Image) {
  const char kExpected[] = R"(
save
/im/initmatrix load def
/n/newpath load def/m/moveto load def/l/lineto load def/c/curveto load def/h/closepath load def
/f/fill load def/F/eofill load def/s/stroke load def/W/clip load def/W*/eoclip load def
/rg/setrgbcolor load def/k/setcmykcolor load def
/J/setlinecap load def/j/setlinejoin load def/w/setlinewidth load def/M/setmiterlimit load def/d/setdash load def
/q/gsave load def/Q/grestore load def/iM/imagemask load def
/Tj/show load def/Ff/findfont load def/Fs/scalefont load def/Sf/setfont load def
/cm/concat load def/Cm/currentmatrix load def/mx/matrix load def/sm/setmatrix load def
0 792 m 0 0 l 612 0 l 612 792 l 0 792 l h W n
q
0 792 m 0 0 l 612 0 l 612 792 l 0 792 l h W n
q
Q
q
281 106.7 m 331 106.7 l 331 56.7 l 281 56.7 l 281 106.7 l h W* n
q
[49.9 0 0 -50 281.1 106.6]cm 50 50 8[50 0 0 -50 0 50]currentfile/ASCII85Decode filter /FlateDecode filter false 3 colorimage
Gb"0;0`_7S!5bE%:[N')TE"rlzGQSs[!!*~>
Q
Q
q
q
Q
Q
Q
Q

restore
)";

  ASSERT_TRUE(OpenDocument("tagged_alt_text.pdf"));
  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);

  std::vector<uint8_t> emf = RenderPageWithFlagsToEmf(page.get(), 0);
  std::string ps_data = GetPostScriptFromEmf(emf);
  EXPECT_EQ(kExpected, ps_data);
}

TEST_F(FPDFViewEmbedderTest, ImageMask) {
  ASSERT_TRUE(OpenDocument("bug_674771.pdf"));
  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);

  // Render the page with more efficient processing of image masks.
  FPDF_SetPrintMode(FPDF_PRINTMODE_EMF_IMAGE_MASKS);
  std::vector<uint8_t> emf_image_masks =
      RenderPageWithFlagsToEmf(page.get(), 0);

  // Render the page normally.
  FPDF_SetPrintMode(FPDF_PRINTMODE_EMF);
  std::vector<uint8_t> emf_normal = RenderPageWithFlagsToEmf(page.get(), 0);

  EXPECT_LT(emf_image_masks.size(), emf_normal.size());
}
#endif  // BUILDFLAG(IS_WIN)

TEST_F(FPDFViewEmbedderTest, GetTrailerEnds) {
  ASSERT_TRUE(OpenDocument("two_signatures.pdf"));

  // FPDF_GetTrailerEnds() positive testing.
  unsigned long size = FPDF_GetTrailerEnds(document(), nullptr, 0);
  const std::vector<unsigned int> kExpectedEnds{633, 1703, 2781};
  ASSERT_EQ(kExpectedEnds.size(), size);
  std::vector<unsigned int> ends(size);
  ASSERT_EQ(size, FPDF_GetTrailerEnds(document(), ends.data(), size));
  ASSERT_EQ(kExpectedEnds, ends);

  // FPDF_GetTrailerEnds() negative testing.
  ASSERT_EQ(0U, FPDF_GetTrailerEnds(nullptr, nullptr, 0));

  ends.resize(2);
  ends[0] = 0;
  ends[1] = 1;
  size = FPDF_GetTrailerEnds(document(), ends.data(), ends.size());
  ASSERT_EQ(kExpectedEnds.size(), size);
  EXPECT_EQ(0U, ends[0]);
  EXPECT_EQ(1U, ends[1]);
}

TEST_F(FPDFViewEmbedderTest, GetTrailerEndsHelloWorld) {
  // Single trailer, \n line ending at the trailer end.
  ASSERT_TRUE(OpenDocument("hello_world.pdf"));

  // FPDF_GetTrailerEnds() positive testing.
  unsigned long size = FPDF_GetTrailerEnds(document(), nullptr, 0);
  const std::vector<unsigned int> kExpectedEnds{840};
  ASSERT_EQ(kExpectedEnds.size(), size);
  std::vector<unsigned int> ends(size);
  ASSERT_EQ(size, FPDF_GetTrailerEnds(document(), ends.data(), size));
  ASSERT_EQ(kExpectedEnds, ends);
}

TEST_F(FPDFViewEmbedderTest, GetTrailerEndsAnnotationStamp) {
  // Multiple trailers, \r\n line ending at the trailer ends.
  ASSERT_TRUE(OpenDocument("annotation_stamp_with_ap.pdf"));

  // FPDF_GetTrailerEnds() positive testing.
  unsigned long size = FPDF_GetTrailerEnds(document(), nullptr, 0);
  const std::vector<unsigned int> kExpectedEnds{441, 7945, 101719};
  ASSERT_EQ(kExpectedEnds.size(), size);
  std::vector<unsigned int> ends(size);
  ASSERT_EQ(size, FPDF_GetTrailerEnds(document(), ends.data(), size));
  ASSERT_EQ(kExpectedEnds, ends);
}

TEST_F(FPDFViewEmbedderTest, GetTrailerEndsLinearized) {
  // Set up linearized PDF.
  FileAccessForTesting file_acc("linearized.pdf");
  FakeFileAccess fake_acc(&file_acc);
  CreateAvail(fake_acc.GetFileAvail(), fake_acc.GetFileAccess());
  fake_acc.SetWholeFileAvailable();

  // Multiple trailers, \r line ending at the trailer ends (no \n).
  SetDocumentFromAvail();
  ASSERT_TRUE(document());

  // FPDF_GetTrailerEnds() positive testing.
  unsigned long size = FPDF_GetTrailerEnds(document(), nullptr, 0);
  const std::vector<unsigned int> kExpectedEnds{474, 11384};
  ASSERT_EQ(kExpectedEnds.size(), size);
  std::vector<unsigned int> ends(size);
  ASSERT_EQ(size, FPDF_GetTrailerEnds(document(), ends.data(), size));
  ASSERT_EQ(kExpectedEnds, ends);
}

TEST_F(FPDFViewEmbedderTest, GetTrailerEndsWhitespace) {
  // Whitespace between 'endstream'/'endobj' and the newline.
  ASSERT_TRUE(OpenDocument("trailer_end_trailing_space.pdf"));

  unsigned long size = FPDF_GetTrailerEnds(document(), nullptr, 0);
  const std::vector<unsigned int> kExpectedEnds{1193};
  // Without the accompanying fix in place, this test would have failed, as the
  // size was 0, not 1, i.e. no trailer ends were found.
  ASSERT_EQ(kExpectedEnds.size(), size);
  std::vector<unsigned int> ends(size);
  ASSERT_EQ(size, FPDF_GetTrailerEnds(document(), ends.data(), size));
  EXPECT_EQ(kExpectedEnds, ends);
}

TEST_F(FPDFViewEmbedderTest, RenderXfaPage) {
  ASSERT_TRUE(OpenDocument("simple_xfa.pdf"));

  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);

  // Should always be blank, as we're not testing `FPDF_FFLDraw()` here.
  TestRenderPageBitmapWithFlags(page.get(), 0, pdfium::kBlankPage612By792Png);
}

#if defined(PDF_USE_SKIA)
TEST_F(FPDFViewEmbedderTest, RenderPageToSkp) {
  if (!CFX_GEModule::IsSkiaRenderer()) {
    GTEST_SKIP() << "FPDF_RenderPageSkp() only makes sense with Skia";
  }

  ASSERT_TRUE(OpenDocument("rectangles.pdf"));

  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);

  TestRenderPageSkp(page.get(), pdfium::kRectanglesPng);
}

TEST_F(FPDFViewEmbedderTest, RenderXfaPageToSkp) {
  if (!CFX_GEModule::IsSkiaRenderer()) {
    GTEST_SKIP() << "FPDF_RenderPageSkp() only makes sense with Skia";
  }

  ASSERT_TRUE(OpenDocument("simple_xfa.pdf"));

  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);

  // Should always be blank, as we're not testing `FPDF_FFLRecord()` here.
  TestRenderPageSkp(page.get(), pdfium::kBlankPage612By792Png);
}
#endif  // defined(PDF_USE_SKIA)

#if defined(PDF_USE_AGG) && defined(PDF_USE_SKIA)
TEST_F(FPDFViewEmbedderTest, Bug2087) {
  FPDF_DestroyLibrary();
  auto* env = EmbedderTestEnvironment::GetInstance();

  std::string agg_checksum;
  const FPDF_LIBRARY_CONFIG kAggConfig = {
      .version = 5,
      .m_pUserFontPaths = nullptr,
      .m_pIsolate = nullptr,
      .m_v8EmbedderSlot = 0,
      .m_pPlatform = nullptr,
      .m_RendererType = FPDF_RENDERERTYPE_AGG,
      .m_FontLibraryType = env->GetFontLibraryType(),
  };
  FPDF_InitLibraryWithConfig(&kAggConfig);
  ASSERT_TRUE(OpenDocument("rectangles.pdf"));
  {
    ScopedPage page = LoadScopedPage(0);
    ScopedFPDFBitmap bitmap = RenderPage(page.get());
    agg_checksum = HashBitmap(bitmap.get());
  }
  CloseDocument();
  FPDF_DestroyLibrary();

  std::string skia_checksum;
  const FPDF_LIBRARY_CONFIG kSkiaConfig = {
      .version = 5,
      .m_pUserFontPaths = nullptr,
      .m_pIsolate = nullptr,
      .m_v8EmbedderSlot = 0,
      .m_pPlatform = nullptr,
      .m_RendererType = FPDF_RENDERERTYPE_SKIA,
      .m_FontLibraryType = env->GetFontLibraryType(),
  };
  FPDF_InitLibraryWithConfig(&kSkiaConfig);
  ASSERT_TRUE(OpenDocument("rectangles.pdf"));
  {
    ScopedPage page = LoadScopedPage(0);
    ScopedFPDFBitmap bitmap = RenderPage(page.get());
    skia_checksum = HashBitmap(bitmap.get());
  }
  CloseDocument();

  EXPECT_NE(agg_checksum, skia_checksum);

  env->TearDown();
  env->SetUp();
}
#endif  // defined(PDF_USE_AGG) && defined(PDF_USE_SKIA)

#if defined(PDF_ENABLE_FREETYPE) && defined(PDF_ENABLE_FONTATIONS)
TEST_F(FPDFViewEmbedderTest, ToggleFreetypeFontationsInit) {
  FPDF_DestroyLibrary();
  auto* env = EmbedderTestEnvironment::GetInstance();

  std::string freetype_checksum;
  const FPDF_LIBRARY_CONFIG kFreetypeConfig = {
      .version = 5,
      .m_pUserFontPaths = nullptr,
      .m_pIsolate = nullptr,
      .m_v8EmbedderSlot = 0,
      .m_pPlatform = nullptr,
      .m_RendererType = env->GetRendererType(),
      .m_FontLibraryType = FPDF_FONTBACKENDTYPE_FREETYPE,
  };
  FPDF_InitLibraryWithConfig(&kFreetypeConfig);
  ASSERT_TRUE(OpenDocument("text_color.pdf"));
  {
    ScopedPage page = LoadScopedPage(0);
    ScopedFPDFBitmap bitmap = RenderPage(page.get());
    freetype_checksum = HashBitmap(bitmap.get());
  }
  CloseDocument();
  FPDF_DestroyLibrary();

  std::string fontations_checksum;
  const FPDF_LIBRARY_CONFIG kFontationsConfig = {
      .version = 5,
      .m_pUserFontPaths = nullptr,
      .m_pIsolate = nullptr,
      .m_v8EmbedderSlot = 0,
      .m_pPlatform = nullptr,
      .m_RendererType = env->GetRendererType(),
      .m_FontLibraryType = FPDF_FONTBACKENDTYPE_FONTATIONS,
  };
  FPDF_InitLibraryWithConfig(&kFontationsConfig);
  ASSERT_TRUE(OpenDocument("text_color.pdf"));
  {
    ScopedPage page = LoadScopedPage(0);
    ScopedFPDFBitmap bitmap = RenderPage(page.get());
    fontations_checksum = HashBitmap(bitmap.get());
  }
  CloseDocument();

  EXPECT_NE(freetype_checksum, fontations_checksum);

  env->TearDown();
  env->SetUp();
}
#endif  // defined(PDF_USE_AGG) && defined(PDF_USE_SKIA)

TEST_F(FPDFViewEmbedderTest, BadIsolatePerDocumentConfig) {
  FPDF_DestroyLibrary();
  auto* env = EmbedderTestEnvironment::GetInstance();
  const FPDF_LIBRARY_CONFIG kBadConfig = {
      .version = 7,
      .m_pUserFontPaths = nullptr,
      .m_pIsolate = reinterpret_cast<void*>(1),
      .m_v8EmbedderSlot = 0,
      .m_pPlatform = nullptr,
      .m_RendererType = env->GetRendererType(),
      .m_FontLibraryType = env->GetFontLibraryType(),
      .m_BrotliEnabled = false,
      .m_IsolatePerDocument = true,
  };
  EXPECT_DEATH_IF_SUPPORTED(FPDF_InitLibraryWithConfig(&kBadConfig), "");

  EmbedderTestEnvironment::GetInstance()->TearDown();
  EmbedderTestEnvironment::GetInstance()->SetUp();
}

TEST_F(FPDFViewEmbedderTest, NoSmoothTextItalicOverlappingGlyphs) {
  auto* env = EmbedderTestEnvironment::GetInstance();
  if (env->GetFontLibraryType() == FPDF_FONTBACKENDTYPE_FONTATIONS) {
    // Monochrome 1-bit text rendering (FPDF_RENDER_NO_SMOOTHTEXT) produces
    // binary 0/255 pixel transitions at glyph boundaries where subpixel contour
    // differences cross pixel centers, which cannot be fuzzy matched.
    // TODO(crbug.com/42271123): fix as part of full fontations support.
    GTEST_SKIP() << "Fontations subpixel monochrome variance";
  }
  ASSERT_TRUE(OpenDocument("bug_1919.pdf"));
  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);

  TestRenderPageBitmapWithFlags(page.get(), FPDF_RENDER_NO_SMOOTHTEXT,
                                "bug_1919");
}

TEST_F(FPDFViewEmbedderTest, RenderTransparencyOnWhiteBackground) {
  ASSERT_TRUE(OpenDocument("bug_1302355.pdf"));
  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);

  static constexpr int kWidth = 200;
  static constexpr int kHeight = 200;
  EXPECT_EQ(kWidth, static_cast<int>(FPDF_GetPageWidthF(page.get())));
  EXPECT_EQ(kHeight, static_cast<int>(FPDF_GetPageHeightF(page.get())));
  EXPECT_TRUE(FPDFPage_HasTransparency(page.get()));

  // PDFium does not render pages with transparencies correctly if it is
  // painting into a bitmap that is all white. Thus the output is expected to
  // be blank. Whereas painting into a transparent bitmap works correctly. If
  // the background needs to be white, the embedder can separately composite
  // the transparent bitmap onto an all white bitmap.
  ScopedFPDFBitmap bitmap(FPDFBitmap_Create(kWidth, kHeight, /*alpha=*/true));
  ASSERT_TRUE(
      FPDFBitmap_FillRect(bitmap.get(), 0, 0, kWidth, kHeight, 0xFFFFFFFF));
  FPDF_RenderPageBitmap(bitmap.get(), page.get(), /*start_x=*/0,
                        /*start_y=*/0, kWidth, kHeight, /*rotate=*/0,
                        /*flags=*/0);
  CompareBitmap(bitmap.get(), pdfium::kBlankPage200x200Png);
}

TEST_F(FPDFViewEmbedderTest, Bug2112) {
  static constexpr int kWidth = 595;
  static constexpr int kHeight = 842;
  static constexpr int kStride = kWidth * 3;
  std::vector<uint8_t> vec(kStride * kHeight);
  ScopedFPDFBitmap bitmap(FPDFBitmap_CreateEx(kWidth, kHeight, FPDFBitmap_BGR,
                                              vec.data(), kStride));
  EXPECT_EQ(FPDFBitmap_BGR, FPDFBitmap_GetFormat(bitmap.get()));
}

TEST_F(FPDFViewEmbedderTest, RenderAnnotsGrayScale) {
  ASSERT_TRUE(OpenDocument("annotation_highlight_square_with_ap.pdf"));
  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);

  constexpr char kGrayBasename[] = "annotation_with_grayscale";
  TestRenderPageBitmapWithInternalMemory(page.get(), FPDFBitmap_Gray,
                                         kGrayBasename, /*fuzzy=*/true);
}

TEST_F(FPDFViewEmbedderTest, BadFillRectInput) {
  static constexpr int kWidth = 200;
  static constexpr int kHeight = 200;
  static constexpr char kExpectedFilename[] = "bad_fill_rect";
  ScopedFPDFBitmap bitmap(FPDFBitmap_Create(200, 200, /*alpha=*/true));
  ASSERT_TRUE(FPDFBitmap_FillRect(bitmap.get(), /*left=*/0, /*top=*/0,
                                  /*width=*/kWidth,
                                  /*height=*/kHeight, 0xFFFF0000));
  CompareBitmap(bitmap.get(), kExpectedFilename);

  // Empty rect dimensions is a no-op.
  ASSERT_TRUE(FPDFBitmap_FillRect(bitmap.get(), /*left=*/0, /*top=*/0,
                                  /*width=*/0,
                                  /*height=*/0, 0xFF0000FF));
  CompareBitmap(bitmap.get(), kExpectedFilename);

  // Rect dimension overflows are also no-ops.
  ASSERT_FALSE(FPDFBitmap_FillRect(
      bitmap.get(), /*left=*/std::numeric_limits<int>::max(),
      /*top=*/0, /*width=*/std::numeric_limits<int>::max(),
      /*height=*/kHeight, 0xFF0000FF));
  CompareBitmap(bitmap.get(), kExpectedFilename);

  ASSERT_FALSE(FPDFBitmap_FillRect(
      bitmap.get(), /*left=*/0,
      /*top=*/std::numeric_limits<int>::max(), /*width=*/kWidth,
      /*height=*/std::numeric_limits<int>::max(), 0xFF0000FF));
  CompareBitmap(bitmap.get(), kExpectedFilename);

  // Make sure null bitmap handle does not trigger a crash.
  ASSERT_FALSE(FPDFBitmap_FillRect(nullptr, 0, 0, kWidth, kHeight, 0xFF0000FF));
}

TEST_F(FPDFViewEmbedderTest, BitmapBGRAPremulFormat) {
  static constexpr int kWidth = 100;
  static constexpr int kHeight = 200;
  ScopedFPDFBitmap bitmap(
      FPDFBitmap_CreateEx(kWidth, kHeight, FPDFBitmap_BGRA_Premul, nullptr, 0));
#if defined(PDF_USE_SKIA)
  if (CFX_GEModule::IsSkiaRenderer()) {
    ASSERT_TRUE(bitmap);
    EXPECT_EQ(FPDFBitmap_BGRA_Premul, FPDFBitmap_GetFormat(bitmap.get()));
    return;
  }
#endif
  ASSERT_FALSE(bitmap);
}

TEST_F(FPDFViewEmbedderTest, DocumentVersionInCatalog) {
  ASSERT_TRUE(OpenDocument("version_in_catalog.pdf"));
  int version;
  EXPECT_TRUE(FPDF_GetFileVersion(document(), &version));
  EXPECT_EQ(16, version);
}

TEST_F(FPDFViewEmbedderTest, RenderPageToDisplayList) {
  ASSERT_TRUE(OpenDocument("rectangles.pdf"));
  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);

  std::string display_list = RenderPageToDisplayList(page.get());
  CompareDisplayList(display_list, "rectangles");
}

TEST_F(FPDFViewEmbedderTest, RenderHelloWorldToDisplayList) {
  ASSERT_TRUE(OpenDocument("hello_world.pdf"));
  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);

  std::string display_list = RenderPageToDisplayList(page.get());
  EXPECT_NE(std::string::npos,
            display_list.find("DrawDeviceText font=\"Tinos\" size=12.0000"));
  EXPECT_NE(std::string::npos,
            display_list.find("DrawDeviceText font=\"Arimo\" size=16.0000"));
  EXPECT_NE(std::string::npos, display_list.find("idx=43,u=U+0048"));
}

TEST_F(FPDFViewEmbedderTest, RenderImageToDisplayList) {
  ASSERT_TRUE(OpenDocument("embedded_images.pdf"));
  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);

  std::string display_list = RenderPageToDisplayList(page.get());
  EXPECT_NE(std::string::npos,
            display_list.find("StartDIBits size=[109,88] bpp=24"));
  EXPECT_NE(std::string::npos,
            display_list.find("StartDIBits size=[92,68] bpp=1"));
}

namespace {

// The font of page `page`'s first object, a text object.
const CPDF_Font* FirstTextFont(FPDF_PAGE page) {
  FPDF_PAGEOBJECT text = FPDFPage_GetObject(page, 0);
  return text ? CPDFFontFromFPDFFont(FPDFTextObj_GetFont(text)) : nullptr;
}

}  // namespace

// Each page has its own font dictionary for the same embedded font program:
// the fonts share the document's one decoded copy of it, and closing the
// pages lets the fonts and the program go (with no budget for unused fonts),
// after which the pages draw as before.
TEST_F(FPDFViewEmbedderTest, ClosingPagesReleasesTheirFonts) {
  ASSERT_TRUE(OpenDocument("shared_font_program.pdf"));
  CPDF_DocPageData* page_data =
      CPDF_DocPageData::FromDocument(CPDFDocumentFromFPDFDocument(document()));
  page_data->SetUnusedFontBudgetForTesting(0);

  std::string hashes[2];
  {
    FPDF_PAGE page0 = LoadPage(0);
    FPDF_PAGE page1 = LoadPage(1);
    ASSERT_TRUE(page0);
    ASSERT_TRUE(page1);
    const CPDF_Font* font0 = FirstTextFont(page0);
    const CPDF_Font* font1 = FirstTextFont(page1);
    ASSERT_TRUE(font0);
    ASSERT_TRUE(font1);
    EXPECT_NE(font0, font1);
    EXPECT_EQ(2u, page_data->GetFontCountForTesting());
    EXPECT_EQ(1u, page_data->GetFontFileCountForTesting());
    // One copy of the program, not one per font.
    ASSERT_FALSE(font0->GetFont()->GetFontSpan().empty());
    EXPECT_EQ(font0->GetFont()->GetFontSpan().data(),
              font1->GetFont()->GetFontSpan().data());

    ScopedFPDFBitmap bitmap0 = RenderLoadedPage(page0);
    ScopedFPDFBitmap bitmap1 = RenderLoadedPage(page1);
    hashes[0] = HashBitmap(bitmap0.get());
    hashes[1] = HashBitmap(bitmap1.get());

    UnloadPage(page0);
    // Page 1 still uses its font, and the program.
    EXPECT_EQ(1u, page_data->GetFontCountForTesting());
    EXPECT_EQ(1u, page_data->GetFontFileCountForTesting());
    UnloadPage(page1);
    EXPECT_EQ(0u, page_data->GetFontCountForTesting());
    EXPECT_EQ(0u, page_data->GetFontFileCountForTesting());
  }

  for (int i = 0; i < 2; ++i) {
    FPDF_PAGE page = LoadPage(i);
    ASSERT_TRUE(page);
    ScopedFPDFBitmap bitmap = RenderLoadedPage(page);
    EXPECT_EQ(hashes[i], HashBitmap(bitmap.get()));
    UnloadPage(page);
  }
  EXPECT_EQ(0u, page_data->GetFontCountForTesting());
}

// With the default budget, a font no page uses stays loaded for the next page
// that asks for it.
TEST_F(FPDFViewEmbedderTest, RecentlyUsedFontsStayWithinTheBudget) {
  ASSERT_TRUE(OpenDocument("shared_font_program.pdf"));
  CPDF_DocPageData* page_data =
      CPDF_DocPageData::FromDocument(CPDFDocumentFromFPDFDocument(document()));
  FPDF_PAGE page = LoadPage(0);
  ASSERT_TRUE(page);
  const CPDF_Font* font = FirstTextFont(page);
  ASSERT_TRUE(font);
  UnloadPage(page);
  EXPECT_EQ(1u, page_data->GetFontCountForTesting());

  page = LoadPage(0);
  ASSERT_TRUE(page);
  EXPECT_EQ(font, FirstTextFont(page));
  UnloadPage(page);
}

// Each page of page_work_limits.pdf passes one work limit, at its load or at
// its render, and stops there. Within the limits, and with no limit, the pages
// load and draw in full, and page 0 draws the same pixels.
TEST_F(FPDFViewEmbedderTest, PageWorkLimits) {
  ASSERT_TRUE(OpenDocument("page_work_limits.pdf"));
  // Limits that each page stays within.
  const FPDF_PAGE_WORK_LIMITS kWithin = {1, 1000, 1000, 100000, 1000, 1000000,
                                         1000};
  // AGG counts each dash as a point, and Skia does not.
#if defined(PDF_USE_SKIA)
  const int dashes = CFX_GEModule::IsSkiaRenderer() ? FPDF_PAGE_WORK_NONE
                                                    : FPDF_PAGE_WORK_POINTS;
#else
  const int dashes = FPDF_PAGE_WORK_POINTS;
#endif  // defined(PDF_USE_SKIA)
  struct Case {
    unsigned long long FPDF_PAGE_WORK_LIMITS::* limit;
    unsigned long long value;
    int at_load;
    int at_render;
  };
  const Case kCases[] = {
      {nullptr, 0, FPDF_PAGE_WORK_NONE, FPDF_PAGE_WORK_NONE},
      {&FPDF_PAGE_WORK_LIMITS::objects, 100, FPDF_PAGE_WORK_OBJECTS,
       FPDF_PAGE_WORK_OBJECTS},
      {&FPDF_PAGE_WORK_LIMITS::points, 50, FPDF_PAGE_WORK_POINTS,
       FPDF_PAGE_WORK_POINTS},
      {&FPDF_PAGE_WORK_LIMITS::stream_bytes, 16, FPDF_PAGE_WORK_STREAM_BYTES,
       FPDF_PAGE_WORK_STREAM_BYTES},
      {&FPDF_PAGE_WORK_LIMITS::clip_paths, 100, FPDF_PAGE_WORK_CLIP_PATHS,
       FPDF_PAGE_WORK_CLIP_PATHS},
      {&FPDF_PAGE_WORK_LIMITS::image_bytes, 32, FPDF_PAGE_WORK_NONE,
       FPDF_PAGE_WORK_IMAGE_BYTES},
      {&FPDF_PAGE_WORK_LIMITS::pattern_pixels, 1000, FPDF_PAGE_WORK_NONE,
       FPDF_PAGE_WORK_PATTERN_PIXELS},
      // Upstream fails a check on the first of these pages, and never ends the
      // others. The 1,067 dashes of the second pass the points of kWithin.
      {nullptr, 0, FPDF_PAGE_WORK_NONE, FPDF_PAGE_WORK_NONE},
      {nullptr, 0, FPDF_PAGE_WORK_NONE, dashes},
      {nullptr, 0, FPDF_PAGE_WORK_NONE, FPDF_PAGE_WORK_NONE},
      // A scale that overflows: the stroke draws, and fails no check.
      {nullptr, 0, FPDF_PAGE_WORK_NONE, FPDF_PAGE_WORK_NONE},
      // Saved states and nested marks count as objects, and dash arrays as
      // points.
      {nullptr, 0, FPDF_PAGE_WORK_OBJECTS, FPDF_PAGE_WORK_OBJECTS},
      {nullptr, 0, FPDF_PAGE_WORK_OBJECTS, FPDF_PAGE_WORK_OBJECTS},
      {nullptr, 0, FPDF_PAGE_WORK_POINTS, FPDF_PAGE_WORK_POINTS},
      // Upstream never ends these dashes.
      {nullptr, 0, FPDF_PAGE_WORK_NONE, FPDF_PAGE_WORK_NONE},
  };
  ASSERT_EQ(static_cast<int>(std::size(kCases)),
            FPDF_GetPageCount(document()));
  std::string hashes[2];
  for (int i = 0; i < static_cast<int>(std::size(kCases)); ++i) {
    const Case& c = kCases[i];
    FPDF_PAGE_WORK_LIMITS limits = kWithin;
    // The last pages have no limit of their own to pass, so they skip pass 1.
    for (int pass = 0; pass < 3; ++pass) {
      if (pass == 1 && !c.limit) {
        continue;
      }
      // Pass 0 within the limits, pass 1 past one, pass 2 with no limit.
      if (pass == 1 && c.limit) {
        limits.*(c.limit) = c.value;
      }
      ASSERT_TRUE(
          FPDF_SetPageWorkLimits(document(), pass == 2 ? nullptr : &limits));
      FPDF_PAGE page = LoadPage(i);
      ASSERT_TRUE(page);
      if (i == 0 && pass == 0) {
        // The document counts what it keeps: the objects that it parsed.
        FPDF_PAGE_WORK_LIMITS kept = {1};
        ASSERT_TRUE(FPDF_GetDocumentWork(document(), &kept));
        EXPECT_GT(kept.objects, 0u);
        kept.version = 2;
        EXPECT_FALSE(FPDF_GetDocumentWork(document(), &kept));
      }
      const bool past = pass == 1 || (pass == 0 && !c.limit);
      EXPECT_EQ(past ? c.at_load : FPDF_PAGE_WORK_NONE,
                FPDFPage_GetWorkLimitExceeded(page))
          << i << " " << pass;
      // The render with no form: FPDF_FFLDraw() is a render of its own.
      ScopedFPDFBitmap bitmap = RenderPageWithFlags(page, nullptr, 0);
      EXPECT_EQ(past ? c.at_render : FPDF_PAGE_WORK_NONE,
                FPDFPage_GetWorkLimitExceeded(page))
          << i << " " << pass;
      if (i == 0 && pass != 1) {
        hashes[pass / 2] = HashBitmap(bitmap.get());
      }
      UnloadPage(page);
    }
  }
  EXPECT_EQ(hashes[0], hashes[1]);

  // The fill of page 6 is a tiling pattern, and the call renders nothing.
  {
    FPDF_PAGE_WORK_LIMITS cell = kWithin;
    cell.image_bytes = 4;
    ASSERT_TRUE(FPDF_SetPageWorkLimits(document(), &cell));
    FPDF_PAGE tiled = LoadPage(6);
    ASSERT_TRUE(tiled);
    // Its render as a bitmap has a meter of its own, which the cell passes.
    EXPECT_FALSE(ScopedFPDFBitmap(FPDFPageObj_GetRenderedFillPattern(
        document(), FPDFPage_GetObject(tiled, 0))));
    UnloadPage(tiled);
  }

  // With no limit on the page, the default checks each count alone. It never
  // ends the 1,067 dashes of the one segment of page 8, which pass its points.
  {
    ASSERT_TRUE(FPDF_SetPageWorkLimits(document(), nullptr));
    FPDF_PAGE dashed = LoadPage(8);
    ASSERT_TRUE(dashed);
    const std::string full = HashBitmap(RenderLoadedPage(dashed).get());
    ASSERT_TRUE(FPDF_SetDefaultWorkLimits(&kWithin));
    EXPECT_EQ(full, HashBitmap(RenderLoadedPage(dashed).get()));
    ASSERT_TRUE(FPDF_SetDefaultWorkLimits(nullptr));
    UnloadPage(dashed);
  }

  // A progressive render counts its start and each step together.
  FPDF_PAGE_WORK_LIMITS images = kWithin;
  images.image_bytes = 32;
  ASSERT_TRUE(FPDF_SetPageWorkLimits(document(), &images));
  FPDF_PAGE page = LoadPage(5);
  ASSERT_TRUE(page);
  ScopedFPDFBitmap bitmap(FPDFBitmap_Create(200, 200, 0));
  IFSDK_PAUSE pause = {1, [](IFSDK_PAUSE*) -> FPDF_BOOL { return true; },
                       nullptr};
  int status =
      FPDF_RenderPageBitmap_Start(bitmap.get(), page, 0, 0, 200, 200, 0, 0,
                                  &pause);
  while (status == FPDF_RENDER_TOBECONTINUED) {
    status = FPDF_RenderPage_Continue(page, &pause);
  }
  FPDF_RenderPage_Close(page);
  EXPECT_EQ(FPDF_PAGE_WORK_IMAGE_BYTES, FPDFPage_GetWorkLimitExceeded(page));
  UnloadPage(page);

  FPDF_PAGE_WORK_LIMITS version2 = kWithin;
  version2.version = 2;
  EXPECT_FALSE(FPDF_SetPageWorkLimits(document(), &version2));
}

// A JPX decode fails when what OpenJPEG allocates for it does not fit in the
// image bytes that remain on the render, and what it keeps counts after the
// colours of a palette and the conversion of YCbCr. A conversion that does not
// fit fails the image. A realloc counts only its growth.
TEST_F(FPDFViewEmbedderTest, PageWorkLimitsCountJpxDecode) {
  ASSERT_TRUE(OpenDocument("jpx_decode_bytes.pdf"));
  {
    // The palette makes 255 components of 256 KB from one, past 8 MB.
    const FPDF_PAGE_WORK_LIMITS limits = {1, 1000, 1000, 1000000, 8000000,
                                          1000000, 1000};
    ASSERT_TRUE(FPDF_SetPageWorkLimits(document(), &limits));
    ScopedPage page = LoadScopedPage(0);
    ASSERT_TRUE(page);
    // The render with no form: FPDF_FFLDraw() is a render of its own.
    ScopedFPDFBitmap bitmap = RenderPage(page.get());
    EXPECT_EQ(FPDF_PAGE_WORK_IMAGE_BYTES,
              FPDFPage_GetWorkLimitExceeded(page.get()));
  }
  {
    // Each 4:2:0 image keeps 3 MB after its conversion to RGB and a bitmap of
    // 768 KB, and its decode allocates about 5.9 MB. Under 15 MB, the fourth
    // decode does not fit after three kept. At 1.5 MB kept for each, the size
    // of the components before the conversion, it would.
    const FPDF_PAGE_WORK_LIMITS limits = {1, 1000, 1000, 1000000, 15000000,
                                          1000000, 1000};
    ASSERT_TRUE(FPDF_SetPageWorkLimits(document(), &limits));
    ScopedPage page = LoadScopedPage(1);
    ASSERT_TRUE(page);
    ScopedFPDFBitmap bitmap = RenderPage(page.get());
    EXPECT_EQ(FPDF_PAGE_WORK_IMAGE_BYTES,
              FPDFPage_GetWorkLimitExceeded(page.get()));
    // The first image, at the top left, is grey; the fourth, at the bottom
    // right, did not draw.
    ASSERT_EQ(1024, FPDFBitmap_GetHeight(bitmap.get()));
    const size_t stride = FPDFBitmap_GetStride(bitmap.get());
    auto pixels = UNSAFE_TODO(pdfium::span(
        static_cast<const uint8_t*>(FPDFBitmap_GetBuffer(bitmap.get())),
        1024 * stride));
    EXPECT_EQ(0x80, pixels[256 * stride + 256 * 4]);
    EXPECT_EQ(0xff, pixels[768 * stride + 768 * 4]);
  }
  CloseDocument();
  {
    // 84 tile-parts of 44 KB in all. OpenJPEG grows the buffer of the tile at
    // each, and a count of each new size would pass 3 MB. The growth fits in
    // 2.4 MB, and the image draws.
    ASSERT_TRUE(OpenDocument("jpx_tile_parts.pdf"));
    const FPDF_PAGE_WORK_LIMITS limits = {1, 1000, 1000, 1000000, 2400000,
                                          1000000, 1000};
    ASSERT_TRUE(FPDF_SetPageWorkLimits(document(), &limits));
    ScopedPage page = LoadScopedPage(0);
    ASSERT_TRUE(page);
    ScopedFPDFBitmap bitmap = RenderPage(page.get());
    EXPECT_EQ(FPDF_PAGE_WORK_NONE, FPDFPage_GetWorkLimitExceeded(page.get()));
    ASSERT_EQ(256, FPDFBitmap_GetHeight(bitmap.get()));
    const size_t stride = FPDFBitmap_GetStride(bitmap.get());
    auto pixels = UNSAFE_TODO(pdfium::span(
        static_cast<const uint8_t*>(FPDFBitmap_GetBuffer(bitmap.get())),
        256 * stride));
    EXPECT_EQ(0x2c, pixels[128 * stride + 128 * 4]);
  }
  CloseDocument();
  {
    // Under the default, which checks each count alone, the decode of the
    // sYCC image fits in 6 MB, but its conversion to RGB does not. The image
    // fails, and does not draw its YCbCr samples as RGB.
    ASSERT_TRUE(OpenDocument("jpx_sycc444.pdf"));
    ASSERT_TRUE(FPDF_SetPageWorkLimits(document(), nullptr));
    const FPDF_PAGE_WORK_LIMITS limits = {1, 1000, 1000, 1000000, 6000000,
                                          1000000, 1000};
    ASSERT_TRUE(FPDF_SetDefaultWorkLimits(&limits));
    ScopedPage page = LoadScopedPage(0);
    ASSERT_TRUE(page);
    ScopedFPDFBitmap bitmap = RenderPage(page.get());
    ASSERT_TRUE(FPDF_SetDefaultWorkLimits(nullptr));
    ASSERT_EQ(512, FPDFBitmap_GetHeight(bitmap.get()));
    const size_t stride = FPDFBitmap_GetStride(bitmap.get());
    auto pixels = UNSAFE_TODO(pdfium::span(
        static_cast<const uint8_t*>(FPDFBitmap_GetBuffer(bitmap.get())),
        512 * stride));
    EXPECT_EQ(0xff, pixels[256 * stride + 256 * 4]);
  }
}

// A load that a limit stops leaves nothing of its work in the caches of the
// document. Page 0 stops at its 60 characters, before the Type 3 font loads
// its glyph. With no limit, both pages then draw as they draw in a document
// that never stopped.
TEST_F(FPDFViewEmbedderTest, PageWorkLimitsLeaveNoPartOfAResult) {
  std::string fresh[2];
  {
    ASSERT_TRUE(OpenDocument("page_work_reuse.pdf"));
    for (int i = 0; i < 2; ++i) {
      FPDF_PAGE page = LoadPage(i);
      ASSERT_TRUE(page);
      fresh[i] = HashBitmap(RenderLoadedPage(page).get());
      UnloadPage(page);
    }
    CloseDocument();
  }
  ASSERT_TRUE(OpenDocument("page_work_reuse.pdf"));
  FPDF_PAGE_WORK_LIMITS limits = {1, 0, 50, 0, 0, 0, 0};
  ASSERT_TRUE(FPDF_SetPageWorkLimits(document(), &limits));
  FPDF_PAGE page = LoadPage(0);
  ASSERT_TRUE(page);
  EXPECT_EQ(FPDF_PAGE_WORK_POINTS, FPDFPage_GetWorkLimitExceeded(page));
  UnloadPage(page);
  ASSERT_TRUE(FPDF_SetPageWorkLimits(document(), nullptr));
  for (int i : {1, 0}) {
    page = LoadPage(i);
    ASSERT_TRUE(page);
    EXPECT_EQ(fresh[i], HashBitmap(RenderLoadedPage(page).get())) << i;
    UnloadPage(page);
  }
}
