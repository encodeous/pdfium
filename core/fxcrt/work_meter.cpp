// Copyright 2026 The PDFium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "core/fxcrt/work_meter.h"

#include <algorithm>

namespace fxcrt {

// PDFium is not safe on two threads, so one current meter serves the process.
WorkMeter WorkMeter::default_(WorkMeter::Mode::kEach);
WorkMeter* WorkMeter::current_ = &WorkMeter::default_;

WorkMeter::Scope::Scope(WorkMeter* meter)
    : previous_(current_),
      meter_(meter && meter->limited_ ? meter : &default_),
      start_(meter_->counts_) {
  current_ = meter_;
}

WorkMeter::Scope::~Scope() {
  current_ = previous_;
  if (meter_->mode_ != Mode::kEach || meter_ == previous_ ||
      !previous_->limited_) {
    return;
  }
  for (int kind = 0; kind < kKinds; ++kind) {
    previous_->Add(static_cast<Kind>(kind),
                   meter_->counts_[kind] - start_[kind]);
  }
}

// static
void WorkMeter::SetDefaultLimits(const Limits& limits) {
  default_.Reset(limits);
}

// static
bool WorkMeter::Stop(Kind kind) {
  if (!current_->limited_) {
    return false;
  }
  if (current_->mode_ == Mode::kTotal && !current_->stopped_by_) {
    current_->stopped_by_ = kind + 1;
  }
  return true;
}

void WorkMeter::Reset(const Limits& limits) {
  limits_ = limits;
  counts_ = {};
  limited_ = std::any_of(limits.begin(), limits.end(),
                         [](uint64_t limit) { return limit != 0; });
  stopped_by_ = 0;
}

bool WorkMeter::Add(Kind kind, uint64_t count) {
  if (!Within(kind, count)) {
    return false;
  }
  counts_[kind] += count;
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
  if (count > limit || counts_[kind] > limit - count) {
    stopped_by_ = kind + 1;
    return false;
  }
  return true;
}

}  // namespace fxcrt
