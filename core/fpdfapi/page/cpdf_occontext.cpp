// Copyright 2016 The PDFium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// Original code copyright 2014 Foxit Software Inc. http://www.foxitsoftware.com

#include "core/fpdfapi/page/cpdf_occontext.h"

#include <set>

#include "core/fpdfapi/page/cpdf_pageobject.h"
#include "core/fpdfapi/parser/cpdf_array.h"
#include "core/fpdfapi/parser/cpdf_dictionary.h"
#include "core/fpdfapi/parser/cpdf_document.h"
#include "core/fxcrt/check.h"

namespace {

bool IsViewIntent(const ByteString& bsIntent) {
  return bsIntent == "All" || bsIntent == "View";
}

ByteStringView GetUsageTypeString(CPDF_OCContext::UsageType eType) {
  switch (eType) {
    case CPDF_OCContext::kDesign:
      return "Design";
    case CPDF_OCContext::kPrint:
      return "Print";
    case CPDF_OCContext::kExport:
      return "Export";
    default:
      return "View";
  }
}

}  // namespace

CPDF_OCContext::CPDF_OCContext(CPDF_Document* doc, UsageType eUsageType)
    : document_(doc), usage_type_(eUsageType) {
  DCHECK(doc);
}

CPDF_OCContext::~CPDF_OCContext() = default;

bool CPDF_OCContext::HasViewIntent(const CPDF_Dictionary* dict,
                                   bool bDefault) const {
  RetainPtr<const CPDF_Object> pIntent = dict->GetDirectObjectFor("Intent");
  if (!pIntent) {
    return bDefault;
  }

  const CPDF_Array* pArray = pIntent->AsArray();
  if (!pArray) {
    return IsViewIntent(pIntent->GetString());
  }

  const auto [it, is_new] =
      intent_cache_.try_emplace(pdfium::WrapRetain(pArray), false);
  if (is_new) {
    for (size_t i = 0; !it->second && i < pArray->size(); i++) {
      it->second = IsViewIntent(pArray->GetByteStringAt(i));
    }
  }
  return it->second;
}

RetainPtr<const CPDF_Dictionary> CPDF_OCContext::GetConfig(
    const CPDF_Dictionary* pOCProperties) const {
  RetainPtr<const CPDF_Dictionary> pConfig = pOCProperties->GetDictFor("D");
  RetainPtr<const CPDF_Array> pConfigArray =
      pOCProperties->GetArrayFor("Configs");
  if (!pConfigArray) {
    return pConfig;
  }

  for (size_t i = 0; i < pConfigArray->size(); i++) {
    RetainPtr<const CPDF_Dictionary> pFind = pConfigArray->GetDictAt(i);
    if (pFind && HasViewIntent(pFind.Get(), /*bDefault=*/false)) {
      return pFind;
    }
  }
  return pConfig;
}

