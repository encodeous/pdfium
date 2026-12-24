// Copyright 2026 The PDFium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "core/fpdfapi/page/cpdf_dib.h"

#include <stdint.h>

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/fpdfapi/page/test_with_page_module.h"
#include "core/fpdfapi/parser/cpdf_array.h"
#include "core/fpdfapi/parser/cpdf_boolean.h"
#include "core/fpdfapi/parser/cpdf_dictionary.h"
#include "core/fpdfapi/parser/cpdf_name.h"
#include "core/fpdfapi/parser/cpdf_number.h"
#include "core/fpdfapi/parser/cpdf_reference.h"
#include "core/fpdfapi/parser/cpdf_stream.h"
#include "core/fpdfapi/parser/cpdf_test_document.h"
#include "core/fxcrt/data_vector.h"
#include "core/fxcrt/retain_ptr.h"
#include "core/fxcrt/span.h"
#include "core/fxge/dib/fx_dib.h"
#include "testing/gmock/include/gmock/gmock.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "testing/utils/file_util.h"
#include "testing/utils/path_service.h"

namespace {

using CPDFDIBTest = TestWithPageModule;

// The width every test uses. Two pixels is enough to catch a wrong stride.
constexpr int kWidth = 2;

// Builds an uncompressed 2x1 DeviceRGB image XObject with the given sample
// data and loads it as a CPDF_DIB. The DIB stores 24bpp images as kBgr, so
// the scanline it returns is the default-decode translation of `data`.
RetainPtr<CPDF_DIB> LoadDeviceRgbImage(CPDF_Document* doc,
                                       int bits_per_component,
                                       DataVector<uint8_t> data) {
  auto dict = pdfium::MakeRetain<CPDF_Dictionary>();
  dict->SetNewFor<CPDF_Name>("Type", "XObject");
  dict->SetNewFor<CPDF_Name>("Subtype", "Image");
  dict->SetNewFor<CPDF_Number>("Width", kWidth);
  dict->SetNewFor<CPDF_Number>("Height", 1);
  dict->SetNewFor<CPDF_Number>("BitsPerComponent", bits_per_component);
  dict->SetNewFor<CPDF_Name>("ColorSpace", "DeviceRGB");
  auto stream =
      pdfium::MakeRetain<CPDF_Stream>(std::move(data), std::move(dict));
  auto dib = pdfium::MakeRetain<CPDF_DIB>(doc, std::move(stream));
  if (!dib->Load()) {
    return nullptr;
  }
  return dib;
}

std::vector<uint8_t> LoadTestFile(const char* filename) {
  std::string file_path = PathService::GetTestFilePath(filename);
  return GetFileContents(file_path.c_str());
}

// Loads a 2x1 image whose colour space is a Lab ICC profile. The a* and b* of
// the /Range go from `ab_min` to `ab_max`. With `has_decode`, a /Decode
// repeats the /Range.
RetainPtr<CPDF_DIB> LoadLabProfileImage(CPDF_TestDocument* doc,
                                        int bits_per_component,
                                        DataVector<uint8_t> data,
                                        int ab_min,
                                        int ab_max,
                                        bool has_decode) {
  auto add_range = [&](CPDF_Dictionary* dict, const char* key) {
    auto range = dict->SetNewFor<CPDF_Array>(key);
    for (int value : {0, 100, ab_min, ab_max, ab_min, ab_max}) {
      range->AppendNew<CPDF_Number>(value);
    }
  };
  const std::vector<uint8_t> icc = LoadTestFile("lab_profile.icc");
  auto icc_dict = pdfium::MakeRetain<CPDF_Dictionary>();
  icc_dict->SetNewFor<CPDF_Number>("N", 3);
  add_range(icc_dict.Get(), "Range");
  auto icc_stream = doc->NewIndirect<CPDF_Stream>(
      DataVector<uint8_t>(icc.begin(), icc.end()), std::move(icc_dict));

  auto dict = pdfium::MakeRetain<CPDF_Dictionary>();
  dict->SetNewFor<CPDF_Name>("Type", "XObject");
  dict->SetNewFor<CPDF_Name>("Subtype", "Image");
  dict->SetNewFor<CPDF_Number>("Width", kWidth);
  dict->SetNewFor<CPDF_Number>("Height", 1);
  dict->SetNewFor<CPDF_Number>("BitsPerComponent", bits_per_component);
  auto color_space = dict->SetNewFor<CPDF_Array>("ColorSpace");
  color_space->AppendNew<CPDF_Name>("ICCBased");
  color_space->AppendNew<CPDF_Reference>(doc, icc_stream->GetObjNum());
  if (has_decode) {
    add_range(dict.Get(), "Decode");
  }
  auto stream =
      pdfium::MakeRetain<CPDF_Stream>(std::move(data), std::move(dict));
  auto dib = pdfium::MakeRetain<CPDF_DIB>(doc, std::move(stream));
  if (!dib->Load()) {
    return nullptr;
  }
  return dib;
}

RetainPtr<CPDF_DIB> LoadJpxImageMask(CPDF_Document* doc,
                                     int width,
                                     int height,
                                     pdfium::span<const uint8_t> data,
                                     std::optional<int> bits_per_component,
                                     const char* color_space,
                                     bool invert_decode) {
  auto dict = pdfium::MakeRetain<CPDF_Dictionary>();
  dict->SetNewFor<CPDF_Name>("Type", "XObject");
  dict->SetNewFor<CPDF_Name>("Subtype", "Image");
  dict->SetNewFor<CPDF_Number>("Width", width);
  dict->SetNewFor<CPDF_Number>("Height", height);
  dict->SetNewFor<CPDF_Boolean>("ImageMask", true);
  dict->SetNewFor<CPDF_Name>("Filter", "JPXDecode");
  if (bits_per_component.has_value()) {
    dict->SetNewFor<CPDF_Number>("BitsPerComponent",
                                 bits_per_component.value());
  }
  if (color_space) {
    dict->SetNewFor<CPDF_Name>("ColorSpace", color_space);
  }
  if (invert_decode) {
    auto decode = dict->SetNewFor<CPDF_Array>("Decode");
    decode->AppendNew<CPDF_Number>(1);
    decode->AppendNew<CPDF_Number>(0);
  }
  auto stream = pdfium::MakeRetain<CPDF_Stream>(
      DataVector<uint8_t>(data.begin(), data.end()), std::move(dict));
  auto dib = pdfium::MakeRetain<CPDF_DIB>(doc, std::move(stream));
  if (!dib->Load()) {
    return nullptr;
  }
  return dib;
}

}  // namespace

