// Copyright 2026 The PDFium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <algorithm>
#include <array>
#include <deque>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <shared_mutex>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include "core/fxcrt/work_meter.h"
#include "fpdfsdk/cpdfsdk_helpers.h"
#include "public/cpp/fpdf_scopers.h"
#include "public/fpdf_annot.h"
#include "public/fpdf_doc.h"
#include "public/fpdf_edit.h"
#include "public/fpdf_formfill.h"
#include "public/fpdf_sysfontinfo.h"
#include "public/fpdf_text.h"
#include "public/fpdf_threads.h"
#include "public/fpdfview.h"
#include "testing/embedder_test.h"
#include "testing/embedder_test_environment.h"
#include "testing/fx_string_testhelpers.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "testing/utils/hash.h"
#include "testing/utils/path_service.h"

// The tests of the calls of fpdf_threads.h. The stress tests hold a lock of
// the document as fpdf_threads.h asks of an embedder. Run them under
// ThreadSanitizer, which finds the races that they reach.
class FPDFThreadsEmbedderTest : public EmbedderTest {
 protected:
  static constexpr int kThreads = 8;
  // The tiles on each side of a page. All tiles have one size.
  static constexpr int kSide = 4;
  static constexpr int kScale = 2;

  // The test runs with the work limits that Paperlark sets.
  void SetUp() override {
    EmbedderTest::SetUp();
    FPDF_SetDefaultWorkLimits(&kWorkLimits);
  }

  void Open(const char* file) {
    ASSERT_TRUE(OpenDocument(file));
    FPDF_SetPageWorkLimits(document(), &kWorkLimits);
  }

  // The page, the column and the row of a tile. The column kSide marks the
  // first tile of a page that a thread loads, with no annotation and no form
  // field. The column kSide + 1 marks the text of the page.
  using Tile = std::tuple<int, int, int>;

  // Renders `tile` with its annotations and its form fields, and returns the
  // hash of its pixels, or an empty string when the render stopped.
  std::string RenderTile(FPDF_PAGE page, const Tile& tile, FPDF_WORK work) {
    if (std::get<1>(tile) == kSide) {
      return RenderContent(page, work);
    }
    if (std::get<1>(tile) == kSide + 1) {
      return HashText(page, work);
    }
    const int width = static_cast<int>(FPDF_GetPageWidthF(page)) * kScale;
    const int height = static_cast<int>(FPDF_GetPageHeightF(page)) * kScale;
    const int tile_width = width / kSide;
    const int tile_height = height / kSide;
    ScopedFPDFBitmap bitmap(FPDFBitmap_Create(tile_width, tile_height, 0));
    FPDFBitmap_FillRect(bitmap.get(), 0, 0, tile_width, tile_height,
                        0xFFFFFFFF);
    const int x = -std::get<1>(tile) * tile_width;
    const int y = -std::get<2>(tile) * tile_height;
    if (!FPDF_RenderPageBitmapWithWork(bitmap.get(), page, x, y, width, height,
                                       0, FPDF_ANNOT, work) ||
        !FPDF_FFLDrawWithWork(form_handle(), bitmap.get(), page, x, y, width,
                              height, 0, FPDF_ANNOT, work)) {
      return std::string();
    }
    return HashBitmap(bitmap.get());
  }

  // Renders the content of the first tile of `page`.
  static std::string RenderContent(FPDF_PAGE page, FPDF_WORK work) {
    const int width = static_cast<int>(FPDF_GetPageWidthF(page)) * kScale;
    const int height = static_cast<int>(FPDF_GetPageHeightF(page)) * kScale;
    ScopedFPDFBitmap bitmap(
        FPDFBitmap_Create(width / kSide, height / kSide, 0));
    FPDFBitmap_FillRect(bitmap.get(), 0, 0, width / kSide, height / kSide,
                        0xFFFFFFFF);
    if (!FPDF_RenderPageBitmapWithWork(bitmap.get(), page, 0, 0, width, height,
                                       0, 0, work)) {
      return std::string();
    }
    return HashBitmap(bitmap.get());
  }

  // Loads page `index` of the open document with `work`, prepares its
  // annotations, and renders all of it with them and its form fields.
  // Returns the hash of the pixels, or an empty string when the work stopped.
  std::string LoadAndRender(int index, FPDF_WORK work) {
    // The page tree finds the page, under the exclusive lock.
    FS_SIZEF size;
    EXPECT_TRUE(FPDF_GetPageSizeByIndexF(document(), index, &size));
    ScopedFPDFPage page(FPDF_LoadPageWithWork(document(), index, work));
    if (!page) {
      return std::string();
    }
    EXPECT_TRUE(FPDFPage_PrepareAnnots(page.get()));
    const int width = static_cast<int>(size.width);
    const int height = static_cast<int>(size.height);
    ScopedFPDFBitmap bitmap(FPDFBitmap_Create(width, height, 0));
    FPDFBitmap_FillRect(bitmap.get(), 0, 0, width, height, 0xFFFFFFFF);
    if (!FPDF_RenderPageBitmapWithWork(bitmap.get(), page.get(), 0, 0, width,
                                       height, 0, FPDF_ANNOT, work) ||
        !FPDF_FFLDrawWithWork(form_handle(), bitmap.get(), page.get(), 0, 0,
                              width, height, 0, FPDF_ANNOT, work)) {
      return std::string();
    }
    return HashBitmap(bitmap.get());
  }

