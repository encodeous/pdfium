// Copyright 2016 The PDFium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// Original code copyright 2014 Foxit Software Inc. http://www.foxitsoftware.com

#ifndef CORE_FPDFAPI_PAGE_CPDF_OCCONTEXT_H_
#define CORE_FPDFAPI_PAGE_CPDF_OCCONTEXT_H_

#include <functional>
#include <map>
#include <optional>

#include "core/fxcrt/bytestring.h"
#include "core/fxcrt/retain_ptr.h"
#include "core/fxcrt/unowned_ptr.h"

class CPDF_Array;
class CPDF_Dictionary;
class CPDF_Document;
class CPDF_Object;
class CPDF_PageObject;

class CPDF_OCContext final : public Retainable {
 public:
  enum UsageType { kView = 0, kDesign, kPrint, kExport };

  CONSTRUCT_VIA_MAKE_RETAIN;

  bool CheckOCGDictVisible(const CPDF_Dictionary* pOCGDict) const;
  bool CheckPageObjectVisible(const CPDF_PageObject* pObj) const;

 private:
  using States = std::map<RetainPtr<const CPDF_Object>, bool, std::less<>>;
  // Whether a list of groups has a visible one, and a hidden one.
  struct ListStates {
    bool any_on = false;
    bool any_off = false;
  };

  CPDF_OCContext(CPDF_Document* doc, UsageType eUsageType);
  ~CPDF_OCContext() override;

  // Whether the /Intent of `dict` is for the view, or `bDefault` without one.
  bool HasViewIntent(const CPDF_Dictionary* dict, bool bDefault) const;
  RetainPtr<const CPDF_Dictionary> GetConfig(
      const CPDF_Dictionary* pOCProperties) const;
  States LoadConfigStates(ByteStringView config) const;
  bool LoadOCGStateFromConfig(ByteStringView config,
                              const CPDF_Dictionary* pOCGDict) const;
  bool LoadOCGState(const CPDF_Dictionary* pOCGDict) const;
  bool GetOCGVisible(const CPDF_Dictionary* pOCGDict) const;
  bool GetOCGVE(const CPDF_Array* pExpression, int nLevel) const;
  bool LoadOCGVE(const CPDF_Array* pExpression, int nLevel) const;
  bool LoadOCMDState(const CPDF_Dictionary* pOCMDDict) const;

  UnownedPtr<CPDF_Document> const document_;
  const UsageType usage_type_;
  mutable std::map<RetainPtr<const CPDF_Dictionary>, bool, std::less<>>
      ogcstate_cache_;
  // The state that the configuration gives each group of the document. The
  // usage type is always the same, so it is read one time.
  mutable std::optional<States> config_states_;
  // The value of each expression array and each membership dictionary. Many
  // arrays and marks can name one array, so each is read one time.
  mutable std::map<RetainPtr<const CPDF_Array>, bool, std::less<>> ve_cache_;
  mutable std::map<RetainPtr<const CPDF_Dictionary>, bool, std::less<>>
      ocmd_cache_;
  // Whether each /Intent array is for the view. Many configurations and groups
  // can name one array.
  mutable std::map<RetainPtr<const CPDF_Array>, bool, std::less<>>
      intent_cache_;
  // The states of each /OCGs array. Many membership dictionaries can name one.
  mutable std::map<RetainPtr<const CPDF_Array>, ListStates, std::less<>>
      list_cache_;
};

#endif  // CORE_FPDFAPI_PAGE_CPDF_OCCONTEXT_H_
