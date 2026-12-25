#pragma once
// Crash handler shared by GameEngineSDL and IlmeeeHub.
//
//   ilmeee::crash::Install("GameEngineSDL");   // first thing in main()
//
// On a fatal signal / unhandled exception (SEH on Windows) the dying process
// writes ~/.ilmeeeengine/crash-reports/<app>-<time>-<pid>.txt and starts
// `IlmeeeHub --crash-report <file>` in a process of its own. That window shows
// the report and opens a prefilled GitHub issue in Chrome (or the default
// browser). Nothing is sent without the user pressing Submit on GitHub.
//
// ILMEEE_NO_CRASH_REPORTER=1 only writes the file (tests, CI, headless).

#include <string>
#include <vector>

namespace ilmeee::crash {

inline constexpr const char *kReportFlag = "--crash-report";

void Install(const char *appName);

// Same report + window for a failure that is not a signal, e.g. "no window
// could be created". Returns; the caller still shuts down and exits.
void ReportFatal(const std::string &reason);

struct Report {
  std::string path;
  std::string app, version, commit, system, time, reason;
  std::vector<std::string> stack; // innermost first
  std::vector<std::string> log;   // last console lines; never put in the URL
};

// Reads a report, resolves the stack to function/file:line where addr2line is
// available, removes the home directory, and rewrites the file that way.
// Can take a few seconds on a debug build: call it off the UI thread.
bool Load(const std::string &path, Report &out);

// Issue title + body, as the GitHub form will show them.
std::string IssueTitle(const Report &report);
std::string IssueBody(const Report &report, const std::string &userNotes);

// https://github.com/<repo>/issues/new?... ; the body is shortened to fit.
std::string IssueUrl(const std::string &title, const std::string &body);
std::string CrashIssueUrl(const Report &report, const std::string &userNotes);
// "Report a bug" menu items: empty template with version and system filled in.
std::string BugIssueUrl(const std::string &app, const std::string &title = "",
                        const std::string &details = "");

// Chrome / Chromium when installed, otherwise the default browser.
bool OpenInBrowser(const std::string &url, std::string &error);

// Folder with all reports (created on demand).
std::string ReportsDir();

// `text` with the home directory replaced by "~".
std::string Scrub(std::string text);

} // namespace ilmeee::crash
