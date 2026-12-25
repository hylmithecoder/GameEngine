#pragma once
// Crash report as a plain SDL message box: used when the Hub's report window is
// not available (no Hub next to the editor, or OpenGL itself does not work).
#include <SDL3/SDL.h>
#include <core_engine/CrashReporter.hpp>
#include <iostream>

namespace ilmeee::crash {

inline int ShowMessageBox(const std::string &path) {
  Report report;
  if (!Load(path, report)) {
    std::cerr << "Cannot read crash report " << path << "\n";
    return 1;
  }
  const std::string text = report.app + " stopped because of an error.\n\n" + report.reason +
                           "\n\nReport file:\n" + path +
                           "\n\nReporting opens a prefilled GitHub issue in your browser; "
                           "nothing is sent until you submit it there.";
  const SDL_MessageBoxButtonData buttons[] = {
      {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Close"},
      {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Report on GitHub"},
  };
  SDL_MessageBoxData box{};
  box.flags = SDL_MESSAGEBOX_ERROR;
  box.title = "Ilmeee crash report";
  box.message = text.c_str();
  box.numbuttons = 2;
  box.buttons = buttons;
  int chosen = 0;
  if (!SDL_ShowMessageBox(&box, &chosen)) {
    std::cerr << text << "\n" << SDL_GetError() << "\n";
    return 1;
  }
  std::string error;
  if (chosen == 1 && !OpenInBrowser(CrashIssueUrl(report, ""), error)) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Ilmeee crash report", error.c_str(), nullptr);
    return 1;
  }
  return 0;
}

} // namespace ilmeee::crash