  // Loads the text of `page` as if it had no /Rotate, and returns the hash of
  // what each read of a char gives, or an empty string when the load stopped.
  static std::string HashText(FPDF_PAGE page, FPDF_WORK work) {
    ScopedFPDFTextPage text(FPDFText_LoadUnrotatedPage(page, work));
    if (!text) {
      return std::string();
    }
    std::string bytes;
    auto add = [&bytes](const auto& value) {
      bytes.append(reinterpret_cast<const char*>(&value), sizeof(value));
    };
    for (int i = 0; i < FPDFText_CountChars(text.get()); ++i) {
      FS_RECTF loose = {};
      FS_MATRIX matrix = {};
      std::array<double, 4> box = {};
      std::array<unsigned int, 4> color = {};
      FPDFText_GetLooseCharBox(text.get(), i, &loose);
      FPDFText_GetMatrix(text.get(), i, &matrix);
      FPDFText_GetCharBox(text.get(), i, &box[0], &box[1], &box[2], &box[3]);
      FPDFText_GetFillColor(text.get(), i, &color[0], &color[1], &color[2],
                            &color[3]);
      add(FPDFText_GetUnicode(text.get(), i));
      add(FPDFText_IsHyphen(text.get(), i));
      add(FPDFText_IsGenerated(text.get(), i));
      add(FPDFText_GetFontSize(text.get(), i));
      add(!!FPDFText_GetTextObject(text.get(), i));
      add(loose);
      add(matrix);
      add(box);
      add(color);
    }
    return GenerateMD5Base16(pdfium::as_byte_span(bytes));
  }

  // Reads each object of `page`, its fonts and its images, its links and
  // `dests`, as Paperlark reads them under the shared lock. Returns the hash
  // of what the reads give.
  static std::string HashReads(FPDF_DOCUMENT document,
                               FPDF_PAGE page,
                               const std::vector<FPDF_DEST>& dests) {
    std::string bytes;
    auto add = [&bytes](const auto& value) {
      bytes.append(reinterpret_cast<const char*>(&value), sizeof(value));
    };
    auto add_text = [&bytes](auto get) {
      std::vector<char> buffer(get(nullptr, 0));
      get(buffer.data(), buffer.size());
      bytes.append(buffer.begin(), buffer.end());
    };
    auto read = [&](auto& self, FPDF_PAGEOBJECT object) -> void {
      const int type = FPDFPageObj_GetType(object);
      std::array<float, 4> bounds = {};
      FS_MATRIX matrix = {};
      std::array<unsigned int, 8> colors = {};
      float stroke_width = 0;
      FPDFPageObj_GetBounds(object, &bounds[0], &bounds[1], &bounds[2],
                            &bounds[3]);
      FPDFPageObj_GetMatrix(object, &matrix);
      FPDFPageObj_GetFillColor(object, &colors[0], &colors[1], &colors[2],
                               &colors[3]);
      FPDFPageObj_GetStrokeColor(object, &colors[4], &colors[5], &colors[6],
                                 &colors[7]);
      FPDFPageObj_GetStrokeWidth(object, &stroke_width);
      add(type);
      add(bounds);
      add(matrix);
      add(colors);
      add(stroke_width);
      add(FPDFPageObj_GetDashCount(object));
      for (int i = 0; i < FPDFPath_CountSegments(object); ++i) {
        FPDF_PATHSEGMENT segment = FPDFPath_GetPathSegment(object, i);
        float x = 0;
        float y = 0;
        FPDFPathSegment_GetPoint(segment, &x, &y);
        add(x);
        add(y);
        add(FPDFPathSegment_GetType(segment));
        add(FPDFPathSegment_GetClose(segment));
      }
      if (type == FPDF_PAGEOBJ_TEXT) {
        float size = 0;
        FPDFTextObj_GetFontSize(object, &size);
        add(size);
        add(FPDFTextObj_CountCharCodes(object));
        add(FPDFTextObj_GetTextRenderMode(object));
        FPDF_FONT font = FPDFTextObj_GetFont(object);
        add_text([font](char* buffer, size_t length) {
          return FPDFFont_GetBaseFontName(font, buffer, length);
        });
        add(FPDFFont_GetFlags(font));
        add(FPDFFont_GetWeight(font));
        add(FPDFFont_GetIsEmbedded(font));
        std::array<float, 2> metrics = {};
        FPDFFont_GetAscent(font, size, &metrics[0]);
        FPDFFont_GetDescent(font, size, &metrics[1]);
        add(metrics);
        // The widths and the outlines of a substitute font vary its
        // multiple master face to the widths of the file.
        for (uint32_t glyph = 'A'; glyph <= 'z'; ++glyph) {
          float width = 0;
          FPDFFont_GetGlyphWidth(font, glyph, size, &width);
          add(width);
          FPDF_GLYPHPATH path = FPDFFont_GetGlyphPath(font, glyph, size);
          for (int i = 0; i < FPDFGlyphPath_CountGlyphSegments(path); ++i) {
            float x = 0;
            float y = 0;
            FPDFPathSegment_GetPoint(FPDFGlyphPath_GetGlyphPathSegment(path, i),
                                     &x, &y);
            add(x);
            add(y);
          }
        }
      }
      if (type == FPDF_PAGEOBJ_IMAGE) {
        std::array<unsigned int, 2> size = {};
        FPDFImageObj_GetImagePixelSize(object, &size[0], &size[1]);
        add(size);
        for (int i = 0; i < FPDFImageObj_GetImageFilterCount(object); ++i) {
          add_text([object, i](char* buffer, unsigned long length) {
            return FPDFImageObj_GetImageFilter(object, i, buffer, length);
          });
        }
        add_text([object](char* buffer, unsigned long length) {
          return FPDFImageObj_GetImageDataRaw(object, buffer, length);
        });
        ScopedFPDFBitmap bitmap(FPDFImageObj_GetBitmap(object));
        bytes += bitmap ? HashBitmap(bitmap.get()) : std::string("none");
      }
      for (int i = 0; i < FPDFFormObj_CountObjects(object); ++i) {
        self(self, FPDFFormObj_GetObject(object, i));
      }
    };
    for (int i = 0; i < FPDFPage_CountObjects(page); ++i) {
      read(read, FPDFPage_GetObject(page, i));
    }
    int position = 0;
    FPDF_LINK link = nullptr;
    while (FPDFLink_Enumerate(page, &position, &link)) {
      FS_RECTF rect = {};
      FPDFLink_GetAnnotRect(link, &rect);
      add(rect);
      FPDF_ACTION action = FPDFLink_GetAction(link);
      add(FPDFAction_GetType(action));
      add_text([document, action](char* buffer, unsigned long length) {
        return FPDFAction_GetURIPath(document, action, buffer, length);
      });
    }
    for (FPDF_DEST dest : dests) {
      std::array<FPDF_BOOL, 3> has = {};
      std::array<FS_FLOAT, 3> location = {};
      FPDFDest_GetLocationInPage(dest, &has[0], &has[1], &has[2], &location[0],
                                 &location[1], &location[2]);
      unsigned long count = 4;
      std::array<FS_FLOAT, 4> params = {};
      add(FPDFDest_GetView(dest, &count, params.data()));
      add(has);
      add(location);
      add(params);
    }
    return GenerateMD5Base16(pdfium::as_byte_span(bytes));
  }

