// Copyright 2016 The PDFium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// Original code copyright 2014 Foxit Software Inc. http://www.foxitsoftware.com

#include "core/fpdfapi/page/cpdf_imageloader.h"

#include <utility>

#include "core/fpdfapi/page/cpdf_dib.h"
#include "core/fpdfapi/page/cpdf_image.h"
#include "core/fpdfapi/page/cpdf_imageobject.h"
#include "core/fpdfapi/page/cpdf_pageimagecache.h"
#include "core/fpdfapi/page/cpdf_transferfunc.h"
#include "core/fxcrt/check.h"
#include "core/fxge/dib/cfx_dibitmap.h"

CPDF_ImageLoader::CPDF_ImageLoader() = default;

CPDF_ImageLoader::~CPDF_ImageLoader() {
  // A render can end before its decode.
  if (storing_) {
    cache_->StoreBitmap(image_.Get(), {}, max_size_required_, context_);
  }
  if (cache_) {
    cache_->ReleaseBitmap(image_.Get());
  }
}

bool CPDF_ImageLoader::Start(const CPDF_ImageObject* pImage,
                             CPDF_PageImageCache* pPageImageCache,
                             const CPDF_Dictionary* pFormResource,
                             const CPDF_Dictionary* pPageResource,
                             bool bStdCS,
                             CPDF_ColorSpace::Family eFamily,
                             bool bLoadMask,
                             const CFX_Size& max_size_required) {
  image_ = pImage->GetImage();
  if (pPageImageCache) {
    CPDF_PageImageCache::Decode decode;
    context_ = {pFormResource, pPageResource, bStdCS, eFamily, bLoadMask};
    switch (pPageImageCache->FindBitmap(image_, max_size_required, context_,
                                        &decode)) {
      case CPDF_PageImageCache::Find::kFound:
        cache_ = pPageImageCache;
        cached_ = true;
        bitmap_ = std::move(decode.bitmap);
        mask_ = std::move(decode.mask);
        matte_color_ = decode.matte_color;
        return false;
      case CPDF_PageImageCache::Find::kDecodeAndStore:
        cache_ = pPageImageCache;
        storing_ = true;
        max_size_required_ = max_size_required;
        break;
      case CPDF_PageImageCache::Find::kDecodeAlone:
        break;
    }
  }
  dib_ = image_->CreateNewDIB();
  CPDF_DIB::LoadState ret =
      dib_->StartLoadDIBBase(true, pFormResource, pPageResource, bStdCS,
                             eFamily, bLoadMask, max_size_required);
  if (ret == CPDF_DIB::LoadState::kContinue) {
    return true;
  }
  Finish(ret == CPDF_DIB::LoadState::kSuccess);
  return false;
}

bool CPDF_ImageLoader::Continue(PauseIndicatorIface* pPause) {
  CPDF_DIB::LoadState ret = dib_->ContinueLoadDIBBase(pPause);
  if (ret == CPDF_DIB::LoadState::kContinue) {
    // The render pauses and returns, so the draws on other threads stop
    // waiting, and this decode goes on alone.
    if (storing_) {
      cache_->StoreBitmap(image_.Get(), {}, max_size_required_, context_);
      storing_ = false;
    }
    return true;
  }
  Finish(ret == CPDF_DIB::LoadState::kSuccess);
  return false;
}

RetainPtr<CFX_DIBBase> CPDF_ImageLoader::TranslateImage(
    RetainPtr<CPDF_TransferFunc> pTransferFunc) {
  DCHECK(pTransferFunc);
  DCHECK(!pTransferFunc->GetIdentity());
  bitmap_ = pTransferFunc->TranslateImage(std::move(bitmap_));
  if (cached_ && mask_) {
    mask_ = mask_->Realize();
  }
  cached_ = false;
  return bitmap_;
}

void CPDF_ImageLoader::Finish(bool success) {
  CPDF_PageImageCache::Decode decode;
  if (success) {
    decode.mask = dib_->DetachMask();
    decode.matte_color = dib_->GetMatteColor();
    decode.bitmap = std::move(dib_);
  }
  dib_.Reset();
  if (storing_) {
    cached_ = true;
    decode = cache_->StoreBitmap(image_.Get(), std::move(decode),
                                 max_size_required_, context_);
    storing_ = false;
  }
  bitmap_ = std::move(decode.bitmap);
  mask_ = std::move(decode.mask);
  matte_color_ = decode.matte_color;
}
