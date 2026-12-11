// Copyright 2017 The PDFium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// Original code copyright 2014 Foxit Software Inc. http://www.foxitsoftware.com

#include "core/fxcrt/cfx_timer.h"

#include <map>
#include <mutex>

#include "core/fxcrt/check.h"

namespace {

// The timers of each form of the process. The forms of two documents make
// and destroy timers on their own threads, so the map has a lock.
struct TimerMap {
  std::mutex lock;
  std::map<int32_t, CFX_Timer*> timers;
};
TimerMap* g_pwl_timer_map = nullptr;

}  // namespace

// static
void CFX_Timer::InitializeGlobals() {
  CHECK(!g_pwl_timer_map);
  g_pwl_timer_map = new TimerMap();
}

// static
void CFX_Timer::DestroyGlobals() {
  delete g_pwl_timer_map;
  g_pwl_timer_map = nullptr;
}

CFX_Timer::CFX_Timer(HandlerIface* pHandlerIface,
                     CallbackIface* pCallbackIface,
                     int32_t nInterval)
    : handler_iface_(pHandlerIface), callback_iface_(pCallbackIface) {
  DCHECK(callback_iface_);
  if (handler_iface_) {
    timer_id_ = handler_iface_->SetTimer(nInterval, TimerProc);
    if (HasValidID()) {
      std::lock_guard<std::mutex> lock(g_pwl_timer_map->lock);
      // Each live timer of the process has its own ID (fpdf_threads.h).
      DCHECK(!g_pwl_timer_map->timers.contains(timer_id_));
      g_pwl_timer_map->timers[timer_id_] = this;
    }
  }
}

CFX_Timer::~CFX_Timer() {
  if (HasValidID()) {
    {
      std::lock_guard<std::mutex> lock(g_pwl_timer_map->lock);
      g_pwl_timer_map->timers.erase(timer_id_);
    }
    if (handler_iface_) {
      handler_iface_->KillTimer(timer_id_);
    }
  }
}

// static
void CFX_Timer::TimerProc(int32_t idEvent) {
  // The callback runs with no lock of the map, because it can make or destroy
  // timers. The lock of the document of the timer keeps the timer alive.
  CFX_Timer* timer = nullptr;
  {
    std::lock_guard<std::mutex> lock(g_pwl_timer_map->lock);
    auto it = g_pwl_timer_map->timers.find(idEvent);
    if (it != g_pwl_timer_map->timers.end()) {
      timer = it->second;
    }
  }
  if (timer) {
    timer->callback_iface_->OnTimerFired();
  }
}
