// Copyright 2026 The PDFium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <stdint.h>

#include <vector>

#include "core/fxcrt/work_meter.h"
#include "testing/gtest/include/gtest/gtest.h"
#include "third_party/agg23/agg_vcgen_dash.h"

namespace {

using fxcrt::WorkMeter;

// Dashes the segment from 0 to `length` on the x axis under `meter`, and
// returns the vertices of the dashes.
uint64_t Dash(const std::vector<float>& dashes,
              float length,
              WorkMeter* meter) {
  pdfium::agg::vcgen_dash dash;
  for (float dash_len : dashes) {
    dash.add_dash(dash_len);
  }
  dash.dash_start(0);
  dash.add_vertex(0, 0, pdfium::agg::path_cmd_move_to);
  dash.add_vertex(length, 0, pdfium::agg::path_cmd_line_to);
  dash.rewind(0);
  WorkMeter::Scope scope(meter);
  uint64_t vertices = 0;
  float x;
  float y;
  while (!pdfium::agg::is_stop(dash.vertex(&x, &y))) {
    ++vertices;
  }
  return vertices;
}

}  // namespace

// Near a length of 131,000, the spacing of floats is 2^-7. A dash of at most
// half of it moves nothing, and the stroke ends. A longer dash moves the rest
// of the segment, so the dashes run until the limit of points stops them.
TEST(AggDash, OnlyADashThatMovesTheRestRuns) {
  WorkMeter meter;
  meter.Reset({0, 1000, 0, 0, 0, 0});
  EXPECT_EQ(0u, Dash({0.0039f, 0.0039f}, 131000, &meter));
  EXPECT_EQ(0, meter.stopped_by());
  EXPECT_EQ(0u, Dash({0.005f, 0.005f}, 131000, &meter));
  EXPECT_EQ(WorkMeter::kPoints + 1, meter.stopped_by());
}

// The dash of 0.0039 moves nothing until the rest falls below 65,536. The
// count of the points still covers each vertex of the dashes.
TEST(AggDash, ThePointsCoverEachVertex) {
  WorkMeter meter;
  meter.Reset({0, uint64_t{1} << 40, 0, 0, 0, 0});
  const uint64_t vertices = Dash({0.0078125f, 0.0039f}, 131000, &meter);
  EXPECT_EQ(0, meter.stopped_by());
  EXPECT_GT(vertices, 20000000u);
  EXPECT_GE(meter.counts()[WorkMeter::kPoints], vertices);
}
