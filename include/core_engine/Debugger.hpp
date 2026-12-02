#pragma once
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <iostream>
#include <string>
#include <unistd.h>
#include <vector>

// Android also defines __linux__ but has no GTK/libnotify; its player sends
// stdout/stderr to logcat instead (see PlayerMain.cpp).
#if defined(__linux__) && !defined(__ANDROID__)
#include <gtk/gtk.h>
#include <libnotify/notify.h>
#endif
#include "Platform.hpp" // windows.h, outside namespace Debug
#include <cstdint>
using namespace std;

#define TITLE "Ilmeee Engine"
namespace Debug {
enum class LogLevel { INFO, WARNING, CRASH, SUCCESS, ERROR };

// ANSI escape codes untuk colors
static const char *getColorCode(LogLevel level) {
  switch (level) {
  case LogLevel::INFO:
    return "\033[1;34m"; // Blue
  case LogLevel::WARNING:
    return "\033[1;33m"; // Yellow
  case LogLevel::CRASH:
  case LogLevel::ERROR:
    return "\033[1;31m"; // Red
  case LogLevel::SUCCESS:
    return "\033[1;32m"; // Green
  default:
    return "\033[0m"; // Reset
  }
}

static const char *getLevelString(LogLevel level) {
  switch (level) {
  case LogLevel::INFO:
    return "[INFO]";
  case LogLevel::WARNING:
    return "[WARNING]";
  case LogLevel::CRASH:
  case LogLevel::ERROR:
    return "[ERROR]";
  case LogLevel::SUCCESS:
    return "[SUCCESS]";
  default:
    return "[LOG]";
  }
}

// Internal function untuk handle format string
static void LogFormattedWithLocation(const char *format, LogLevel level,
                                     const char *file, int line, va_list args) {
  const char *colorCode = getColorCode(level);
  const char *levelStr = getLevelString(level);
  const char *reset = "\033[0m";

  // Print level dengan warna
  cout << colorCode << levelStr << " ";

  // Format dan print message dengan arguments
  char buffer[1024];
  vsnprintf(buffer, sizeof(buffer), format, args);
  cout << buffer << " (" << file << ":" << line << ")" << reset << endl;
}

// Overload tanpa arguments
static void LogWithLocation(const char *format, LogLevel level,
                            const char *file, int line) {
  const char *colorCode = getColorCode(level);
  const char *levelStr = getLevelString(level);
  const char *reset = "\033[0m";

  cout << colorCode << levelStr << " " << format << " (" << file << ":" << line
       << ")" << reset << endl;
}

static void Log(const string &message, LogLevel level = LogLevel::INFO) {
  const char *colorCode = getColorCode(level);
  const char *levelStr = getLevelString(level);
  const char *reset = "\033[0m";

  cout << colorCode << levelStr << " ";
  cout << message << reset << endl;
}

// Variadic template version untuk mendukung format string dengan arguments
template <typename... Args>
static void Log(const char *format, LogLevel level, Args... args) {
  const char *colorCode = getColorCode(level);
  const char *levelStr = getLevelString(level);
  const char *reset = "\033[0m";

  cout << colorCode << levelStr << " ";

  char buffer[1024];
  if constexpr (sizeof...(args) == 0) {
    snprintf(buffer, sizeof(buffer), "%s", format);
  } else {
    snprintf(buffer, sizeof(buffer), format, args...);
  }
  cout << buffer << reset << endl;
}

// Variadic template untuk format tanpa level (default INFO)
template <typename... Args> static void Log(const char *format, Args... args) {
  Log(format, LogLevel::INFO, args...);
}

template <typename T>
static void LogPointer(const string &name, T handle,
                       LogLevel level = LogLevel::INFO) {
  char buffer[256];
  snprintf(buffer, sizeof(buffer), "%s | Type: %s | Address: %p | Decimal: %llu",
           name.c_str(), typeid(handle).name(), (void *)handle,
           (unsigned long long)(uintptr_t)handle);
  Log(buffer, level);
}

// ============================================
// MACRO DEFINITIONS dengan automatic file/line
// ============================================

// Macro untuk simple string logging
#define DEBUG_LOG(format, ...)                                                 \
  do {                                                                         \
    const char *colorCode = Debug::getColorCode((Debug::LogLevel::INFO));      \
    const char *levelStr = Debug::getLevelString((Debug::LogLevel::INFO));     \
    const char *reset = "\033[0m";                                             \
    cout << colorCode << levelStr << " ";                                      \
    char buffer[1024];                                                         \
    if (string(#__VA_ARGS__).empty()) {                                        \
      snprintf(buffer, sizeof(buffer), "%s", (format));                        \
    } else {                                                                   \
      snprintf(buffer, sizeof(buffer), (format), ##__VA_ARGS__);               \
    }                                                                          \
    cout << buffer << " (" << __FILE__ << ":" << __LINE__ << ")" << reset      \
         << endl;                                                              \
  } while (0)

// Macro untuk format string dengan arguments
#define DEBUG_LOGF(format, level, ...)                                         \
  do {                                                                         \
    const char *colorCode = Debug::getColorCode((level));                      \
    const char *levelStr = Debug::getLevelString((level));                     \
    const char *reset = "\033[0m";                                             \
    cout << colorCode << levelStr << " ";                                      \
    char buffer[1024];                                                         \
    if (string(#__VA_ARGS__).empty()) {                                        \
      snprintf(buffer, sizeof(buffer), "%s", (format));                        \
    } else {                                                                   \
      snprintf(buffer, sizeof(buffer), (format), ##__VA_ARGS__);               \
    }                                                                          \
    cout << buffer << " (" << __FILE__ << ":" << __LINE__ << ")" << reset      \
         << endl;                                                              \
  } while (0)

// Macro untuk pointer logging
#define DEBUG_LOG_POINTER(name, handle, level)                                 \
  do {                                                                         \
    char buffer[256];                                                          \
    snprintf(buffer, sizeof(buffer),                                           \
             "%s | Type: %s | Address: %p | Decimal: %lu", (name),             \
             typeid(handle).name(), (void *)(handle),                          \
             (unsigned long)(handle));                                         \
    Debug::LogWithLocation(buffer, (level), __FILE__, __LINE__);               \
  } while (0)

// Macro untuk error checking (seperti VK_CHECK_RESULT)
#define DEBUG_ASSERT(condition, message, level)                                \
  do {                                                                         \
    if (!(condition)) {                                                        \
      const char *colorCode = Debug::getColorCode((level));                    \
      const char *levelStr = Debug::getLevelString((level));                   \
      const char *reset = "\033[0m";                                           \
      cout << colorCode << levelStr << " ASSERTION FAILED: " << (message)      \
           << " (" << __FILE__ << ":" << __LINE__ << ")" << reset << endl;     \
      assert((condition));                                                     \
    }                                                                          \
  } while (0)

#if defined(__WIN32__) || defined(__WIN64__)

// ============================================
// WINDOW MESSAGE BOX MACROS
// ============================================

static void ShowMsgBoxWithLocation(const wchar_t *title,
                                   const std::wstring &message,
                                   const char *file, int line, UINT type) {
  // Convert filename to wide char
  wchar_t wFile[1024];
  size_t converted = 0;
  mbstowcs_s(&converted, wFile, sizeof(wFile) / sizeof(wchar_t), file,
             _TRUNCATE);

  // Convert line number
  wchar_t wLine[32];
  swprintf_s(wLine, sizeof(wLine) / sizeof(wchar_t), L"%d", line);

  // Combine
  std::wstring fullMessage = message + L"\n\n(" + wFile + L":" + wLine + L")";

  // Show
  MessageBoxW(NULL, fullMessage.c_str(), title, type);
}

// ============================================
// WINDOW MESSAGE BOX MACROS
// ============================================
#define MSGBOX_TITLE L"Ilmeee Engine"
// Info message box (blue icon)
#define MSGBOX_INFO(message)                                                   \
  Debug::ShowMsgBoxWithLocation(MSGBOX_TITLE, (std::wstring)(message),         \
                                __FILE__, __LINE__,                            \
                                MB_OK | MB_ICONINFORMATION)

// Success message box (green checkmark)
#define MSGBOX_SUCCESS(message)                                                \
  Debug::ShowMsgBoxWithLocation(MSGBOX_TITLE, (std::wstring)(message),         \
                                __FILE__, __LINE__,                            \
                                MB_OK | MB_ICONINFORMATION)

// Warning message box (yellow exclamation)
#define MSGBOX_WARNING(message)                                                \
  Debug::ShowMsgBoxWithLocation(MSGBOX_TITLE, (std::wstring)(message),         \
                                __FILE__, __LINE__, MB_OK | MB_ICONWARNING)

// Error/Crash message box (red X)
#define MSGBOX_ERROR(message)                                                  \
  Debug::ShowMsgBoxWithLocation(MSGBOX_TITLE, (std::wstring)(message),         \
                                __FILE__, __LINE__, MB_OK | MB_ICONERROR)

// Crash message box with abort option
#define MSGBOX_CRASH(message)                                                  \
  do {                                                                         \
    Debug::ShowMsgBoxWithLocation(MSGBOX_TITLE, (std::wstring)(message),       \
                                  __FILE__, __LINE__,                          \
                                  MB_ABORTRETRYIGNORE | MB_ICONERROR);         \
    abort();                                                                   \
  } while (0)

// Format message box with printf-style formatting
#define MSGBOX_INFOF(title, format, ...)                                       \
  do {                                                                         \
    wchar_t buffer[1024];                                                      \
    swprintf_s(buffer, sizeof(buffer) / sizeof(wchar_t), (format),             \
               ##__VA_ARGS__);                                                 \
    MessageBoxW(NULL, buffer, (title), MB_OK | MB_ICONINFORMATION);            \
  } while (0)

#define MSGBOX_WARNINGF(title, format, ...)                                    \
  do {                                                                         \
    wchar_t buffer[1024];                                                      \
    swprintf_s(buffer, sizeof(buffer) / sizeof(wchar_t), (format),             \
               ##__VA_ARGS__);                                                 \
    MessageBoxW(NULL, buffer, (title), MB_OK | MB_ICONWARNING);                \
  } while (0)

#define MSGBOX_ERRORF(title, format, ...)                                      \
  do {                                                                         \
    wchar_t buffer[1024];                                                      \
    swprintf_s(buffer, sizeof(buffer) / sizeof(wchar_t), (format),             \
               ##__VA_ARGS__);                                                 \
    MessageBoxW(NULL, buffer, (title), MB_OK | MB_ICONERROR);                  \
  } while (0)

// ANSI string version (converts to wide string automatically)
#define MSGBOX_INFO_A(title, message)                                          \
  do {                                                                         \
    MessageBoxA(NULL, (message), (title), MB_OK | MB_ICONINFORMATION);         \
  } while (0)

#define MSGBOX_SUCCESS_A(title, message)                                       \
  do {                                                                         \
    MessageBoxA(NULL, (message), (title), MB_OK | MB_ICONINFORMATION);         \
  } while (0)

#define MSGBOX_WARNING_A(title, message)                                       \
  do {                                                                         \
    MessageBoxA(NULL, (message), (title), MB_OK | MB_ICONWARNING);             \
  } while (0)

#define MSGBOX_ERROR_A(title, message)                                         \
  do {                                                                         \
    MessageBoxA(NULL, (message), (title), MB_OK | MB_ICONERROR);               \
  } while (0)

#endif

// GTK message boxes: desktop Linux only, the one platform that includes
// <gtk/gtk.h> above. macOS/Windows/Android use SDL_ShowMessageBox or the
// editor's ImGui toasts instead.
#if defined(__linux__) && !defined(__ANDROID__)
// Helper macros for stringification
#define _MSGBOX_STRINGIFY(x) #x
#define _MSGBOX_TOSTRING(x) _MSGBOX_STRINGIFY(x)

// Show a GTK message box for debugging
// Usage: Debug::ShowBox(GTK_WINDOW(parent_widget), "Your message");
//        Debug::ShowBox(nullptr, "Message without parent");
static void ShowBox(GtkWindow *parent, const char *message,
                    GtkMessageType type = GTK_MESSAGE_INFO) {
  GtkWidget *dialog =
      gtk_message_dialog_new(parent, GTK_DIALOG_DESTROY_WITH_PARENT, type,
                             GTK_BUTTONS_CLOSE, "%s", message);
  gtk_window_set_title(GTK_WINDOW(dialog), TITLE);
  gtk_dialog_run(GTK_DIALOG(dialog));
  gtk_widget_destroy(dialog);
}

// Overload for std::string
static void ShowBox(GtkWindow *parent, const string &message,
                    GtkMessageType type = GTK_MESSAGE_INFO) {
  ShowBox(parent, message.c_str(), type);
}

// Auto-close timeout callback for GTK dialogs
static gboolean _msgbox_auto_close(gpointer data) {
  GtkWidget *dialog = GTK_WIDGET(data);
  gtk_dialog_response(GTK_DIALOG(dialog), GTK_RESPONSE_CLOSE);
  return FALSE; // Don't repeat
}

// Auto-close timeout in milliseconds (2 seconds)
#define MSGBOX_AUTO_CLOSE_MS 5000

static void _msgbox_pump_events() {
  while (gtk_events_pending()) {
    gtk_main_iteration();
  }
}

#define MSGBOX_INFO(parent, message)                                           \
  do {                                                                         \
    if (!gtk_init_check(NULL, NULL))                                           \
      break;                                                                   \
    GtkWidget *dialog;                                                         \
    char _msgbox_buf[2048];                                                    \
    snprintf(_msgbox_buf, sizeof(_msgbox_buf), "%s\n\n[%s:%d]", (message),     \
             __FILE__, __LINE__);                                              \
    dialog = gtk_message_dialog_new(                                           \
        (parent ? GTK_WINDOW(parent) : NULL), GTK_DIALOG_DESTROY_WITH_PARENT,  \
        GTK_MESSAGE_INFO, GTK_BUTTONS_CLOSE, "%s", _msgbox_buf);               \
    if (dialog) {                                                              \
      gtk_window_set_title(GTK_WINDOW(dialog), TITLE);                         \
      guint timeout_id = g_timeout_add(MSGBOX_AUTO_CLOSE_MS,                   \
                                       Debug::_msgbox_auto_close, dialog);     \
      gtk_dialog_run(GTK_DIALOG(dialog));                                      \
      g_source_remove(timeout_id);                                             \
      gtk_widget_destroy(dialog);                                              \
      Debug::_msgbox_pump_events();                                            \
    }                                                                          \
  } while (0)

#define MSGBOX_INFOF(parent, format, ...)                                      \
  do {                                                                         \
    if (!gtk_init_check(NULL, NULL))                                           \
      break;                                                                   \
    GtkWidget *dialog;                                                         \
    char _msgbox_msg[1024];                                                    \
    char _msgbox_buf[2048];                                                    \
    snprintf(_msgbox_msg, sizeof(_msgbox_msg), format, ##__VA_ARGS__);         \
    snprintf(_msgbox_buf, sizeof(_msgbox_buf), "%s\n\n[%s:%d]", _msgbox_msg,   \
             __FILE__, __LINE__);                                              \
    dialog = gtk_message_dialog_new(                                           \
        (parent ? GTK_WINDOW(parent) : NULL), GTK_DIALOG_DESTROY_WITH_PARENT,  \
        GTK_MESSAGE_INFO, GTK_BUTTONS_CLOSE, "%s", _msgbox_buf);               \
    if (dialog) {                                                              \
      gtk_window_set_title(GTK_WINDOW(dialog), TITLE);                         \
      guint timeout_id = g_timeout_add(MSGBOX_AUTO_CLOSE_MS,                   \
                                       Debug::_msgbox_auto_close, dialog);     \
      gtk_dialog_run(GTK_DIALOG(dialog));                                      \
      g_source_remove(timeout_id);                                             \
      gtk_widget_destroy(dialog);                                              \
      Debug::_msgbox_pump_events();                                            \
    }                                                                          \
  } while (0)

#define MSGBOX_ERRORF(parent, format, ...)                                     \
  do {                                                                         \
    if (!gtk_init_check(NULL, NULL))                                           \
      break;                                                                   \
    GtkWidget *dialog;                                                         \
    char _msgbox_msg[1024];                                                    \
    char _msgbox_buf[2048];                                                    \
    snprintf(_msgbox_msg, sizeof(_msgbox_msg), format, ##__VA_ARGS__);         \
    snprintf(_msgbox_buf, sizeof(_msgbox_buf), "%s\n\n[%s:%d]", _msgbox_msg,   \
             __FILE__, __LINE__);                                              \
    dialog = gtk_message_dialog_new(                                           \
        (parent ? GTK_WINDOW(parent) : NULL), GTK_DIALOG_DESTROY_WITH_PARENT,  \
        GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "%s", _msgbox_buf);              \
    if (dialog) {                                                              \
      gtk_window_set_title(GTK_WINDOW(dialog), TITLE);                         \
      guint timeout_id = g_timeout_add(MSGBOX_AUTO_CLOSE_MS,                   \
                                       Debug::_msgbox_auto_close, dialog);     \
      gtk_dialog_run(GTK_DIALOG(dialog));                                      \
      g_source_remove(timeout_id);                                             \
      gtk_widget_destroy(dialog);                                              \
      Debug::_msgbox_pump_events();                                            \
    }                                                                          \
  } while (0)

#define MSGBOX_WARNINGF(parent, format, ...)                                   \
  do {                                                                         \
    if (!gtk_init_check(NULL, NULL))                                           \
      break;                                                                   \
    GtkWidget *dialog;                                                         \
    char _msgbox_msg[1024];                                                    \
    char _msgbox_buf[2048];                                                    \
    snprintf(_msgbox_msg, sizeof(_msgbox_msg), format, ##__VA_ARGS__);         \
    snprintf(_msgbox_buf, sizeof(_msgbox_buf), "%s\n\n[%s:%d]", _msgbox_msg,   \
             __FILE__, __LINE__);                                              \
    dialog = gtk_message_dialog_new(                                           \
        (parent ? GTK_WINDOW(parent) : NULL), GTK_DIALOG_DESTROY_WITH_PARENT,  \
        GTK_MESSAGE_WARNING, GTK_BUTTONS_CLOSE, "%s", _msgbox_buf);            \
    if (dialog) {                                                              \
      gtk_window_set_title(GTK_WINDOW(dialog), TITLE);                         \
      guint timeout_id = g_timeout_add(MSGBOX_AUTO_CLOSE_MS,                   \
                                       Debug::_msgbox_auto_close, dialog);     \
      gtk_dialog_run(GTK_DIALOG(dialog));                                      \
      g_source_remove(timeout_id);                                             \
      gtk_widget_destroy(dialog);                                              \
      Debug::_msgbox_pump_events();                                            \
    }                                                                          \
  } while (0)
#endif

// With Native Notification
#define NOTIF_INFO(title, message)                                             \
  do {                                                                         \
    if (!notify_init("Ilmeee Engine"))                                         \
      break;                                                                   \
    NotifyNotification *notif = notify_notification_new(title, message, NULL); \
    notify_notification_show(notif, NULL);                                     \
    g_object_unref(notif);                                                     \
  } while (0)
#define NOTIF_WARNING(title, message)                                          \
  do {                                                                         \
    if (!notify_init("Ilmeee Engine"))                                         \
      break;                                                                   \
    NotifyNotification *notif = notify_notification_new(title, message, NULL); \
    notify_notification_show(notif, NULL);                                     \
    g_object_unref(notif);                                                     \
  } while (0)
#define NOTIF_ERROR(title, message)                                            \
  do {                                                                         \
    if (!notify_init("Ilmeee Engine"))                                         \
      break;                                                                   \
    NotifyNotification *notif = notify_notification_new(title, message, NULL); \
    notify_notification_show(notif, NULL);                                     \
    g_object_unref(notif);                                                     \
  } while (0)
#define NOTIF_SUCCESS(title, message)                                          \
  do {                                                                         \
    if (!notify_init("Ilmeee Engine"))                                         \
      break;                                                                   \
    NotifyNotification *notif = notify_notification_new(title, message, NULL); \
    notify_notification_show(notif, NULL);                                     \
    g_object_unref(notif);                                                     \
  } while (0)
#define NOTIF_LOG(title, message)                                              \
  do {                                                                         \
    if (!notify_init("Ilmeee Engine"))                                         \
      break;                                                                   \
    NotifyNotification *notif = notify_notification_new(title, message, NULL); \
    notify_notification_show(notif, NULL);                                     \
    g_object_unref(notif);                                                     \
  } while (0)
#define NOTIF_LOGF(title, format, ...)                                         \
  do {                                                                         \
    if (!notify_init("Ilmeee Engine"))                                         \
      break;                                                                   \
    char _notif_msg[1024];                                                     \
    if (string(#__VA_ARGS__).empty()) {                                        \
      snprintf(_notif_msg, sizeof(_notif_msg), "%s", (format));                \
    } else {                                                                   \
      snprintf(_notif_msg, sizeof(_notif_msg), (format), ##__VA_ARGS__);       \
    }                                                                          \
    NotifyNotification *notif =                                                \
        notify_notification_new(title, _notif_msg, NULL);                      \
    notify_notification_show(notif, NULL);                                     \
    g_object_unref(notif);                                                     \
  } while (0)
#define NOTIF_LOG_POINTER(title, handle, level)                                \
  do {                                                                         \
    if (!notify_init("Ilmeee Engine"))                                         \
      break;                                                                   \
    char _notif_msg[256];                                                      \
    snprintf(_notif_msg, sizeof(_notif_msg),                                   \
             "%s | Type: %s | Address: %p | Decimal: %lu", title,              \
             typeid(handle).name(), (void *)handle, (unsigned long)handle);    \
    NotifyNotification *notif =                                                \
        notify_notification_new(title, _notif_msg, NULL);                      \
    notify_notification_show(notif, NULL);                                     \
    g_object_unref(notif);                                                     \
  } while (0)
#define NOTIF_LOG_WITH_LOCATION(title, format, level, file, line, ...)         \
  do {                                                                         \
    if (!notify_init("Ilmeee Engine"))                                         \
      break;                                                                   \
    char _notif_msg[1024];                                                     \
    if (string(#__VA_ARGS__).empty()) {                                        \
      snprintf(_notif_msg, sizeof(_notif_msg), "%s", (format));                \
    } else {                                                                   \
      snprintf(_notif_msg, sizeof(_notif_msg), (format), ##__VA_ARGS__);       \
    }                                                                          \
    NotifyNotification *notif =                                                \
        notify_notification_new(title, _notif_msg, NULL);                      \
    notify_notification_show(notif, NULL);                                     \
    g_object_unref(notif);                                                     \
  } while (0)
#define NOTIF_LOG_WITH_LOCATIONF(title, format, level, file, line, ...)        \
  do {                                                                         \
    if (!notify_init("Ilmeee Engine"))                                         \
      break;                                                                   \
    char _notif_msg[1024];                                                     \
    if (string(#__VA_ARGS__).empty()) {                                        \
      snprintf(_notif_msg, sizeof(_notif_msg), "%s", (format));                \
    } else {                                                                   \
      snprintf(_notif_msg, sizeof(_notif_msg), (format), ##__VA_ARGS__);       \
    }                                                                          \
    NotifyNotification *notif =                                                \
        notify_notification_new(title, _notif_msg, NULL);                      \
    notify_notification_show(notif, NULL);                                     \
    g_object_unref(notif);                                                     \
  } while (0)
#define NOTIF_LOG_WITH_LOCATIONF_WITH_ARGS(title, format, level, file, line,   \
                                           ...)                                \
  do {                                                                         \
    if (!notify_init("Ilmeee Engine"))                                         \
      break;                                                                   \
    char _notif_msg[1024];                                                     \
    if (string(#__VA_ARGS__).empty()) {                                        \
      snprintf(_notif_msg, sizeof(_notif_msg), "%s", (format));                \
    } else {                                                                   \
      snprintf(_notif_msg, sizeof(_notif_msg), (format), ##__VA_ARGS__);       \
    }                                                                          \
    NotifyNotification *notif =                                                \
        notify_notification_new(title, _notif_msg, NULL);                      \
    notify_notification_show(notif, NULL);                                     \
    g_object_unref(notif);                                                     \
  } while (0)
#define NOTIF_LOG_WITH_LOCATIONF_WITH_ARGS_WITH_LOCATION(title, format, level, \
                                                         file, line, ...)      \
  do {                                                                         \
    if (!notify_init("Ilmeee Engine"))                                         \
      break;                                                                   \
    char _notif_msg[1024];                                                     \
    if (string(#__VA_ARGS__).empty()) {                                        \
      snprintf(_notif_msg, sizeof(_notif_msg), "%s", (format));                \
    } else {                                                                   \
      snprintf(_notif_msg, sizeof(_notif_msg), (format), ##__VA_ARGS__);       \
    }                                                                          \
    NotifyNotification *notif =                                                \
        notify_notification_new(title, _notif_msg, NULL);                      \
    notify_notification_show(notif, NULL);                                     \
  } while (0)

inline bool g_DebugMode = false;

// Interactive Debug Overlay ("Inspect Mode") — see InspectMode.hpp.
// Enabled at launch by --debug, runtime-toggled with F2. Lives here so
// non-UI translation units can read/set it without dragging ImGui in.
inline bool g_InspectModeActive = false;

struct DebugLabel {
  std::string message;
  std::string file;
  int line;
  double timestamp;
};

inline std::vector<DebugLabel> &GetDebugLabels() {
  static std::vector<DebugLabel> labels;
  return labels;
}

inline double GetTimeSeconds() {
  auto now = std::chrono::steady_clock::now();
  auto duration = now.time_since_epoch();
  return std::chrono::duration<double>(duration).count();
}

inline void AddDebugLabel(const std::string &msg, const char *file, int line) {
  auto &labels = GetDebugLabels();
  double now = GetTimeSeconds();
  for (auto &l : labels) {
    if (l.file == file && l.line == line) {
      l.message = msg;
      l.timestamp = now;
      return;
    }
  }
  labels.push_back({msg, file, line, now});
}

#define DEBUG_LABEL(msg)                                                       \
  do {                                                                         \
    if (Debug::g_DebugMode) {                                                  \
      Debug::AddDebugLabel((msg), __FILE__, __LINE__);                         \
    }                                                                          \
  } while (0)

} // namespace Debug
