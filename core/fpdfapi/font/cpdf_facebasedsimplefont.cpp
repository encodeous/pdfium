// Copyright 2026 The PDFium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "core/fpdfapi/font/cpdf_facebasedsimplefont.h"

#include <algorithm>
#include <array>
#include <utility>

#include "constants/font_encodings.h"
#include "core/fpdfapi/parser/cpdf_array.h"
#include "core/fpdfapi/parser/cpdf_dictionary.h"
#include "core/fpdfapi/parser/cpdf_document.h"
#include "core/fxcrt/fx_codepage.h"
#include "core/fxge/cfx_face.h"
#include "core/fxge/fx_font.h"

CPDF_FaceBasedSimpleFont::CPDF_FaceBasedSimpleFont(
    CPDF_Document* document,
    RetainPtr<CPDF_Dictionary> font_dict)
    : CPDF_SimpleFont(document, std::move(font_dict)) {
  std::ranges::fill(char_width_, 0xffff);
  glyph_index_.fill(0xffff);
  char_bbox_.fill(FX_RECT(-1, -1, -1, -1));
}

CPDF_FaceBasedSimpleFont::~CPDF_FaceBasedSimpleFont() = default;

int CPDF_FaceBasedSimpleFont::GlyphFromCharCode(uint32_t charcode,
                                                bool* pVertGlyph) {
  if (pVertGlyph) {
    *pVertGlyph = false;
  }

  if (charcode > 0xff) {
    return -1;
  }

  int index = glyph_index_[charcode];
  if (index == 0xffff) {
    return -1;
  }

  return index;
}

void CPDF_FaceBasedSimpleFont::LoadCharMetrics(int charcode) {
  if (!font_.HasFace()) {
    return;
  }
  if (charcode < 0 || charcode > 0xff) {
    return;
  }
  int glyph_index = glyph_index_[charcode];
  if (glyph_index == 0xffff) {
    if (!font_file_ && charcode != 32) {
      LoadCharMetrics(32);
      char_bbox_[charcode] = char_bbox_[32];
      if (use_font_width_) {
        char_width_[charcode] = char_width_[32].load();
      }
    }
    return;
  }
  RetainPtr<CFX_Face> face = font_.GetFace();
  if (!face) {
    return;
  }

  std::scoped_lock session(face->lock());
  int err = face->LoadGlyph(glyph_index, /*scale=*/false);
  if (err) {
    return;
  }

  char_bbox_[charcode] = face->GetGlyphBBox(glyph_index);
  if (use_font_width_) {
    int TT_Width = face->GetGlyphTTWidth(glyph_index);
    if (char_width_[charcode] == 0xffff) {
      char_width_[charcode] = TT_Width;
    } else if (TT_Width && !IsEmbedded()) {
      char_bbox_[charcode].right =
          char_bbox_[charcode].right * char_width_[charcode] / TT_Width;
      char_bbox_[charcode].left =
          char_bbox_[charcode].left * char_width_[charcode] / TT_Width;
    }
  }
}

void CPDF_FaceBasedSimpleFont::LoadCharWidths(
    const CPDF_Dictionary* font_desc) {
  RetainPtr<const CPDF_Array> width_array = font_dict_->GetArrayFor("Widths");
  use_font_width_ = !width_array;
  if (!width_array) {
    return;
  }

  if (font_desc && font_desc->KeyExist("MissingWidth")) {
    int missing_width = font_desc->GetIntegerFor("MissingWidth");
    std::ranges::fill(char_width_, missing_width);
  }

  size_t width_start = font_dict_->GetIntegerFor("FirstChar", 0);
  size_t width_end = font_dict_->GetIntegerFor("LastChar", 0);
  if (width_start > 255) {
    return;
  }

  if (width_end == 0 || width_end >= width_start + width_array->size()) {
    width_end = width_start + width_array->size() - 1;
  }
  if (width_end > 255) {
    width_end = 255;
  }
  for (size_t i = width_start; i <= width_end; i++) {
    char_width_[i] = width_array->GetIntegerAt(i - width_start);
  }
}

