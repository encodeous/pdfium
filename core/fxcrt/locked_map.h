// Copyright 2026 The PDFium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CORE_FXCRT_LOCKED_MAP_H_
#define CORE_FXCRT_LOCKED_MAP_H_

#include <memory>
#include <mutex>
#include <optional>
#include <type_traits>
#include <utility>

#include "core/fxcrt/retain_ptr.h"

namespace fxcrt {

// A cache that threads fill at once is a map and a mutex. A find and a keep
// each hold the mutex. A thread that misses builds the value with the mutex
// free, because a build can come back to the cache for another key. Threads
// that miss one key each build it, and the first value kept wins. The loser
// dies after the unlock, because its destructor can come back too.
//
// A map of RetainPtr values gives a RetainPtr, which a caller holds after the
// unlock. A map of unique_ptr values gives a pointer, which lives while the map
// keeps it. Another map gives a copy of the value.

template <typename T>
inline constexpr bool kIsUniquePtr = false;
template <typename T>
inline constexpr bool kIsUniquePtr<std::unique_ptr<T>> = true;
template <typename T>
inline constexpr bool kIsRetainPtr = false;
template <typename T>
inline constexpr bool kIsRetainPtr<RetainPtr<T>> = true;

// The value of `key` in `map`, or null when the map has no value for it.
template <typename Map, typename Key>
auto FindLocked(std::mutex& lock, Map& map, const Key& key) {
  using Value = typename Map::mapped_type;
  std::lock_guard<std::mutex> guard(lock);
  auto it = map.find(key);
  if constexpr (kIsUniquePtr<Value>) {
    return it != map.end() ? it->second.get() : nullptr;
  } else if constexpr (kIsRetainPtr<Value>) {
    return it != map.end() ? it->second : Value();
  } else {
    return it != map.end() ? std::optional<Value>(it->second) : std::nullopt;
  }
}

// Keeps `value` for `key` unless the map has a value for it, and returns the
// value that the map keeps.
template <typename Map, typename Key, typename Value>
auto KeepFirst(std::mutex& lock, Map& map, Key&& key, Value value) {
  std::lock_guard<std::mutex> guard(lock);
  if constexpr (kIsUniquePtr<Value> || kIsRetainPtr<Value>) {
    auto& kept = map[std::forward<Key>(key)];
    if (!kept) {
      kept = std::move(value);
    }
    if constexpr (kIsUniquePtr<Value>) {
      return kept.get();
    } else {
      return kept;
    }
  } else {
    return map.try_emplace(std::forward<Key>(key), std::move(value))
        .first->second;
  }
}

}  // namespace fxcrt

#endif  // CORE_FXCRT_LOCKED_MAP_H_