CPDF_OCContext::States CPDF_OCContext::LoadConfigStates(
    ByteStringView config) const {
  States states;
  RetainPtr<const CPDF_Dictionary> pOCProperties =
      document_->GetRoot()->GetDictFor("OCProperties");
  RetainPtr<const CPDF_Array> pOCGs =
      pOCProperties ? pOCProperties->GetArrayFor("OCGs") : nullptr;
  RetainPtr<const CPDF_Dictionary> pConfig =
      pOCGs ? GetConfig(pOCProperties.Get()) : nullptr;
  if (!pConfig) {
    return states;
  }

  const bool bBase = pConfig->GetByteStringFor("BaseState", "ON") != "OFF";
  for (size_t i = 0; i < pOCGs->size(); i++) {
    states.try_emplace(pOCGs->GetDirectObjectAt(i), bBase);
  }
  for (bool bState : {true, false}) {
    RetainPtr<const CPDF_Array> pArray =
        pConfig->GetArrayFor(bState ? "ON" : "OFF");
    for (size_t i = 0; pArray && i < pArray->size(); i++) {
      auto it = states.find(pArray->GetDirectObjectAt(i));
      if (it != states.end()) {
        it->second = bState;
      }
    }
  }

  RetainPtr<const CPDF_Array> pArray = pConfig->GetArrayFor("AS");
  if (!pArray) {
    return states;
  }

  // The last entry for a group counts. So read the entries from the last one,
  // and take each array and each group of an array one time. Many entries can
  // name one array.
  ByteString csFind({config, "State"});
  std::set<RetainPtr<const CPDF_Object>> seen;
  for (size_t n = pArray->size(); n > 0; n--) {
    RetainPtr<const CPDF_Dictionary> pUsage = pArray->GetDictAt(n - 1);
    if (!pUsage || pUsage->GetByteStringFor("Event", "View") != config) {
      continue;
    }

    RetainPtr<const CPDF_Array> pGroups = pUsage->GetArrayFor("OCGs");
    RetainPtr<const CPDF_Dictionary> pState = pUsage->GetDictFor(config);
    if (!pGroups || !pState || !seen.insert(pGroups).second) {
      continue;
    }

    const bool bState =
        pState->GetByteStringFor(csFind.AsStringView()) != "OFF";
    for (size_t i = 0; i < pGroups->size(); i++) {
      auto it = states.find(pGroups->GetDirectObjectAt(i));
      if (it != states.end() && seen.insert(it->first).second) {
        it->second = bState;
      }
    }
  }
  return states;
}

bool CPDF_OCContext::LoadOCGStateFromConfig(
    ByteStringView config,
    const CPDF_Dictionary* pOCGDict) const {
  if (!config_states_) {
    config_states_ = LoadConfigStates(config);
  }
  // A group that the document does not list is visible.
  const auto it = config_states_->find(pOCGDict);
  return it == config_states_->end() || it->second;
}

bool CPDF_OCContext::LoadOCGState(const CPDF_Dictionary* pOCGDict) const {
  if (!HasViewIntent(pOCGDict, /*bDefault=*/true)) {
    return true;
  }

  ByteStringView state = GetUsageTypeString(usage_type_);
  RetainPtr<const CPDF_Dictionary> pUsage = pOCGDict->GetDictFor("Usage");
  if (pUsage) {
    RetainPtr<const CPDF_Dictionary> pState = pUsage->GetDictFor(state);
    if (pState) {
      ByteString csFind({state, "State"});
      if (pState->KeyExist(csFind.AsStringView())) {
        return pState->GetByteStringFor(csFind.AsStringView()) != "OFF";
      }
    }
    if (state != "View") {
      pState = pUsage->GetDictFor("View");
      if (pState && pState->KeyExist("ViewState")) {
        return pState->GetByteStringFor("ViewState") != "OFF";
      }
    }
  }
  return LoadOCGStateFromConfig(state, pOCGDict);
}

bool CPDF_OCContext::GetOCGVisible(const CPDF_Dictionary* pOCGDict) const {
  if (!pOCGDict) {
    return false;
  }

  const auto it = ogcstate_cache_.find(pOCGDict);
  if (it != ogcstate_cache_.end()) {
    return it->second;
  }

  bool bState = LoadOCGState(pOCGDict);
  ogcstate_cache_[pdfium::WrapRetain(pOCGDict)] = bState;
  return bState;
}

bool CPDF_OCContext::CheckPageObjectVisible(const CPDF_PageObject* pObj) const {
  const CPDF_ContentMarks* pMarks = pObj->GetContentMarks();
  for (size_t i = 0; i < pMarks->CountItems(); ++i) {
    const CPDF_ContentMarkItem* item = pMarks->GetItem(i);
    if (item->GetName() == "OC" &&
        item->GetParamType() == CPDF_ContentMarkItem::kPropertiesDict &&
        !CheckOCGDictVisible(item->GetParam().Get())) {
      return false;
    }
  }
  return true;
}

bool CPDF_OCContext::GetOCGVE(const CPDF_Array* pExpression, int nLevel) const {
  if (nLevel > 32 || !pExpression) {
    return false;
  }

  // An array that names itself reads as false there, as one that nests too
  // deep.
  const auto [it, is_new] =
      ve_cache_.try_emplace(pdfium::WrapRetain(pExpression), false);
  if (is_new) {
    it->second = LoadOCGVE(pExpression, nLevel);
  }
  return it->second;
}

