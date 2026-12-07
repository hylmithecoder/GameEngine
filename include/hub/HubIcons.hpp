// SVG icons for IlmeeeHub, baked into the ImGui font as glyphs.
//
// Same approach as the editor's SvgIconManager::BakeFontIcons (and the same
// SVG files where a line icon exists), but without Vulkan: the Hub renders with
// OpenGL. Each icon is a Private Use Area code point, so it can sit inside any
// label and takes the text colour:
//
//   ImGui::Button(HICON_FOLDER_OPEN "  Open Folder");
//
// Files: assets/icons/svg/ (hub_*.svg = 24x24 line icons, stroke 2, round caps).
#pragma once

struct ImFontAtlas;
struct ImFont;

// U+E200.. (the editor uses U+E100..U+E11F)
#define HICON_FOLDER       "\xEE\x88\x80"
#define HICON_FOLDER_OPEN  "\xEE\x88\x81"
#define HICON_PLUS         "\xEE\x88\x82"
#define HICON_TRASH        "\xEE\x88\x83"
#define HICON_PLAY         "\xEE\x88\x84"
#define HICON_STOP         "\xEE\x88\x85"
#define HICON_SEARCH       "\xEE\x88\x86"
#define HICON_REFRESH      "\xEE\x88\x87"
#define HICON_EYE          "\xEE\x88\x88"
#define HICON_INFO         "\xEE\x88\x89"
#define HICON_WARN         "\xEE\x88\x8A"
#define HICON_ERROR        "\xEE\x88\x8B"
#define HICON_FILTER       "\xEE\x88\x8C"
#define HICON_GLOBE        "\xEE\x88\x8D"
#define HICON_LAN          "\xEE\x88\x8E"
#define HICON_BOOK         "\xEE\x88\x8F"
#define HICON_SETTINGS     "\xEE\x88\x90"
#define HICON_TEMPLATE     "\xEE\x88\x91"
#define HICON_DOWNLOAD     "\xEE\x88\x92"
#define HICON_UPLOAD       "\xEE\x88\x93"
#define HICON_LINK         "\xEE\x88\x94"
#define HICON_COPY         "\xEE\x88\x95"
#define HICON_CHEVRON_DOWN "\xEE\x88\x96"
#define HICON_CHEVRON_UP   "\xEE\x88\x97"
#define HICON_SCROLL_END   "\xEE\x88\x98"
#define HICON_USER         "\xEE\x88\x99"
#define HICON_SERVER       "\xEE\x88\x9A"
#define HICON_CHECK        "\xEE\x88\x9B"
#define HICON_CLOSE        "\xEE\x88\x9C"
#define HICON_KEY          "\xEE\x88\x9D"
#define HICON_TERMINAL     "\xEE\x88\x9E"
#define HICON_BOX          "\xEE\x88\x9F"
#define HICON_IMAGE        "\xEE\x88\xA0"

namespace hub {

// Adds every icon to `font` (call after the font is added, before the atlas is
// built / the first NewFrame). Missing or broken SVG files leave an empty
// glyph instead of failing. Returns how many icons were baked.
int BakeHubIcons(ImFontAtlas *atlas, ImFont *font, float fontSizePx);

} // namespace hub
