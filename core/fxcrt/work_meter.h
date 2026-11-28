// Copyright 2026 The PDFium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CORE_FXCRT_WORK_METER_H_
#define CORE_FXCRT_WORK_METER_H_

#include <stdint.h>

#include <array>

namespace fxcrt {

// Counts the work that PDFium does against the limits that the embedder set
// (FPDF_SetDefaultWorkLimits(), FPDF_SetPageWorkLimits()). The code that makes
// a thing counts it on the current meter. A meter is always current:
//
// - the process default, for work outside a page, such as the open of a file;
// - the meter of a document, for what the document keeps, such as its parsed
//   objects, object streams, font programs and colour profiles;
// - the meter of the load of a page, of a render, or of an API call that
//   parses or draws on its own.
//
// The default and a document check each count alone against its limit. The
// others add their counts up, and past a limit they stop: each later count
// fails, and the parse or the render that asks Stopped() ends early. A stop
// never leaves a part of a result in a cache that outlives its scope. With no
// limit, nothing fails and nothing stops, so PDFium works as upstream.
class WorkMeter {
 public:
  // The kinds of work, in the order of FPDF_PAGE_WORK_OBJECTS and the others,
  // less 1.
  enum Kind : uint8_t {
    kObjects,
    kPoints,
    kStreamBytes,
    kImageBytes,
    kPatternPixels,
    kClipPaths,
    // A dash pattern that cannot start at its phase. It has no limit.
    kDashes,
    kKinds,
  };
  // The most of each kind; 0 is no limit.
  using Limits = std::array<uint64_t, kKinds>;

  enum class Mode {
    // The counts add up, and the meter stops past a limit.
    kTotal,
    // Each count is checked alone, and the meter never stops. The counts
    // still add up, as a tally.
    kEach,
  };

  // Makes `meter` the current meter while the scope lives. A null meter, or
  // one with no limit, makes the process default current. When the scope
  // ends, what a meter that checks each count alone counted in it adds up on
  // the meter around it: each item stays whole, and a page of many items
  // still stops.
  class Scope {
   public:
    explicit Scope(WorkMeter* meter);
    ~Scope();

   private:
    WorkMeter* const previous_;
    WorkMeter* const meter_;
    const Limits start_;
  };

  explicit WorkMeter(Mode mode = Mode::kTotal) : mode_(mode) {}

  // Sets the limits of the process default.
  static void SetDefaultLimits(const Limits& limits);

  // Counts `count` of `kind` on the current meter. Returns false when the
  // count does not fit, or when the meter stopped before.
  static bool Count(Kind kind, uint64_t count) {
    return !current_->limited_ || current_->Add(kind, count);
  }

  // Returns whether `count` more of `kind` fit, and counts nothing. A meter
  // that adds up stops when they do not fit.
  static bool Fits(Kind kind, uint64_t count) {
    return !current_->limited_ || current_->Within(kind, count);
  }

  // Stops the current meter for work of `kind` that cannot end. Returns false
  // when no limit is set, and PDFium then works as upstream.
  static bool Stop(Kind kind);

  // Whether the current meter is stopped.
  static bool Stopped() { return current_->stopped_by_ != 0; }

  // Starts a count from 0 under `limits`.
  void Reset(const Limits& limits);

  // 0, or the kind that stopped the meter plus 1: an FPDF_PAGE_WORK_* value.
  int stopped_by() const { return stopped_by_; }

  // What the meter counted.
  const Limits& counts() const { return counts_; }

 private:
  bool Add(Kind kind, uint64_t count);
  bool Within(Kind kind, uint64_t count);

  static WorkMeter default_;
  static WorkMeter* current_;

  Mode mode_;
  Limits limits_ = {};
  Limits counts_ = {};
  bool limited_ = false;
  int stopped_by_ = 0;
};

}  // namespace fxcrt

#endif  // CORE_FXCRT_WORK_METER_H_
