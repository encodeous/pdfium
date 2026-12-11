// Copyright 2026 The PDFium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CORE_FXCRT_WORK_METER_H_
#define CORE_FXCRT_WORK_METER_H_

#include <stdint.h>

#include <array>
#include <atomic>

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
// never leaves a part of a result in a cache that outlives its scope. A cache
// that fills under the meter of a document asks Cancelled(), because that
// meter never stops. A cache that fills under the meter of a call asks
// Stopped(). With no limit, nothing fails and nothing stops, so PDFium works
// as upstream.
//
// Each thread has its own current meter. The default and a document can be
// current on several threads at once: their counts are atomic, and their
// limits do not change while PDFium works. A meter that adds up serves one
// call, and only one thread at a time uses it. Any thread can cancel it.
// Then each count of that call fails, also under the meter of a document,
// and Stopped() returns true. A cancel is never a limit: stopped_by() does
// not report it.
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
    kKinds,
  };
  // The most of each kind; 0 is no limit.
  using Limits = std::array<uint64_t, kKinds>;
  // What the calls in flight on one page counted together.
  using Tally = std::array<std::atomic<uint64_t>, kKinds>;

  enum class Mode {
    // The counts add up, and the meter stops past a limit.
    kTotal,
    // Each count is checked alone, and the meter never stops. The counts
    // still add up, as a tally.
    kEach,
  };

  // Makes `meter` the current meter of this thread while the scope lives. A
  // null meter, or one with no limit, makes the process default current. A
  // meter that adds up is the call of the scope, and a cancel of it stops each
  // scope inside. When the scope ends, what a meter that checks each count
  // alone counted in it adds up on the meter around it: each item stays whole,
  // and a page of many items still stops.
  class Scope {
   public:
    explicit Scope(WorkMeter* meter);
    ~Scope();

   private:
    friend class WorkMeter;

    Scope* const previous_;
    WorkMeter* const meter_;
    WorkMeter* const call_;
    // What `meter_` counted in this scope, on this thread.
    Limits tally_ = {};
  };

  explicit WorkMeter(Mode mode = Mode::kTotal) : mode_(mode) {}

  // Sets the limits of the process default.
  static void SetDefaultLimits(const Limits& limits);

  // Counts `count` of `kind` on the current meter. Returns false when the
  // count does not fit, or when the meter stopped before.
  static bool Count(Kind kind, uint64_t count) {
    WorkMeter* meter = Current();
    return !Cancelled() && (!meter->limited_ || meter->Add(kind, count));
  }

  // Counts `count` of `kind` on the call of this thread alone. It is for work
  // that keeps nothing and that each call does again, such as the dashes that
  // AGG draws. A tally would add up the same work of each call in flight. The
  // count checks against the limits of the call, with what the call counted.
  // A meter that checks each count alone, as on a page with no limits, takes
  // any count. Returns false when the count does not fit, or when the call
  // stopped before.
  static bool CountOwn(Kind kind, uint64_t count);

  // Returns whether `count` more of `kind` fit, and counts nothing. A meter
  // that adds up stops when they do not fit.
  static bool Fits(Kind kind, uint64_t count) {
    WorkMeter* meter = Current();
    return !Cancelled() && (!meter->limited_ || meter->Within(kind, count));
  }

  // Whether the current meter is stopped, or the call is cancelled.
  static bool Stopped() { return Cancelled() || Current()->stopped_by_ != 0; }

  // Whether the call of this thread is cancelled.
  static bool Cancelled() {
    const Scope* scope = scope_;
    return scope && scope->call_ && scope->call_->IsCancelled();
  }

  // Whether the call of this thread counts on a tally, as a draw with a work
  // does.
  static bool Sharing() {
    const Scope* scope = scope_;
    return scope && scope->call_ && scope->call_->shared_;
  }

  // Cancels the call of this meter, from any thread. A Reset() keeps it.
  void Cancel() { cancelled_.store(true, std::memory_order_relaxed); }
  bool cancelled() const { return cancelled_.load(std::memory_order_relaxed); }

  // Cancels the call after `checks` more checks of Count(), Fits() or
  // Stopped() on it, so that a test can cancel at each kind of check.
  void CancelAfterChecksForTesting(int checks) { checks_left_ = checks; }

  // Starts a count from 0 under `limits`.
  void Reset(const Limits& limits);

  // Starts a count from 0 under `limits` while it lives, also on `tally`,
  // where the other calls in flight count. A count that takes the tally past
  // a limit fails, so the calls together stay within the limits. At the end,
  // what the meter counted goes off the tally.
  class Shared {
   public:
    Shared(WorkMeter* meter, const Limits& limits, Tally* tally);
    ~Shared();

   private:
    WorkMeter* const meter_;
  };

  // Takes up to `count` of `kind` off the call of this thread, when the call
  // counts on `tally`, and returns what it took. The work then stays on
  // `tally` after the call, until the caller takes it off.
  static uint64_t Keep(Tally* tally, Kind kind, uint64_t count);

  // 0, or the kind that stopped the meter plus 1: an FPDF_PAGE_WORK_* value.
  int stopped_by() const { return stopped_by_; }

  // What the meter counted.
  Limits counts() const;

 private:
  static WorkMeter* Current() { return scope_ ? scope_->meter_ : &default_; }

  bool IsCancelled() {
    if (checks_left_ && --checks_left_ == 0) {
      Cancel();
    }
    return cancelled_.load(std::memory_order_relaxed);
  }
  bool Add(Kind kind, uint64_t count);
  bool Within(Kind kind, uint64_t count);

  static WorkMeter default_;
  static inline constinit thread_local Scope* scope_ = nullptr;

  Mode mode_;
  Limits limits_ = {};
  std::array<std::atomic<uint64_t>, kKinds> counts_ = {};
  // What CountOwn() counted.
  Limits own_ = {};
  bool limited_ = false;
  int stopped_by_ = 0;
  // The tally that a meter that adds up shares with other calls, if any.
  Tally* shared_ = nullptr;
  std::atomic<bool> cancelled_ = false;
  int checks_left_ = 0;
};

}  // namespace fxcrt

#endif  // CORE_FXCRT_WORK_METER_H_