  // Reads the titles and the actions of the outline.
  static std::string HashOutline(FPDF_DOCUMENT document) {
    std::string bytes;
    auto walk = [&](auto& self, FPDF_BOOKMARK parent) -> void {
      for (FPDF_BOOKMARK item = FPDFBookmark_GetFirstChild(document, parent);
           item; item = FPDFBookmark_GetNextSibling(document, item)) {
        std::vector<char> title(FPDFBookmark_GetTitle(item, nullptr, 0));
        FPDFBookmark_GetTitle(item, title.data(), title.size());
        bytes.append(title.begin(), title.end());
        bytes +=
            std::to_string(FPDFAction_GetType(FPDFBookmark_GetAction(item)));
        self(self, item);
      }
    };
    walk(walk, nullptr);
    return bytes;
  }

  // Renders all of `page` at its size, with no annotation.
  static std::string RenderWhole(FPDF_PAGE page, FPDF_WORK work) {
    const int width = static_cast<int>(FPDF_GetPageWidthF(page));
    const int height = static_cast<int>(FPDF_GetPageHeightF(page));
    ScopedFPDFBitmap bitmap(FPDFBitmap_Create(width, height, 0));
    FPDFBitmap_FillRect(bitmap.get(), 0, 0, width, height, 0xFFFFFFFF);
    if (!FPDF_RenderPageBitmapWithWork(bitmap.get(), page, 0, 0, width, height,
                                       0, 0, work)) {
      return std::string();
    }
    return HashBitmap(bitmap.get());
  }

  // Renders each tile of each page on one thread, in order.
  std::map<Tile, std::string> RenderAlone(const char* file) {
    std::map<Tile, std::string> hashes;
    Open(file);
    for (int i = 0; i < FPDF_GetPageCount(document()); ++i) {
      FPDF_PAGE page = LoadPage(i);
      EXPECT_TRUE(page);
      EXPECT_TRUE(FPDFPage_PrepareAnnots(page));
      for (int x = 0; x <= kSide + 1; ++x) {
        for (int y = 0; y < (x < kSide ? kSide : 1); ++y) {
          ScopedFPDFWork work(FPDFWork_Create());
          hashes[{i, x, y}] = RenderTile(page, {i, x, y}, work.get());
        }
      }
      UnloadPage(page);
    }
    CloseDocument();
    return hashes;
  }

  // Renders each tile of each page on `kThreads` threads, in an order that
  // `seed` gives. Other threads load each page again, and render it. A third
  // of the loads and the renders are cancelled at a check that `seed` gives,
  // and run again later.
  std::map<Tile, std::string> RenderAtOnce(const char* file, uint32_t seed) {
    Open(file);
    std::vector<FPDF_PAGE> pages;
    for (int i = 0; i < FPDF_GetPageCount(document()); ++i) {
      pages.push_back(LoadPage(i));
      EXPECT_TRUE(pages.back());
      EXPECT_TRUE(FPDFPage_PrepareAnnots(pages.back()));
    }
    // A tile and the check at which its render is cancelled, or 0.
    std::deque<std::pair<Tile, int>> jobs;
    std::mt19937 random(seed);
    for (int i = 0; i < static_cast<int>(pages.size()); ++i) {
      for (int x = 0; x <= kSide + 1; ++x) {
        for (int y = 0; y < (x < kSide ? kSide : 1); ++y) {
          const int cancel = random() % 3 == 0 ? 1 + random() % 400 : 0;
          jobs.push_back({{i, x, y}, cancel});
        }
      }
    }
    std::shuffle(jobs.begin(), jobs.end(), random);

    std::mutex jobs_lock;
    std::map<Tile, std::string> hashes;
    std::shared_mutex document_lock;
    auto run = [&] {
      while (true) {
        std::pair<Tile, int> job;
        {
          std::lock_guard<std::mutex> lock(jobs_lock);
          if (jobs.empty()) {
            return;
          }
          job = jobs.front();
          jobs.pop_front();
        }
        ScopedFPDFWork work(FPDFWork_Create());
        if (job.second) {
          WorkMeterFromFPDFWork(work.get())
              ->CancelAfterChecksForTesting(job.second);
        }
        std::string hash;
        if (std::get<1>(job.first) != kSide) {
          std::shared_lock<std::shared_mutex> lock(document_lock);
          hash =
              RenderTile(pages[std::get<0>(job.first)], job.first, work.get());
        } else {
          FPDF_PAGE page;
          {
            std::shared_lock<std::shared_mutex> lock(document_lock);
            page = FPDF_LoadPageWithWork(document(), std::get<0>(job.first),
                                         work.get());
            EXPECT_EQ(static_cast<unsigned long>(FPDF_ERR_SUCCESS),
                      FPDF_GetLastError());
            ScopedFPDFWork render(FPDFWork_Create());
            hash = page ? RenderContent(page, render.get()) : std::string();
          }
          std::unique_lock<std::shared_mutex> lock(document_lock);
          FPDF_ClosePage(page);
        }
        std::lock_guard<std::mutex> lock(jobs_lock);
        if (hash.empty()) {
          jobs.push_back({job.first, 0});
        } else {
          hashes[job.first] = hash;
        }
      }
    };
    std::vector<std::thread> threads;
    for (int i = 0; i < kThreads; ++i) {
      threads.emplace_back(run);
    }
    for (std::thread& thread : threads) {
      thread.join();
    }
    for (FPDF_PAGE page : pages) {
      UnloadPage(page);
    }
    CloseDocument();
    return hashes;
  }
};

