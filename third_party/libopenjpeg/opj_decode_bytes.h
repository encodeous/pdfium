// Copyright 2026 The PDFium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef THIRD_PARTY_LIBOPENJPEG_OPJ_DECODE_BYTES_H_
#define THIRD_PARTY_LIBOPENJPEG_OPJ_DECODE_BYTES_H_

#include <stdint.h>

// While the scope lives, each allocation of OpenJPEG on this thread adds its
// size to `bytes`, the count of one decode. An allocation fails when the
// count does not fit in the image bytes that remain on the current work meter
// (fxcrt::WorkMeter::Fits()). The count keeps what the decode freed, and a
// realloc adds only its growth, so the count is at least the most that the
// decode holds at once. The meter counts nothing: the caller counts what the
// decode keeps.
class OpjDecodeBytesScope {
 public:
  explicit OpjDecodeBytesScope(uint64_t* bytes);
  ~OpjDecodeBytesScope();

 private:
  uint64_t* const previous_;
};

#endif  // THIRD_PARTY_LIBOPENJPEG_OPJ_DECODE_BYTES_H_
