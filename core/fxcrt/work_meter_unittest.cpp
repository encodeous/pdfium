// Copyright 2026 The PDFium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "core/fxcrt/work_meter.h"

#include <thread>

#include "testing/gtest/include/gtest/gtest.h"

namespace fxcrt {

TEST(WorkMeter, TotalStopsPastALimit) {
  WorkMeter meter;
  meter.Reset({10, 0, 0, 0, 0, 0});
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
  meter.Reset({10, 0, 0, 0, 0, 0});
  WorkMeter::Scope scope(&meter);
  EXPECT_TRUE(WorkMeter::Count(WorkMeter::kObjects, 10));
  EXPECT_TRUE(WorkMeter::Count(WorkMeter::kObjects, 10));
  EXPECT_FALSE(WorkMeter::Count(WorkMeter::kObjects, 11));
  EXPECT_TRUE(WorkMeter::CountOwn(WorkMeter::kObjects, 11));
  EXPECT_FALSE(WorkMeter::Stopped());
  EXPECT_EQ(20u, meter.counts()[WorkMeter::kObjects]);
}

TEST(WorkMeter, WhatAMeterOfEachCountsAddsUpOnTheMeterAround) {
  WorkMeter page;
  page.Reset({0, 0, 10, 0, 0, 0});
  WorkMeter document(WorkMeter::Mode::kEach);
  document.Reset({0, 0, 10, 0, 0, 0});
  WorkMeter::Scope outer(&page);
  for (int item = 0; item < 2; ++item) {
    WorkMeter::Scope inner(&document);
    // Each item fits alone.
    EXPECT_TRUE(WorkMeter::Count(WorkMeter::kStreamBytes, 6));
  }
  EXPECT_TRUE(WorkMeter::Stopped());
  EXPECT_EQ(WorkMeter::kStreamBytes + 1, page.stopped_by());
  EXPECT_EQ(12u, document.counts()[WorkMeter::kStreamBytes]);

  // What a nested scope of the same meter counts adds up too, as the parse of
  // an indirect /Length inside the parse of a stream.
  WorkMeter call;
  call.Reset({0, 0, 10, 0, 0, 0});
  {
    WorkMeter::Scope call_scope(&call);
    WorkMeter::Scope item(&document);
    {
      WorkMeter::Scope nested(&document);
      EXPECT_TRUE(WorkMeter::Count(WorkMeter::kStreamBytes, 6));
    }
    EXPECT_TRUE(WorkMeter::Count(WorkMeter::kStreamBytes, 6));
  }
  EXPECT_EQ(WorkMeter::kStreamBytes + 1, call.stopped_by());
}

TEST(WorkMeter, ScopesNestAndAMeterWithNoLimitIsTheDefault) {
  WorkMeter outer;
  outer.Reset({1, 0, 0, 0, 0, 0});
  WorkMeter unlimited;
  {
    WorkMeter::Scope a(&outer);
    {
      // The default has no limit here, so nothing counts.
      WorkMeter::Scope b(&unlimited);
      EXPECT_TRUE(WorkMeter::Count(WorkMeter::kObjects, 5));
    }
    EXPECT_FALSE(WorkMeter::Count(WorkMeter::kObjects, 5));
  }
  EXPECT_TRUE(WorkMeter::Count(WorkMeter::kObjects, 5));
  EXPECT_FALSE(WorkMeter::Stopped());

  WorkMeter::SetDefaultLimits({1, 0, 0, 0, 0, 0});
  EXPECT_FALSE(WorkMeter::Count(WorkMeter::kObjects, 2));
  EXPECT_TRUE(WorkMeter::Count(WorkMeter::kObjects, 1));
  {
    // A scope with no scope around it ends on the default, which has limits.
    WorkMeter::Scope top(nullptr);
    EXPECT_TRUE(WorkMeter::Count(WorkMeter::kObjects, 1));
  }
  WorkMeter::SetDefaultLimits({});
  EXPECT_TRUE(WorkMeter::Count(WorkMeter::kObjects, 2));
}

TEST(WorkMeter, ACancelStopsEachScopeOfItsCallAndIsNoLimit) {
  // A call with no limit still sees its cancel, also under a document.
  WorkMeter call;
  WorkMeter document(WorkMeter::Mode::kEach);
  document.Reset({0, 0, 10, 0, 0, 0});
  WorkMeter::Scope outer(&call);
  WorkMeter::Scope inner(&document);
  EXPECT_TRUE(WorkMeter::Count(WorkMeter::kStreamBytes, 1));
  EXPECT_FALSE(WorkMeter::Cancelled());
  call.Cancel();
  EXPECT_TRUE(WorkMeter::Cancelled());
  EXPECT_TRUE(WorkMeter::Stopped());
  EXPECT_FALSE(WorkMeter::Count(WorkMeter::kStreamBytes, 1));
  EXPECT_FALSE(WorkMeter::Fits(WorkMeter::kObjects, 1));
  EXPECT_EQ(0, call.stopped_by());

  WorkMeter later;
  later.CancelAfterChecksForTesting(3);
  WorkMeter::Scope scope(&later);
  EXPECT_TRUE(WorkMeter::Count(WorkMeter::kObjects, 1));
  EXPECT_TRUE(WorkMeter::Fits(WorkMeter::kObjects, 1));
  EXPECT_TRUE(WorkMeter::Stopped());
}

TEST(WorkMeter, EachThreadAddsUpOnlyWhatItCounted) {
  WorkMeter document(WorkMeter::Mode::kEach);
  document.Reset({0, 0, 10, 0, 0, 0});
  WorkMeter pages[2];
  auto load = [&document](WorkMeter* page) {
    page->Reset({0, 0, 1000, 0, 0, 0});
    WorkMeter::Scope outer(page);
    for (int item = 0; item < 200; ++item) {
      WorkMeter::Scope inner(&document);
      WorkMeter::Count(WorkMeter::kStreamBytes, 6);
    }
  };
  std::thread other(load, &pages[1]);
  load(&pages[0]);
  other.join();
  EXPECT_EQ(2400u, document.counts()[WorkMeter::kStreamBytes]);
  for (const WorkMeter& page : pages) {
    // Each page stops at its own count, past 166 items of 6 bytes.
    EXPECT_EQ(WorkMeter::kStreamBytes + 1, page.stopped_by());
    EXPECT_EQ(996u, page.counts()[WorkMeter::kStreamBytes]);
  }
}

TEST(WorkMeter, CallsThatShareATallyStayWithinOneLimit) {
  WorkMeter::Tally tally = {};
  const WorkMeter::Limits limits = {0, 0, 0, 100, 0, 0};
  WorkMeter first;
  WorkMeter second;
  {
    WorkMeter::Shared shared(&first, limits, &tally);
    WorkMeter::Scope scope(&first);
    EXPECT_TRUE(WorkMeter::Count(WorkMeter::kImageBytes, 60));
    {
      // Each count of 60 fits alone, but not with the first call in flight.
      WorkMeter::Shared other(&second, limits, &tally);
      WorkMeter::Scope inner(&second);
      EXPECT_TRUE(WorkMeter::Count(WorkMeter::kImageBytes, 30));
      EXPECT_FALSE(WorkMeter::Count(WorkMeter::kImageBytes, 60));
      EXPECT_EQ(WorkMeter::kImageBytes + 1, second.stopped_by());
      EXPECT_EQ(0, first.stopped_by());
      EXPECT_EQ(90u, tally[WorkMeter::kImageBytes].load());
    }
    // A count of the call alone stays off the tally, with what the call
    // counted on it.
    EXPECT_TRUE(WorkMeter::CountOwn(WorkMeter::kImageBytes, 40));
    EXPECT_EQ(60u, tally[WorkMeter::kImageBytes].load());
    EXPECT_FALSE(WorkMeter::CountOwn(WorkMeter::kImageBytes, 1));
    EXPECT_EQ(WorkMeter::kImageBytes + 1, first.stopped_by());
    EXPECT_EQ(60u, tally[WorkMeter::kImageBytes].load());
  }
  EXPECT_EQ(0u, tally[WorkMeter::kImageBytes].load());
  // A call that starts when no other is in flight has all the limit.
  WorkMeter::Shared shared(&second, limits, &tally);
  WorkMeter::Scope scope(&second);
  EXPECT_TRUE(WorkMeter::Count(WorkMeter::kImageBytes, 100));
}

}  // namespace fxcrt