// A load with a work loads only a page that a walk of the page tree found, and
// stops at a cancel or a limit.
TEST_F(FPDFThreadsEmbedderTest, LoadPageWithWork) {
  ASSERT_TRUE(OpenDocument("rectangles_multi_pages.pdf"));
  ScopedFPDFWork work(FPDFWork_Create());
  EXPECT_FALSE(FPDF_LoadPageWithWork(nullptr, 0, work.get()));
  EXPECT_EQ(static_cast<unsigned long>(FPDF_ERR_SUCCESS), FPDF_GetLastError());

  // The page tree has no walk yet, so the document has found no page.
  EXPECT_FALSE(FPDF_LoadPageWithWork(document(), 1, work.get()));
  EXPECT_EQ(static_cast<unsigned long>(FPDF_ERR_PAGE), FPDF_GetLastError());

  // The walk to page 2 finds pages 0 to 2.
  FPDF_PAGE walked = LoadPage(2);
  ASSERT_TRUE(walked);
  ScopedFPDFPage page(FPDF_LoadPageWithWork(document(), 1, work.get()));
  ASSERT_TRUE(page);
  FPDF_PAGE reference = LoadPage(1);
  ASSERT_TRUE(reference);
  EXPECT_EQ(HashBitmap(RenderPage(reference).get()),
            HashBitmap(RenderPage(page.get()).get()));
  EXPECT_FALSE(FPDF_LoadPageWithWork(document(), 3, work.get()));
  EXPECT_EQ(static_cast<unsigned long>(FPDF_ERR_PAGE), FPDF_GetLastError());

  // A cancel stops the load, and a limit cuts its parse.
  ScopedFPDFWork cancelled(FPDFWork_Create());
  FPDFWork_Cancel(cancelled.get());
  EXPECT_FALSE(FPDF_LoadPageWithWork(document(), 1, cancelled.get()));
  EXPECT_EQ(static_cast<unsigned long>(FPDF_ERR_SUCCESS), FPDF_GetLastError());
  const FPDF_PAGE_WORK_LIMITS objects = {1, 1};
  ASSERT_TRUE(FPDF_SetPageWorkLimits(document(), &objects));
  ScopedFPDFPage part(FPDF_LoadPageWithWork(document(), 1, work.get()));
  EXPECT_TRUE(part);
  EXPECT_EQ(FPDF_PAGE_WORK_OBJECTS, FPDFWork_GetLimitExceeded(work.get()));
  ASSERT_TRUE(FPDF_SetPageWorkLimits(document(), nullptr));

  UnloadPage(reference);
  UnloadPage(walked);
}

// A glyph of a Type 3 font with no /Resources loads with the resources of the
// content that the thread parses, not with those of the content that named the
// font last, which a parse on another thread can change.
TEST_F(FPDFThreadsEmbedderTest, Type3GlyphLoadsWithTheResourcesOfItsContent) {
  ScopedFPDFWork work(FPDFWork_Create());
  // Page 1 shows the glyph with the right half.
  ASSERT_TRUE(OpenDocument("type3_page_resources.pdf"));
  FPDF_PAGE page = LoadPage(1);
  ASSERT_TRUE(page);
  const std::string right = RenderWhole(page, work.get());
  UnloadPage(page);
  CloseDocument();

  // Page 0 names the font, and its form shows the glyph with its own /S.
  ASSERT_TRUE(OpenDocument("type3_page_resources.pdf"));
  page = LoadPage(0);
  ASSERT_TRUE(page);
  EXPECT_EQ(right, RenderWhole(page, work.get()));
  UnloadPage(page);
}