bool CPDF_OCContext::LoadOCGVE(const CPDF_Array* pExpression,
                               int nLevel) const {
  ByteString csOperator = pExpression->GetByteStringAt(0);
  if (csOperator == "Not") {
    RetainPtr<const CPDF_Object> pOCGObj = pExpression->GetDirectObjectAt(1);
    if (!pOCGObj) {
      return false;
    }
    if (const CPDF_Dictionary* dict = pOCGObj->AsDictionary()) {
      return !GetOCGVisible(dict);
    }
    if (const CPDF_Array* pArray = pOCGObj->AsArray()) {
      return !GetOCGVE(pArray, nLevel + 1);
    }
    return false;
  }

  if (csOperator != "Or" && csOperator != "And") {
    return false;
  }

  bool bValue = false;
  for (size_t i = 1; i < pExpression->size(); i++) {
    RetainPtr<const CPDF_Object> pOCGObj = pExpression->GetDirectObjectAt(i);
    if (!pOCGObj) {
      continue;
    }

    bool bItem = false;
    if (const CPDF_Dictionary* dict = pOCGObj->AsDictionary()) {
      bItem = GetOCGVisible(dict);
    } else if (const CPDF_Array* pArray = pOCGObj->AsArray()) {
      bItem = GetOCGVE(pArray, nLevel + 1);
    }

    if (i == 1) {
      bValue = bItem;
    } else {
      if (csOperator == "Or") {
        bValue = bValue || bItem;
      } else {
        bValue = bValue && bItem;
      }
    }
  }
  return bValue;
}

bool CPDF_OCContext::LoadOCMDState(const CPDF_Dictionary* pOCMDDict) const {
  RetainPtr<const CPDF_Array> pVE = pOCMDDict->GetArrayFor("VE");
  if (pVE) {
    return GetOCGVE(pVE.Get(), 0);
  }

  ByteString csP = pOCMDDict->GetByteStringFor("P", "AnyOn");
  RetainPtr<const CPDF_Object> pOCGObj = pOCMDDict->GetDirectObjectFor("OCGs");
  if (!pOCGObj) {
    return true;
  }

  if (const CPDF_Dictionary* dict = pOCGObj->AsDictionary()) {
    return GetOCGVisible(dict);
  }

  const CPDF_Array* pArray = pOCGObj->AsArray();
  if (!pArray) {
    return true;
  }

  const auto [it, is_new] =
      list_cache_.try_emplace(pdfium::WrapRetain(pArray));
  ListStates& states = it->second;
  if (is_new) {
    for (size_t i = 0;
         !(states.any_on && states.any_off) && i < pArray->size(); i++) {
      RetainPtr<const CPDF_Dictionary> pItemDict = pArray->GetDictAt(i);
      if (pItemDict) {
        (GetOCGVisible(pItemDict.Get()) ? states.any_on : states.any_off) =
            true;
      }
    }
  }

  // At least one entry of OCGs needs to be a valid dictionary for it to be
  // considered present. See "OCGs" in Table 99 in the ISO 32000-1:2008 spec.
  if (!states.any_on && !states.any_off) {
    return true;
  }
  return (csP == "AnyOn" && states.any_on) ||
         (csP == "AnyOff" && states.any_off) ||
         (csP == "AllOn" && !states.any_off) ||
         (csP == "AllOff" && !states.any_on);
}

bool CPDF_OCContext::CheckOCGDictVisible(
    const CPDF_Dictionary* pOCGDict) const {
  if (!pOCGDict) {
    return true;
  }

  ByteString csType = pOCGDict->GetByteStringFor("Type", "OCG");
  if (csType == "OCG") {
    return GetOCGVisible(pOCGDict);
  }

  const auto it = ocmd_cache_.find(pOCGDict);
  if (it != ocmd_cache_.end()) {
    return it->second;
  }

  bool state = LoadOCMDState(pOCGDict);
  ocmd_cache_[pdfium::WrapRetain(pOCGDict)] = state;
  return state;
}