// Fewer than 8 bits per component: each component is read out of the bit
// stream and scaled to 8 bits.
TEST_F(CPDFDIBTest, DefaultDecode4BitsPerComponent) {
  CPDF_TestDocument doc;
  // Two pixels of 3 components at 4 bits each: R=0x0 G=0x8 B=0xf, then
  // R=0xf G=0x0 B=0x8.
  DataVector<uint8_t> data = {0x08, 0xff, 0x08};
  RetainPtr<CPDF_DIB> dib =
      LoadDeviceRgbImage(&doc, /*bits_per_component=*/4, std::move(data));
  ASSERT_TRUE(dib);
  // Each 4-bit sample scaled by 255 / 15, stored blue, green, red.
  EXPECT_THAT(dib->GetScanline(0),
              testing::ElementsAre(0xff, 0x88, 0x00, 0x88, 0x00, 0xff));
}

// 8 bits per component is a plain RGB-to-BGR swap.
TEST_F(CPDFDIBTest, DefaultDecode8BitsPerComponent) {
  CPDF_TestDocument doc;
  DataVector<uint8_t> data = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
  RetainPtr<CPDF_DIB> dib =
      LoadDeviceRgbImage(&doc, /*bits_per_component=*/8, std::move(data));
  ASSERT_TRUE(dib);
  EXPECT_THAT(dib->GetScanline(0),
              testing::ElementsAre(0x33, 0x22, 0x11, 0x66, 0x55, 0x44));
}

// 16 bits per component keeps the high byte of each big-endian sample.
TEST_F(CPDFDIBTest, DefaultDecode16BitsPerComponent) {
  CPDF_TestDocument doc;
  // Two pixels, samples big-endian: R=0x1122 G=0x3344 B=0x5566, then
  // R=0x7788 G=0x99aa B=0xbbcc.
  DataVector<uint8_t> data = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66,
                              0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc};
  RetainPtr<CPDF_DIB> dib =
      LoadDeviceRgbImage(&doc, /*bits_per_component=*/16, std::move(data));
  ASSERT_TRUE(dib);
  EXPECT_THAT(dib->GetScanline(0),
              testing::ElementsAre(0x55, 0x33, 0x11, 0xbb, 0x99, 0x77));
}