TEST_F(FPDFThreadsEmbedderTest, PrepareAnnots) {
  ASSERT_TRUE(OpenDocument("annotation_markup_multiline_no_ap.pdf"));
  // With no form view, which would generate the appearances.
  FPDF_PAGE page = LoadPageNoEvents(0);
  ASSERT_TRUE(page);
  const int width = static_cast<int>(FPDF_GetPageWidthF(page));
  const int height = static_cast<int>(FPDF_GetPageHeightF(page));
  // Renders with a work, or with FPDF_RenderPageBitmap().
  auto render = [&](int flags, bool with_work) {
    ScopedFPDFBitmap bitmap(FPDFBitmap_Create(width, height, 0));
    FPDFBitmap_FillRect(bitmap.get(), 0, 0, width, height, 0xFFFFFFFF);
    ScopedFPDFWork work(FPDFWork_Create());
    if (with_work) {
      EXPECT_TRUE(FPDF_RenderPageBitmapWithWork(bitmap.get(), page, 0, 0, width,
                                                height, 0, flags, work.get()));
    } else {
      FPDF_RenderPageBitmap(bitmap.get(), page, 0, 0, width, height, 0, flags);
    }
    return HashBitmap(bitmap.get());
  };
  auto has_ap = [&] {
    ScopedFPDFAnnotation annot(FPDFPage_GetAnnot(page, 0));
    return FPDFAnnot_HasKey(annot.get(), "AP");
  };

  // Before the prepare, a render with a work draws no annotation, and
  // generates no appearance.
  const std::string plain = render(0, true);
  EXPECT_EQ(plain, render(FPDF_ANNOT, true));
  EXPECT_FALSE(has_ap());

  EXPECT_FALSE(FPDFPage_PrepareAnnots(nullptr));
  ASSERT_TRUE(FPDFPage_PrepareAnnots(page));
  EXPECT_TRUE(has_ap());
  const std::string annots = render(FPDF_ANNOT, true);
  EXPECT_NE(plain, annots);
  EXPECT_EQ(render(FPDF_ANNOT, false), annots);
  UnloadPageNoEvents(page);
}

// A render with a work draws what FPDF_RenderPageBitmap() draws, reports its
// own limit, and draws nothing with a work that a cancel stopped.
TEST_F(FPDFThreadsEmbedderTest, RenderPageBitmapWithWork) {
  ASSERT_TRUE(OpenDocument("page_work_reuse.pdf"));
  FPDF_PAGE page = LoadPage(0);
  ASSERT_TRUE(page);
  const int width = static_cast<int>(FPDF_GetPageWidthF(page));
  const int height = static_cast<int>(FPDF_GetPageHeightF(page));
  FPDF_BOOL drawn = false;
  auto render = [&](FPDF_WORK work) {
    ScopedFPDFBitmap bitmap(FPDFBitmap_Create(width, height, 0));
    FPDFBitmap_FillRect(bitmap.get(), 0, 0, width, height, 0xFFFFFFFF);
    drawn = FPDF_RenderPageBitmapWithWork(bitmap.get(), page, 0, 0, width,
                                          height, 0, 0, work);
    return HashBitmap(bitmap.get());
  };
  const std::string blank = [&] {
    ScopedFPDFBitmap bitmap(FPDFBitmap_Create(width, height, 0));
    FPDFBitmap_FillRect(bitmap.get(), 0, 0, width, height, 0xFFFFFFFF);
    return HashBitmap(bitmap.get());
  }();
  EXPECT_FALSE(FPDF_RenderPageBitmapWithWork(nullptr, page, 0, 0, width, height,
                                             0, 0, nullptr));

  // A cancel before the render: nothing draws.
  ScopedFPDFWork cancelled(FPDFWork_Create());
  FPDFWork_Cancel(cancelled.get());
  EXPECT_EQ(blank, render(cancelled.get()));
  EXPECT_FALSE(drawn);
  EXPECT_EQ(FPDF_PAGE_WORK_NONE, FPDFWork_GetLimitExceeded(cancelled.get()));

  ScopedFPDFWork work(FPDFWork_Create());
  const std::string whole = render(work.get());
  EXPECT_TRUE(drawn);
  EXPECT_EQ(FPDF_PAGE_WORK_NONE, FPDFWork_GetLimitExceeded(work.get()));
  EXPECT_EQ(HashBitmap(RenderPage(page).get()), whole);

  // Past a limit, the render stops and reports it, and the next render of the
  // work counts from 0.
  const FPDF_PAGE_WORK_LIMITS objects = {1, 2};
  ASSERT_TRUE(FPDF_SetPageWorkLimits(document(), &objects));
  EXPECT_NE(whole, render(work.get()));
  EXPECT_FALSE(drawn);
  EXPECT_EQ(FPDF_PAGE_WORK_OBJECTS, FPDFWork_GetLimitExceeded(work.get()));
  ASSERT_TRUE(FPDF_SetPageWorkLimits(document(), nullptr));
  EXPECT_EQ(whole, render(work.get()));
  EXPECT_TRUE(drawn);
  EXPECT_EQ(FPDF_PAGE_WORK_NONE, FPDFWork_GetLimitExceeded(work.get()));
  UnloadPage(page);
}

TEST_F(FPDFThreadsEmbedderTest, FFLDrawWithWork) {
  ASSERT_TRUE(OpenDocument("text_form_multiple.pdf"));
  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);
  const int width = static_cast<int>(FPDF_GetPageWidthF(page.get()));
  const int height = static_cast<int>(FPDF_GetPageHeightF(page.get()));
  FPDF_BOOL drawn = false;
  // Draws the fields with FPDF_FFLDraw(), or with `work`.
  auto draw = [&](FPDF_WORK work) {
    ScopedFPDFBitmap bitmap(FPDFBitmap_Create(width, height, 0));
    FPDFBitmap_FillRect(bitmap.get(), 0, 0, width, height, 0xFFFFFFFF);
    if (work) {
      drawn = FPDF_FFLDrawWithWork(form_handle(), bitmap.get(), page.get(), 0,
                                   0, width, height, 0, 0, work);
    } else {
      FPDF_FFLDraw(form_handle(), bitmap.get(), page.get(), 0, 0, width, height,
                   0, 0);
    }
    return HashBitmap(bitmap.get());
  };
  const std::string fields = draw(nullptr);
  ScopedFPDFWork work(FPDFWork_Create());
  EXPECT_EQ(fields, draw(work.get()));
  EXPECT_TRUE(drawn);
  EXPECT_FALSE(FPDF_FFLDrawWithWork(form_handle(), nullptr, page.get(), 0, 0,
                                    width, height, 0, 0, work.get()));
}

