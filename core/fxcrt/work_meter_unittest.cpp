// Copyright 2026 The PDFium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "core/fxcrt/work_meter.h"

#include "testing/gtest/include/gtest/gtest.h"

namespace fxcrt {

TEST(WorkMeter, TotalStopsPastALimit) {
  WorkMeter meter;
  meter.Reset({10, 0, 0, 0, 0, 0, 0});
  WorkMeter::Scope scope(&meter);
  EXPECT_TRUE(WorkMeter::Count(WorkMeter::kObjects, 6));
  EXPECT_TRUE(WorkMeter::Fits(WorkMeter::kObjects, 4));
  EXPECT_TRUE(WorkMeter::Count(WorkMeter::kPoints, 1000));
  EXPECT_FALSE(WorkMeter::Count(WorkMeter::kObjects, 5));
  EXPECT_TRUE(WorkMeter::Stopped());
  EXPECT_EQ(WorkMeter::kObjects + 1, meter.stopped_by());
  // Each later count fails, of any kind.
  EXPECT_FALSE(WorkMeter::Count(WorkMeter::kPoints, 1));
  EXPECT_EQ(6u, meter.counts()[WorkMeter::kObjects]);
}

TEST(WorkMeter, EachChecksACountAloneAndNeverStops) {
  WorkMeter meter(WorkMeter::Mode::kEach);
  meter.Reset({10, 0, 0, 0, 0, 0, 0});
  WorkMeter::Scope scope(&meter);
  EXPECT_TRUE(WorkMeter::Count(WorkMeter::kObjects, 10));
  EXPECT_TRUE(WorkMeter::Count(WorkMeter::kObjects, 10));
  EXPECT_FALSE(WorkMeter::Count(WorkMeter::kObjects, 11));
  EXPECT_TRUE(WorkMeter::Stop(WorkMeter::kDashes));
  EXPECT_FALSE(WorkMeter::Stopped());
  EXPECT_EQ(20u, meter.counts()[WorkMeter::kObjects]);
}

TEST(WorkMeter, WhatAMeterOfEachCountsAddsUpOnTheMeterAround) {
  WorkMeter page;
  page.Reset({0, 0, 10, 0, 0, 0, 0});
  WorkMeter document(WorkMeter::Mode::kEach);
  document.Reset({0, 0, 10, 0, 0, 0, 0});
  WorkMeter::Scope outer(&page);
  for (int item = 0; item < 2; ++item) {
    WorkMeter::Scope inner(&document);
    // Each item fits alone.
    EXPECT_TRUE(WorkMeter::Count(WorkMeter::kStreamBytes, 6));
  }
  EXPECT_TRUE(WorkMeter::Stopped());
  EXPECT_EQ(WorkMeter::kStreamBytes + 1, page.stopped_by());
  EXPECT_EQ(12u, document.counts()[WorkMeter::kStreamBytes]);
}

TEST(WorkMeter, ScopesNestAndAMeterWithNoLimitIsTheDefault) {
  WorkMeter outer;
  outer.Reset({1, 0, 0, 0, 0, 0, 0});
  WorkMeter unlimited;
  {
    WorkMeter::Scope a(&outer);
    {
      // The default has no limit here, so nothing counts.
      WorkMeter::Scope b(&unlimited);
      EXPECT_TRUE(WorkMeter::Count(WorkMeter::kObjects, 5));
      EXPECT_FALSE(WorkMeter::Stop(WorkMeter::kDashes));
    }
    EXPECT_FALSE(WorkMeter::Count(WorkMeter::kObjects, 5));
  }
  EXPECT_TRUE(WorkMeter::Count(WorkMeter::kObjects, 5));
  EXPECT_FALSE(WorkMeter::Stopped());

  WorkMeter::SetDefaultLimits({1, 0, 0, 0, 0, 0, 0});
  EXPECT_FALSE(WorkMeter::Count(WorkMeter::kObjects, 2));
  EXPECT_TRUE(WorkMeter::Count(WorkMeter::kObjects, 1));
  WorkMeter::SetDefaultLimits({});
  EXPECT_TRUE(WorkMeter::Count(WorkMeter::kObjects, 2));
}

}  // namespace fxcrt