int CPDF_FaceBasedSimpleFont::GetCharWidth(uint32_t charcode) {
  if (charcode > 0xff) {
    charcode = 0;
  }

  if (char_width_[charcode] == 0xffff) {
    std::scoped_lock lock(lock_);
    LoadCharMetrics(charcode);
    if (char_width_[charcode] == 0xffff) {
      char_width_[charcode] = 0;
    }
  }
  return char_width_[charcode];
}

FX_RECT CPDF_FaceBasedSimpleFont::GetCharBBox(uint32_t charcode) {
  if (charcode > 0xff) {
    charcode = 0;
  }

  std::scoped_lock lock(lock_);
  if (char_bbox_[charcode].left == -1) {
    LoadCharMetrics(charcode);
  }

  return char_bbox_[charcode];
}

bool CPDF_FaceBasedSimpleFont::LoadCommon() {
  RetainPtr<const CPDF_Dictionary> font_desc =
      font_dict_->GetDictFor("FontDescriptor");
  if (document_ && document_->text_only_fonts() &&
      CanMapTextWithoutProgram(font_desc.Get())) {
    return LoadForTextOnly(font_desc.Get());
  }
  if (font_desc) {
    LoadFontDescriptor(font_desc.Get());
  }
  LoadCharWidths(font_desc.Get());
  if (font_file_) {
    MaybeRemoveSubsettedFontPrefix(base_font_name_);
  } else {
    LoadSubstFont();
  }
  if (!FontStyleIsSymbolic(flags_)) {
    base_encoding_ = FontEncoding::kStandard;
  }
  LoadPDFEncoding(!!font_file_, font_.IsTTFont());
  LoadGlyphMap();
  char_names_.clear();
  if (!HasFace()) {
    return true;
  }

  if (FontStyleIsAllCaps(flags_)) {
    static const auto kLowercases =
        std::to_array<std::pair<const uint8_t, const uint8_t>>(
            {{'a', 'z'}, {0xe0, 0xf6}, {0xf8, 0xfd}});
    for (const auto& lower : kLowercases) {
      for (int i = lower.first; i <= lower.second; ++i) {
        if (glyph_index_[i] != 0xffff && font_file_) {
          continue;
        }
        int j = i - 32;
        glyph_index_[i] = glyph_index_[j];
        if (char_width_[j]) {
          char_width_[i] = char_width_[j].load();
          char_bbox_[i] = char_bbox_[j];
        }
      }
    }
  }
  CheckFontMetrics();
  return true;
}

// The text of a font's codes comes from its dictionary alone when the
// dictionary gives every character's width (/Widths: positions, and so spaces
// and order) and maps codes to Unicode: through /ToUnicode, or through glyph
// names, those of a named standard encoding or /Differences names the Adobe
// glyph list knows. Symbolic fonts, and embedded fonts without /Encoding, use
// their program's own encoding or character map, so they load it.
bool CPDF_FaceBasedSimpleFont::CanMapTextWithoutProgram(
    const CPDF_Dictionary* font_desc) const {
  if (!font_dict_->GetArrayFor("Widths")) {
    return false;
  }
  const int flags =
      font_desc ? font_desc->GetIntegerFor("Flags", pdfium::kFontStyleNonSymbolic)
                : flags_;
  if (FontStyleIsSymbolic(flags)) {
    return false;
  }
  if (font_dict_->KeyExist("ToUnicode")) {
    return true;
  }
  const bool embedded =
      font_desc && (font_desc->KeyExist("FontFile") ||
                    font_desc->KeyExist("FontFile2") ||
                    font_desc->KeyExist("FontFile3"));
  RetainPtr<const CPDF_Object> encoding =
      font_dict_->GetDirectObjectFor("Encoding");
  if (!encoding) {
    return !embedded;
  }
  if (encoding->IsName()) {
    const ByteString name = encoding->GetString();
    return name == pdfium::font_encodings::kWinAnsiEncoding ||
           name == pdfium::font_encodings::kMacRomanEncoding ||
           name == pdfium::font_encodings::kMacExpertEncoding ||
           name == "StandardEncoding";
  }
  const CPDF_Dictionary* dict = encoding->AsDictionary();
  if (!dict) {
    return false;
  }
  const ByteString base = dict->GetByteStringFor("BaseEncoding");
  if (base.IsEmpty() && embedded) {
    return false;
  }
  RetainPtr<const CPDF_Array> differences = dict->GetArrayFor("Differences");
  if (!differences) {
    return true;
  }
  for (size_t i = 0; i < differences->size(); ++i) {
    RetainPtr<const CPDF_Object> item = differences->GetDirectObjectAt(i);
    if (item && item->IsName() &&
        UnicodeFromAdobeName(item->GetString().c_str()) == 0) {
      return false;
    }
  }
  return true;
}