// The text of a page as if it had no /Rotate is the text after
// FPDFPage_SetRotation() to 0, and the page keeps its /Rotate.
TEST_F(FPDFThreadsEmbedderTest, LoadUnrotatedPage) {
  ASSERT_TRUE(OpenDocument("vertical_text.pdf"));
  ScopedPage page = LoadScopedPage(0);
  ASSERT_TRUE(page);
  ScopedFPDFWork work(FPDFWork_Create());
  EXPECT_FALSE(FPDFText_LoadUnrotatedPage(nullptr, work.get()));
  EXPECT_FALSE(FPDFText_LoadUnrotatedPage(page.get(), nullptr));
  ScopedFPDFWork cancelled(FPDFWork_Create());
  FPDFWork_Cancel(cancelled.get());
  EXPECT_FALSE(FPDFText_LoadUnrotatedPage(page.get(), cancelled.get()));

  auto get_text = [](FPDF_TEXTPAGE text_page) {
    std::vector<unsigned short> buffer(FPDFText_CountChars(text_page) + 1);
    FPDFText_GetText(text_page, 0, buffer.size() - 1, buffer.data());
    return GetPlatformWString(buffer.data());
  };
  FPDFPage_SetRotation(page.get(), 1);
  ScopedFPDFTextPage turned(FPDFText_LoadPage(page.get()));
  ScopedFPDFTextPage unrotated(
      FPDFText_LoadUnrotatedPage(page.get(), work.get()));
  ASSERT_TRUE(unrotated);
  EXPECT_EQ(1, FPDFPage_GetRotation(page.get()));
  FPDFPage_SetRotation(page.get(), 0);
  ScopedFPDFTextPage upright(FPDFText_LoadPage(page.get()));
  EXPECT_EQ(L"Hello World!\r\nHello", get_text(unrotated.get()));
  EXPECT_EQ(get_text(upright.get()), get_text(unrotated.get()));
  EXPECT_NE(get_text(turned.get()), get_text(unrotated.get()));
  ASSERT_EQ(FPDFText_CountChars(upright.get()),
            FPDFText_CountChars(unrotated.get()));
  for (int i = 0; i < FPDFText_CountChars(upright.get()); ++i) {
    FS_RECTF expected;
    FS_RECTF actual;
    ASSERT_TRUE(FPDFText_GetLooseCharBox(upright.get(), i, &expected));
    ASSERT_TRUE(FPDFText_GetLooseCharBox(unrotated.get(), i, &actual));
    EXPECT_EQ(expected.left, actual.left);
    EXPECT_EQ(expected.top, actual.top);
    EXPECT_EQ(expected.right, actual.right);
    EXPECT_EQ(expected.bottom, actual.bottom);
  }
}

// Threads that render the tiles of one page at once draw what one thread
// draws, also when cancels stop some of the renders at any check. Other
// threads load the text of the page at once.
TEST_F(FPDFThreadsEmbedderTest, TilesOfOnePage) {
  // threads.pdf: paths, transparency, shadings, functions, patterns, a Type 3
  // font of image glyphs, images, form fields, annotations with no
  // appearance, text in standard and substitute fonts, and JBIG2 regions.
  // page_work_reuse.pdf: a Type 3 font of path glyphs. bug_631912.pdf: a
  // JBIG2 image with globals. annotation_markup_multiline_no_ap.pdf: markup
  // annotations with no appearance. The other files hold text: form fields,
  // standard Type 1 fonts, an embedded CFF font, embedded TrueType fonts, and
  // a vertical CID font.
  for (const char* file :
       {"threads.pdf", "page_work_reuse.pdf", "bug_631912.pdf",
        "annotation_markup_multiline_no_ap.pdf", "text_form_multiple.pdf",
        "hello_world.pdf", "bigtable_mini.pdf", "shared_font_program.pdf",
        "vertical_text.pdf"}) {
    const std::map<Tile, std::string> alone = RenderAlone(file);
    std::set<std::string> distinct;
    for (const auto& [tile, hash] : alone) {
      distinct.insert(hash);
    }
    EXPECT_GT(distinct.size(), 2u) << file;
    for (uint32_t seed : {1u, 2u, 3u}) {
      const std::map<Tile, std::string> at_once = RenderAtOnce(file, seed);
      ASSERT_EQ(alone.size(), at_once.size()) << file << " " << seed;
      for (const auto& [tile, hash] : alone) {
        EXPECT_EQ(hash, at_once.at(tile))
            << file << " seed " << seed << " page " << std::get<0>(tile)
            << " tile " << std::get<1>(tile) << "," << std::get<2>(tile);
      }
    }
  }
}

