#pragma once
#include <imgui.h>

namespace ilmeee {

// East Asian glyphs taken from assets/fonts/zh-cn.ttf, for the editor and the
// Hub. ImGui's ChineseSimplifiedCommon holds only ~2500 characters, so names
// from Japanese / Traditional Chinese / Korean models (髪, 顔, 臉, 한) showed
// up as '?'.
inline constexpr ImWchar kEastAsianRanges[] = {
    0x2000, 0x206F, // General punctuation
    0x3000, 0x30FF, // CJK punctuation, hiragana, katakana
    0x3105, 0x312F, // Bopomofo
    0x31F0, 0x31FF, // Katakana phonetic extensions
    0x4E00, 0x9FFF, // CJK unified ideographs (Chinese, kanji, hanja)
    0xAC00, 0xD7A3, // Hangul
    0xF900, 0xFAFF, // CJK compatibility ideographs
    0xFF00, 0xFFEF, // Full-width / half-width forms
    0,
};

// Merges the font at `path` into the last added font. ~32000 glyphs: without
// oversampling the atlas is 2048x4096 (32 MB) instead of 4096x4096.
inline ImFont *MergeEastAsianFont(ImFontAtlas *atlas, const char *path, float sizePx) {
  ImFontConfig cfg;
  cfg.MergeMode = true;
  cfg.GlyphOffset.y = 1.0f;
  cfg.OversampleH = cfg.OversampleV = 1;
  return atlas->AddFontFromFileTTF(path, sizePx, &cfg, kEastAsianRanges);
}

} // namespace ilmeee
