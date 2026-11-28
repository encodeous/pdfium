// Copyright 2020 The PDFium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// Deliberately not including opj_malloc.h, which has poisoned malloc and
// friends.

#include <stddef.h>
#include <stdint.h>

#include "core/fxcrt/check_op.h"
#include "core/fxcrt/fx_memory.h"
#include "core/fxcrt/fx_safe_types.h"
#include "core/fxcrt/work_meter.h"
#include "third_party/libopenjpeg/opj_decode_bytes.h"

namespace {

// The count of the decode on this thread, or null. OpenJPEG must run on the
// thread of the decode: PDFium builds it with no thread pool (no MUTEX_* in
// opj_config_private.h, and no call of opj_codec_set_threads()). A worker
// thread would see no count, and its allocations would pass the meter.
constinit thread_local uint64_t* g_decode_bytes = nullptr;

// Adds `size` to the count of the decode on this thread, and returns whether
// the count fits in the image bytes that remain on the meter.
bool Admit(pdfium::CheckedNumeric<uint64_t> size) {
  if (!g_decode_bytes) {
    return true;
  }
  size += *g_decode_bytes;
  if (!size.IsValid()) {
    return false;
  }
  *g_decode_bytes = size.ValueOrDie();
  return fxcrt::WorkMeter::Fits(fxcrt::WorkMeter::kImageBytes,
                                *g_decode_bytes);
}

// opj_malloc(), opj_calloc() and opj_realloc() keep the size of a block in a
// header before it, so that a realloc counts only its growth. OpenJPEG grows
// the buffer of a tile at each of its tile-parts, and a tile can have 255.
// OpenJPEG never reallocates an aligned block, so those have no header. The
// header also holds a fixed tag, which opj_free() and opj_realloc() check: a
// block of another family ends the process, and does not corrupt the heap.
struct Header {
  size_t size;
  uint32_t tag;
};
// 16 bytes keep the alignment of malloc() on each target. alignof(max_align_t)
// is 8 on Apple arm64, where malloc() gives 16.
constexpr size_t kHeaderSize = 16;
static_assert(sizeof(Header) <= kHeaderSize);
static_assert(kHeaderSize % alignof(max_align_t) == 0);
constexpr uint32_t kTag = 0x4f504a48;  // "OPJH"

// Returns the block after the header of `base`, which holds `size`.
void* WithHeader(void* base, size_t size) {
  if (!base) {
    return nullptr;
  }
  *static_cast<Header*>(base) = {size, kTag};
  return static_cast<uint8_t*>(base) + kHeaderSize;
}

Header* HeaderOf(void* block) {
  Header* header =
      reinterpret_cast<Header*>(static_cast<uint8_t*>(block) - kHeaderSize);
  CHECK_EQ(header->tag, kTag);
  return header;
}

}  // namespace

OpjDecodeBytesScope::OpjDecodeBytesScope(uint64_t* bytes)
    : previous_(g_decode_bytes) {
  g_decode_bytes = bytes;
}

OpjDecodeBytesScope::~OpjDecodeBytesScope() {
  g_decode_bytes = previous_;
}

extern "C" {

void* opj_malloc(size_t size) {
  pdfium::CheckedNumeric<size_t> total = size;
  total += kHeaderSize;
  return total.IsValid() && Admit(size)
             ? WithHeader(FXMEM_DefaultAlloc(total.ValueOrDie()), size)
             : nullptr;
}

void* opj_calloc(size_t numOfElements, size_t sizeOfElements) {
  pdfium::CheckedNumeric<size_t> size = numOfElements;
  size *= sizeOfElements;
  pdfium::CheckedNumeric<size_t> total = size + kHeaderSize;
  return total.IsValid() && Admit(size.ValueOrDie())
             ? WithHeader(FXMEM_DefaultCalloc(1, total.ValueOrDie()),
                          size.ValueOrDie())
             : nullptr;
}

void* opj_aligned_malloc(size_t size) {
  return size && Admit(size) ? FX_AlignedAlloc(size, 16) : nullptr;
}

void opj_aligned_free(void* ptr) {
  FX_AlignedFree(ptr);
}

void* opj_aligned_32_malloc(size_t size) {
  return size && Admit(size) ? FX_AlignedAlloc(size, 32) : nullptr;
}

void* opj_realloc(void* m, size_t s) {
  if (!m) {
    return opj_malloc(s);
  }
  const size_t old_size = HeaderOf(m)->size;
  pdfium::CheckedNumeric<size_t> total = s;
  total += kHeaderSize;
  return total.IsValid() && Admit(s > old_size ? s - old_size : 0)
             ? WithHeader(FXMEM_DefaultRealloc(HeaderOf(m), total.ValueOrDie()),
                          s)
             : nullptr;
}

void opj_free(void* m) {
  if (m)
    FXMEM_DefaultFree(HeaderOf(m));
}

}  // extern "C"