// A cancel at any check of a load or a render leaves no part of a result in
// the caches of the document. Each step opens the file again, cancels at a
// check, and renders the page again with a new work, which draws what a
// document that no cancel cut draws. The steps take each of the first 64
// checks, and then more checks at each step.
TEST_F(FPDFThreadsEmbedderTest, CancelAtEachCheck) {
  // threads.pdf has each kind of cache, and a JBIG2 image of the regions
  // that are not text. bug_631912.pdf has a JBIG2 image of a symbol
  // dictionary in its globals and a text region.
  for (const char* file : {"threads.pdf", "bug_631912.pdf"}) {
    Open(file);
    const int pages = FPDF_GetPageCount(document());
    CloseDocument();
    for (int i = 0; i < pages; ++i) {
      Open(file);
      ScopedFPDFWork fresh_work(FPDFWork_Create());
      const std::string fresh = LoadAndRender(i, fresh_work.get());
      CloseDocument();
      ASSERT_FALSE(fresh.empty()) << file << " page " << i;
      for (int checks = 1;; checks += 1 + checks / 64) {
        Open(file);
        ScopedFPDFWork work(FPDFWork_Create());
        WorkMeterFromFPDFWork(work.get())->CancelAfterChecksForTesting(checks);
        const std::string cut = LoadAndRender(i, work.get());
        ScopedFPDFWork again(FPDFWork_Create());
        EXPECT_EQ(fresh, LoadAndRender(i, again.get()))
            << file << " page " << i << " checks " << checks;
        CloseDocument();
        if (!cut.empty()) {
          EXPECT_EQ(fresh, cut);
          break;
        }
      }
    }
  }
}

// Two documents of one file share their font programs and substitute fonts
// in the process. Threads render the pages of both. Meanwhile another thread
// closes each page of the first document and loads it again, which purges
// the fonts that no page uses, and then closes the first document. Each
// render draws what a render of the page alone draws.
TEST_F(FPDFThreadsEmbedderTest, TwoDocuments) {
  for (const char* file : {"threads.pdf", "shared_font_program.pdf"}) {
    std::vector<std::string> alone;
    Open(file);
    for (int i = 0; i < FPDF_GetPageCount(document()); ++i) {
      FPDF_PAGE page = LoadPage(i);
      ScopedFPDFWork work(FPDFWork_Create());
      alone.push_back(RenderWhole(page, work.get()));
      UnloadPage(page);
    }
    CloseDocument();
    const int pages = static_cast<int>(alone.size());

    struct Document {
      FPDF_DOCUMENT document = nullptr;
      std::vector<FPDF_PAGE> pages;
      std::shared_mutex lock;
      // The works of the renders that hold the lock, or wait for it.
      std::mutex works_lock;
      std::set<FPDF_WORK> works;
    };
    Document documents[2];
    const std::string path = PathService::GetTestFilePath(file);
    for (Document& d : documents) {
      d.document = FPDF_LoadDocument(path.c_str(), nullptr);
      ASSERT_TRUE(d.document);
      FPDF_SetPageWorkLimits(d.document, &kWorkLimits);
      for (int i = 0; i < pages; ++i) {
        d.pages.push_back(FPDF_LoadPage(d.document, i));
        ASSERT_TRUE(d.pages.back());
      }
    }

    // A document and a page, three times for each page.
    std::deque<std::pair<int, int>> jobs;
    for (int round = 0; round < 3; ++round) {
      for (int i = 0; i < pages; ++i) {
        jobs.push_back({0, i});
        jobs.push_back({1, i});
      }
    }
    std::mutex jobs_lock;
    std::vector<std::string> wrong;
    auto run = [&] {
      while (true) {
        std::pair<int, int> job;
        {
          std::lock_guard<std::mutex> lock(jobs_lock);
          if (jobs.empty()) {
            return;
          }
          job = jobs.front();
          jobs.pop_front();
        }
        Document& d = documents[job.first];
        ScopedFPDFWork work(FPDFWork_Create());
        {
          std::lock_guard<std::mutex> lock(d.works_lock);
          d.works.insert(work.get());
        }
        std::string hash;
        bool closed;
        {
          std::shared_lock<std::shared_mutex> lock(d.lock);
          closed = !d.document;
          if (!closed) {
            hash = RenderWhole(d.pages[job.second], work.get());
          }
        }
        {
          std::lock_guard<std::mutex> lock(d.works_lock);
          d.works.erase(work.get());
        }
        std::lock_guard<std::mutex> lock(jobs_lock);
        if (!closed && hash.empty()) {
          jobs.push_back(job);
        } else if (!closed && hash != alone[job.second]) {
          wrong.push_back(std::to_string(job.first) + " page " +
                          std::to_string(job.second));
        }
      }
    };
    std::vector<std::thread> threads;
    for (int i = 0; i < kThreads; ++i) {
      threads.emplace_back(run);
    }

    // As fpdf_threads.h asks, a call under the exclusive lock cancels the
    // works under the shared lock first.
    Document& first = documents[0];
    auto exclusive = [&](auto call) {
      {
        std::lock_guard<std::mutex> lock(first.works_lock);
        for (FPDF_WORK work : first.works) {
          FPDFWork_Cancel(work);
        }
      }
      std::unique_lock<std::shared_mutex> lock(first.lock);
      call();
    };
    for (int i = 0; i < pages; ++i) {
      exclusive([&] {
        FPDF_ClosePage(first.pages[i]);
        first.pages[i] = FPDF_LoadPage(first.document, i);
      });
    }
    exclusive([&] {
      for (FPDF_PAGE page : first.pages) {
        FPDF_ClosePage(page);
      }
      FPDF_CloseDocument(first.document);
      first.document = nullptr;
    });
    for (std::thread& thread : threads) {
      thread.join();
    }
    EXPECT_EQ(std::vector<std::string>(), wrong) << file;
    for (FPDF_PAGE page : documents[1].pages) {
      FPDF_ClosePage(page);
    }
    FPDF_CloseDocument(documents[1].document);
  }
}

