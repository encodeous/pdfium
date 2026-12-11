// Copyright 2026 The PDFium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "core/fxcrt/work_meter.h"

#include <algorithm>

namespace fxcrt {

WorkMeter WorkMeter::default_(WorkMeter::Mode::kEach);

WorkMeter::Scope::Scope(WorkMeter* meter)
    : previous_(scope_),
      meter_(meter && meter->limited_ ? meter : &default_),
      call_(meter && meter->mode_ == Mode::kTotal ? meter
            : previous_                           ? previous_->call_
                                                  : nullptr) {
  scope_ = this;
}

WorkMeter::Scope::~Scope() {
  scope_ = previous_;
  WorkMeter* outer = Current();
  if (meter_->mode_ != Mode::kEach || !outer->limited_) {
    return;
  }
  if (meter_ == outer) {
    // The scope around, if any, adds it up when it ends.
    for (int kind = 0; previous_ && kind < kKinds; ++kind) {
      previous_->tally_[kind] += tally_[kind];
    }
    return;
  }
  for (int kind = 0; kind < kKinds; ++kind) {
    outer->Add(static_cast<Kind>(kind), tally_[kind]);
  }
}

// static
void WorkMeter::SetDefaultLimits(const Limits& limits) {
  default_.Reset(limits);
}

void WorkMeter::Reset(const Limits& limits) {
  limits_ = limits;
  for (auto& count : counts_) {
    count.store(0, std::memory_order_relaxed);
  }
  own_ = {};
  limited_ = std::any_of(limits.begin(), limits.end(),
                         [](uint64_t limit) { return limit != 0; });
  stopped_by_ = 0;
}

WorkMeter::Shared::Shared(WorkMeter* meter, const Limits& limits, Tally* tally)
    : meter_(meter) {
  meter_->Reset(limits);
  meter_->shared_ = tally;
}

WorkMeter::Shared::~Shared() {
  for (int kind = 0; kind < kKinds; ++kind) {
    (*meter_->shared_)[kind].fetch_sub(
        meter_->counts_[kind].load(std::memory_order_relaxed),
        std::memory_order_relaxed);
  }
  meter_->shared_ = nullptr;
}

// static
uint64_t WorkMeter::Keep(Tally* tally, Kind kind, uint64_t count) {
  WorkMeter* call = scope_ ? scope_->call_ : nullptr;
  if (!call || call->shared_ != tally) {
    return 0;
  }
  const uint64_t counted = call->counts_[kind].load(std::memory_order_relaxed);
  const uint64_t kept = std::min(count, counted);
  call->counts_[kind].store(counted - kept, std::memory_order_relaxed);
  return kept;
}

// static
bool WorkMeter::CountOwn(Kind kind, uint64_t count) {
  if (Cancelled()) {
    return false;
  }
  WorkMeter* meter = Current();
  if (meter->mode_ == Mode::kEach) {
    return true;
  }
  if (meter->stopped_by_) {
    return false;
  }
  const uint64_t limit = meter->limits_[kind];
  const uint64_t counted =
      meter->counts_[kind].load(std::memory_order_relaxed) + meter->own_[kind];
  if (limit && (count > limit || counted > limit - count)) {
    meter->stopped_by_ = kind + 1;
    return false;
  }
  meter->own_[kind] += count;
  return true;
}

WorkMeter::Limits WorkMeter::counts() const {
  Limits counts;
  for (int kind = 0; kind < kKinds; ++kind) {
    counts[kind] = counts_[kind].load(std::memory_order_relaxed) + own_[kind];
  }
  return counts;
}

bool WorkMeter::Add(Kind kind, uint64_t count) {
  if (!Within(kind, count)) {
    return false;
  }
  if (mode_ == Mode::kTotal) {
    // The add and the check are one step, so that calls at once cannot pass
    // the limit together.
    if (shared_) {
      const uint64_t limit = limits_[kind];
      const uint64_t before =
          (*shared_)[kind].fetch_add(count, std::memory_order_relaxed);
      if (limit && before > limit - count) {
        (*shared_)[kind].fetch_sub(count, std::memory_order_relaxed);
        stopped_by_ = kind + 1;
        return false;
      }
    }
    // One thread at a time counts on it, so no read-modify-write is needed.
    counts_[kind].store(counts_[kind].load(std::memory_order_relaxed) + count,
                        std::memory_order_relaxed);
    return true;
  }
  // Nothing reads the counts of the default.
  if (this != &default_) {
    counts_[kind].fetch_add(count, std::memory_order_relaxed);
  }
  if (scope_ && scope_->meter_ == this) {
    scope_->tally_[kind] += count;
  }
  return true;
}

bool WorkMeter::Within(Kind kind, uint64_t count) {
  if (stopped_by_) {
    return false;
  }
  const uint64_t limit = limits_[kind];
  if (!limit) {
    return true;
  }
  if (mode_ == Mode::kEach) {
    return count <= limit;
  }
  const Tally& counts = shared_ ? *shared_ : counts_;
  if (count > limit ||
      counts[kind].load(std::memory_order_relaxed) > limit - count) {
    stopped_by_ = kind + 1;
    return false;
  }
  return true;
}

}  // namespace fxcrt
