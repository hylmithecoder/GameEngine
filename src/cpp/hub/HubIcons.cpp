#include <hub/HubIcons.hpp>
#include <ui/LucideIcons.hpp>

#include <imgui.h>

// The Hub does not link SvgIconManager (it is tied to Vulkan), so it carries
// its own nanosvg implementation.
#define NANOSVG_IMPLEMENTATION
#include <nanosvg.h>
#define NANOSVGRAST_IMPLEMENTATION
#include <nanosvgrast.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace hub {
namespace {

struct Glyph {
  ImWchar cp;
  std::string file; // under assets/icons/
};

// Order = code points U+E200, U+E201, ... (keep in sync with HubIcons.hpp).
const Glyph kGlyphs[] = {
    {0xE200, "hub_folder.svg"},       {0xE201, "hub_folder_open.svg"},
    {0xE202, "plus.svg"},             {0xE203, "hub_trash.svg"},
    {0xE204, "hub_play.svg"},         {0xE205, "hub_stop.svg"},
    {0xE206, "ui_search.svg"},        {0xE207, "ui_refresh.svg"},
    {0xE208, "ui_eye.svg"},           {0xE209, "info.svg"},
    {0xE20A, "ui_warn.svg"},          {0xE20B, "ui_error.svg"},
    {0xE20C, "ui_filter.svg"},        {0xE20D, "hub_globe.svg"},
    {0xE20E, "hub_lan.svg"},          {0xE20F, "hub_book.svg"},
    {0xE210, "hub_settings.svg"},     {0xE211, "hub_template.svg"},
    {0xE212, "hub_download.svg"},     {0xE213, "hub_upload.svg"},
    {0xE214, "hub_link.svg"},         {0xE215, "hub_copy.svg"},
    {0xE216, "hub_chevron_down.svg"}, {0xE217, "hub_chevron_up.svg"},
    {0xE218, "hub_scroll_end.svg"},   {0xE219, "hub_user.svg"},
    {0xE21A, "hub_server.svg"},       {0xE21B, "hub_check.svg"},
    {0xE21C, "hub_close.svg"},        {0xE21D, "hub_key.svg"},
    {0xE21E, "hub_terminal.svg"},     {0xE21F, "box.svg"},
    {0xE220, "image.svg"},
};

// kGlyphs plus the Lucide set shared with the editor (LC_*).
std::vector<Glyph> AllGlyphs() {
  std::vector<Glyph> all;
  for (const auto &g : kGlyphs)
    all.push_back({g.cp, "svg/" + g.file});
  for (const auto &g : ilmeee::kLucideGlyphs)
    all.push_back({g.codepoint, std::string("lucide/") + g.name + ".svg"});
  return all;
}

// RGBA, size x size, icon centred; nullptr when the file cannot be parsed.
std::vector<unsigned char> Rasterize(const std::string &file, int size) {
  const std::string path = "assets/icons/" + file;
  NSVGimage *img = nsvgParseFromFile(path.c_str(), "px", 96.0f);
  if (!img || img->width <= 0.0f || img->height <= 0.0f) {
    if (img)
      nsvgDelete(img);
    return {};
  }
  NSVGrasterizer *rast = nsvgCreateRasterizer();
  std::vector<unsigned char> px((size_t)size * (size_t)size * 4, 0);
  const float scale = std::min((float)size / img->width, (float)size / img->height);
  const float ox = ((float)size - img->width * scale) * 0.5f;
  const float oy = ((float)size - img->height * scale) * 0.5f;
  nsvgRasterize(rast, img, ox, oy, scale, px.data(), size, size, size * 4);
  nsvgDeleteRasterizer(rast);
  nsvgDelete(img);
  return px;
}

} // namespace

int BakeHubIcons(ImFontAtlas *atlas, ImFont *font, float fontSizePx) {
  if (!atlas || !font)
    return 0;
  const int iconPx = std::max(12, (int)std::lround(fontSizePx));
  // Vertically centred on the text line; a little advance after the icon.
  const float offsetY = std::max(0.0f, (fontSizePx - (float)iconPx) * 0.5f + 1.0f);
  const std::vector<Glyph> glyphs = AllGlyphs();
  std::vector<int> rects;
  for (const auto &g : glyphs)
    rects.push_back(atlas->AddCustomRectFontGlyph(font, g.cp, iconPx, iconPx,
                                                  (float)iconPx + 1.0f, ImVec2(0.0f, offsetY)));

  unsigned char *tex = nullptr;
  int texW = 0, texH = 0;
  atlas->GetTexDataAsRGBA32(&tex, &texW, &texH);
  if (!tex || texW <= 0 || texH <= 0)
    return 0;
  ImU32 *dst = reinterpret_cast<ImU32 *>(tex);
  int baked = 0;
  for (size_t i = 0; i < rects.size(); ++i) {
    const ImFontAtlasCustomRect *r = atlas->GetCustomRectByIndex(rects[i]);
    if (!r || !r->IsPacked())
      continue;
    const auto px = Rasterize(glyphs[i].file, iconPx);
    if (px.empty())
      continue;
    for (int y = 0; y < iconPx; ++y)
      for (int x = 0; x < iconPx; ++x)
        dst[(size_t)(r->Y + y) * (size_t)texW + (size_t)(r->X + x)] =
            IM_COL32(255, 255, 255, px[((size_t)y * (size_t)iconPx + (size_t)x) * 4 + 3]);
    ++baked;
  }
  return baked;
}

} // namespace hub