// With no font info, PDFium draws a font that a file does not embed with its
// multiple master face, which each document shares.
class FPDFThreadsNoFontInfoEmbedderTest : public FPDFThreadsEmbedderTest {
 protected:
  void SetUp() override {
    FPDFThreadsEmbedderTest::SetUp();
    FPDF_SetSystemFontInfo(nullptr);
  }

  void TearDown() override {
    FPDFThreadsEmbedderTest::TearDown();
    // Only a new library takes the font info of the tests again.
    EmbedderTestEnvironment::GetInstance()->TearDown();
    EmbedderTestEnvironment::GetInstance()->SetUp();
  }
};

// Threads open documents of one file, each its own document on its own
// thread, with no lock. The documents share the fonts of the process, such as
// the multiple master face, which a draw sets to the design of each glyph.
// Each thread loads a page, renders it and reads its text, as a thread with
// no other document does.
TEST_F(FPDFThreadsNoFontInfoEmbedderTest, OneDocumentOnEachThread) {
  for (const char* file : {"bug_601362.pdf", "shared_font_program.pdf"}) {
    const std::string path = PathService::GetTestFilePath(file);
    auto render = [&path] {
      ScopedFPDFDocument document(FPDF_LoadDocument(path.c_str(), nullptr));
      if (!document) {
        return std::string();
      }
      FPDF_SetPageWorkLimits(document.get(), &kWorkLimits);
      ScopedFPDFPage page(FPDF_LoadPage(document.get(), 0));
      ScopedFPDFWork work(FPDFWork_Create());
      return RenderWhole(page.get(), work.get()) +
             HashText(page.get(), work.get());
    };
    const std::string alone = render();
    ASSERT_FALSE(alone.empty()) << file;
    constexpr int kRounds = 4;
    std::vector<std::string> hashes(kThreads * kRounds);
    std::vector<std::thread> threads;
    for (int i = 0; i < kThreads; ++i) {
      threads.emplace_back([&, i] {
        for (int round = 0; round < kRounds; ++round) {
          hashes[i * kRounds + round] = render();
        }
      });
    }
    for (std::thread& thread : threads) {
      thread.join();
    }
    EXPECT_EQ(std::vector<std::string>(hashes.size(), alone), hashes) << file;
  }
}

// Threads read the objects, the fonts, the images, the links and the outline
// of one document at once, under the shared lock, and each read gives what the
// reads of one thread give. With no font info, a font that a file does not
// embed reads from the multiple master face. threads_reads.pdf has images of
// the Flate, RunLength, CCITT and ASCII85 filters, links, an outline and a
// substitute font. threads.pdf has DCT and JBIG2 images, and jpx_lzw.pdf a JPX
// image behind an LZW filter.
TEST_F(FPDFThreadsNoFontInfoEmbedderTest, ReadsAtOnce) {
  for (const char* file :
       {"threads_reads.pdf", "threads.pdf", "jpx_lzw.pdf", "bug_601362.pdf"}) {
    std::vector<FPDF_PAGE> pages;
    std::vector<FPDF_DEST> dests;
    // Opens the file. The loads, and the reads of a destination, take the
    // lock exclusive, so they run before the threads start. Thus the link
    // list of each page and the top-level items of the outline are read
    // before the threads, and only the rest starts cold.
    auto open = [&] {
      Open(file);
      for (int i = 0; i < FPDF_GetPageCount(document()); ++i) {
        pages.push_back(LoadPage(i));
        ASSERT_TRUE(pages.back()) << file;
      }
      for (FPDF_PAGE page : pages) {
        int position = 0;
        FPDF_LINK link = nullptr;
        while (FPDFLink_Enumerate(page, &position, &link)) {
          if (FPDF_DEST dest = FPDFLink_GetDest(document(), link)) {
            dests.push_back(dest);
          }
        }
      }
      for (FPDF_BOOKMARK item = FPDFBookmark_GetFirstChild(document(), nullptr);
           item; item = FPDFBookmark_GetNextSibling(document(), item)) {
        if (FPDF_DEST dest = FPDFBookmark_GetDest(document(), item)) {
          dests.push_back(dest);
        }
      }
    };
    auto close = [&] {
      for (FPDF_PAGE page : pages) {
        UnloadPage(page);
      }
      pages.clear();
      dests.clear();
      CloseDocument();
    };
    auto read_all = [&](int first) {
      std::vector<std::string> hashes(pages.size() + 1);
      for (size_t i = 0; i < pages.size(); ++i) {
        const size_t index = (first + i) % pages.size();
        hashes[index] = HashReads(document(), pages[index], dests);
      }
      hashes.back() = HashOutline(document());
      return hashes;
    };

    open();
    const std::vector<std::string> alone = read_all(0);
    close();
    // Each round opens the file again, so that the threads fill the lazy
    // state of the document and of its fonts at once.
    for (int round = 0; round < 4; ++round) {
      open();
      std::vector<std::vector<std::string>> at_once(kThreads);
      std::vector<std::thread> threads;
      for (int i = 0; i < kThreads; ++i) {
        threads.emplace_back([&, i] { at_once[i] = read_all(i + round); });
      }
      for (std::thread& thread : threads) {
        thread.join();
      }
      for (const std::vector<std::string>& hashes : at_once) {
        EXPECT_EQ(alone, hashes) << file << " round " << round;
      }
      close();
    }
  }
}