// Loads what text extraction needs: the descriptor's flags and metrics, the
// widths and the Unicode of each code from glyph names (what LoadGlyphMap()
// fills from the program otherwise). No face: nothing is drawn with it.
bool CPDF_FaceBasedSimpleFont::LoadForTextOnly(
    const CPDF_Dictionary* font_desc) {
  bool embedded = false;
  if (font_desc) {
    LoadFontDescriptor(font_desc, /*load_program=*/false);
    embedded = font_desc->KeyExist("FontFile") ||
               font_desc->KeyExist("FontFile2") ||
               font_desc->KeyExist("FontFile3");
  }
  LoadCharWidths(font_desc);
  if (embedded) {
    MaybeRemoveSubsettedFontPrefix(base_font_name_);
  }
  if (!FontStyleIsSymbolic(flags_)) {
    base_encoding_ = FontEncoding::kStandard;
  }
  LoadPDFEncoding(embedded, IsTrueTypeFont());
  if (base_encoding_ == FontEncoding::kBuiltin) {
    base_encoding_ = FontEncoding::kStandard;
  }
  for (uint32_t charcode = 0; charcode < kInternalTableSize; charcode++) {
    const char* name = GetAdobeCharName(base_encoding_, char_names_, charcode);
    if (name) {
      encoding_.SetUnicode(charcode, UnicodeFromAdobeName(name));
    }
  }
  char_names_.clear();
  // A box for each character: its width by the font's ascent and descent. The
  // text page compares text objects by the boxes of their characters; empty ones
  // made objects of a single letter look like a repeat of the one before.
  const int top = ascent_ ? ascent_ : (font_bbox_.top ? font_bbox_.top : 800);
  const int bottom =
      descent_ ? descent_ : (font_bbox_.bottom ? font_bbox_.bottom : -200);
  for (size_t charcode = 0; charcode < kInternalTableSize; charcode++) {
    const int width = char_width_[charcode] == 0xffff ? 0 : char_width_[charcode].load();
    char_bbox_[charcode] = FX_RECT(0, top, width, bottom);
  }
  return true;
}

void CPDF_FaceBasedSimpleFont::LoadSubstFont() {
  if (!use_font_width_ && !FontStyleIsFixedPitch(flags_)) {
    int width = 0;
    size_t i;
    for (i = 0; i < kInternalTableSize; i++) {
      if (char_width_[i] == 0 || char_width_[i] == 0xffff) {
        continue;
      }

      if (width == 0) {
        width = char_width_[i];
      } else if (width != char_width_[i]) {
        break;
      }
    }
    if (i == kInternalTableSize && width) {
      flags_ |= pdfium::kFontStyleFixedPitch;
    }
  }

  int weight = GetFontWeight().value_or(pdfium::kFontWeightNormal);
  if (weight < pdfium::kFontWeightExtraLight ||
      weight > pdfium::kFontWeightExtraBold) {
    weight = pdfium::kFontWeightNormal;
  }
  font_.LoadSubstFace(base_font_name_, IsTrueTypeFont(), flags_, weight,
                      italic_angle_, FX_CodePage::kDefANSI,
                      /*bVertical=*/false);
}

bool CPDF_FaceBasedSimpleFont::HasFontWidths() const {
  return !use_font_width_;
}
