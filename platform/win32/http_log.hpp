#pragma once
// Diagnostics: logs where the client fetches things from over WinHTTP (dream downloads, portraits, ...) and which
// dream/map files it opens. Nothing is changed. Query values that look like secrets, request headers other than a
// short allow-list, and request bodies are never logged.
#include <windows.h>

namespace furn::win {

class HttpLog {
 public:
  /// Hooks the exe's WinHTTP and file-open imports. Returns false if the exe imports none of them.
  static bool install(HMODULE exe);
  /// When on, query values that look like secrets are written to the log instead of "<hidden>". Off by default.
  static void set_log_secrets(bool on);
  static bool log_secrets();
  /// Opt-in: log every request header (including Authorization and Cookie) and response cookies / request bodies.
  static void set_log_headers(bool on);
  static bool log_headers();
  static void set_log_bodies(bool on);
  static bool log_bodies();
};

}  // namespace furn::win