// The default /Decode of an image is the /Range of its Lab profile. The same
// colours give the same pixels in each depth, with a /Decode and with none.
TEST_F(CPDFDIBTest, LabProfileDefaultDecodeIsItsRange) {
  // Two pixels: 9, 12, 2 and 5, 4, 10 of 15.
  const DataVector<uint8_t> k4Bits = {0x9c, 0x25, 0x4a};
  const DataVector<uint8_t> k8Bits = {0x99, 0xcc, 0x22, 0x55, 0x44, 0xaa};
  const DataVector<uint8_t> k16Bits = {0x99, 0x99, 0xcc, 0xcc, 0x22, 0x22,
                                       0x55, 0x55, 0x44, 0x44, 0xaa, 0xaa};
  struct Range {
    int min;
    int max;
  };
  for (const Range& range : {Range{-128, 127}, Range{-100, 100}}) {
    SCOPED_TRACE(range.min);
    CPDF_TestDocument doc;
    auto load = [&](int bits, const DataVector<uint8_t>& data, bool decode) {
      return LoadLabProfileImage(&doc, bits, data, range.min, range.max,
                                 decode);
    };
    RetainPtr<CPDF_DIB> expected = load(8, k8Bits, /*decode=*/true);
    ASSERT_TRUE(expected);
    const DataVector<uint8_t> line(expected->GetScanline(0).begin(),
                                   expected->GetScanline(0).end());
    ASSERT_EQ(6u, line.size());
    // The first pixel is violet, the second is green. Stored blue, green, red.
    EXPECT_GT(line[0], line[1] + 50);
    EXPECT_GT(line[2], line[1] + 50);
    EXPECT_GT(line[4], line[3] + 50);
    EXPECT_GT(line[4], line[5] + 50);

    auto expect_same = [&](RetainPtr<CPDF_DIB> dib) {
      ASSERT_TRUE(dib);
      pdfium::span<const uint8_t> actual = dib->GetScanline(0);
      ASSERT_EQ(line.size(), actual.size());
      for (size_t i = 0; i < line.size(); ++i) {
        EXPECT_NEAR(line[i], actual[i], 1) << i;
      }
    };
    expect_same(load(4, k4Bits, /*decode=*/false));
    expect_same(load(16, k16Bits, /*decode=*/false));
    if (range.min == -128) {
      // The 8-bit path without a /Decode knows only this range.
      expect_same(load(8, k8Bits, /*decode=*/false));
    }
  }
}

TEST_F(CPDFDIBTest, JpxImageMaskWithoutBitsPerComponent) {
  const std::vector<uint8_t> j2k_data = LoadTestFile("jpx_1bit_10x2.j2k");
  ASSERT_FALSE(j2k_data.empty());
  CPDF_TestDocument doc;
  RetainPtr<CPDF_DIB> dib = LoadJpxImageMask(
      &doc, /*width=*/10, /*height=*/2, j2k_data,
      /*bits_per_component=*/std::nullopt, /*color_space=*/nullptr,
      /*invert_decode=*/false);
  ASSERT_TRUE(dib);
  EXPECT_EQ(FXDIB_Format::k1bppMask, dib->GetFormat());
  EXPECT_THAT(dib->GetScanline(0), testing::ElementsAre(0x53, 0x7f));
  EXPECT_THAT(dib->GetScanline(1), testing::ElementsAre(0xac, 0xbf));
}

TEST_F(CPDFDIBTest, JpxImageMaskIgnoresColorSpace) {
  const std::vector<uint8_t> j2k_data = LoadTestFile("jpx_1bit_10x2.j2k");
  ASSERT_FALSE(j2k_data.empty());
  CPDF_TestDocument doc;
  RetainPtr<CPDF_DIB> dib =
      LoadJpxImageMask(&doc, /*width=*/10, /*height=*/2, j2k_data,
                       /*bits_per_component=*/1, /*color_space=*/"DeviceRGB",
                       /*invert_decode=*/true);
  ASSERT_TRUE(dib);
  EXPECT_EQ(FXDIB_Format::k1bppMask, dib->GetFormat());
  EXPECT_FALSE(dib->GetColorSpace());
  EXPECT_THAT(dib->GetScanline(0), testing::ElementsAre(0xac, 0x80));
  EXPECT_THAT(dib->GetScanline(1), testing::ElementsAre(0x53, 0x40));
}

TEST_F(CPDFDIBTest, JpxImageMaskRejectsInvalidStreams) {
  const std::vector<uint8_t> gray_data = LoadTestFile("gray.jp2");
  ASSERT_FALSE(gray_data.empty());
  const std::vector<uint8_t> rgb_data = LoadTestFile("jpx_1bit_rgb_2x2.j2k");
  ASSERT_FALSE(rgb_data.empty());
  const std::vector<uint8_t> mask_data = LoadTestFile("jpx_1bit_10x2.j2k");
  ASSERT_FALSE(mask_data.empty());

  CPDF_TestDocument doc;
  EXPECT_FALSE(LoadJpxImageMask(&doc, /*width=*/4, /*height=*/4, gray_data,
                                /*bits_per_component=*/1,
                                /*color_space=*/nullptr,
                                /*invert_decode=*/false));
  EXPECT_FALSE(LoadJpxImageMask(&doc, /*width=*/2, /*height=*/2, rgb_data,
                                /*bits_per_component=*/1,
                                /*color_space=*/nullptr,
                                /*invert_decode=*/false));
  // Codestream dimensions smaller than dictionary /Width or /Height.
  EXPECT_FALSE(LoadJpxImageMask(&doc, /*width=*/11, /*height=*/2, mask_data,
                                /*bits_per_component=*/1,
                                /*color_space=*/nullptr,
                                /*invert_decode=*/false));
  EXPECT_FALSE(LoadJpxImageMask(&doc, /*width=*/10, /*height=*/3, mask_data,
                                /*bits_per_component=*/1,
                                /*color_space=*/nullptr,
                                /*invert_decode=*/false));
}
