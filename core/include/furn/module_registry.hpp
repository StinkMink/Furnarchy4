#pragma once
// Module discovery, manifests and lifecycle. A module lives in <modules_dir>/<folder>/ with a
// `module.ini` manifest:
//
//   name=AFK            adapter=native     (native = Furnarchy 4 C ABI, f2 = legacy f2_* DLL)
//   uuid={xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx}
//   dll=afk.dll         (optional; defaults to <folder>.dll)
//   thumb=thumb.bmp
//
// The registry is portable: actual DLL loading is done by a ModuleFactory supplied by the
// platform layer, which keeps this logic unit-testable.
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "furn/pipeline.hpp"

namespace furn {

struct Uuid {
  std::array<std::uint8_t, 16> bytes{};
  [[nodiscard]] static std::optional<Uuid> parse(std::string_view text);  ///< With or without braces.
  [[nodiscard]] std::string to_string() const;                            ///< Lower-case, braced.
  friend bool operator==(const Uuid&, const Uuid&) = default;
};

enum class Adapter { Native, Legacy2x };

struct ModuleManifest {
  std::string folder;     ///< Directory name.
  std::string name;
  Uuid uuid;
  Adapter adapter = Adapter::Native;
  std::string dll;        ///< File name inside the folder.
  std::string thumb;
  std::filesystem::path root;
  /// Returns nullopt if the manifest is unusable; `error` explains why.
  [[nodiscard]] static std::optional<ModuleManifest> parse(std::string_view ini_text,
                                                           std::string_view folder,
                                                           std::string* error = nullptr);
};

/// A loaded module as seen by the core. Implemented by the platform layer (and by fakes in tests).
class ModuleInstance {
 public:
  virtual ~ModuleInstance() = default;
  virtual void on_enable(bool enabled) = 0;
  virtual void on_inbound(Line& line) = 0;
  virtual void on_outbound(Line& line) = 0;
  virtual bool on_command(const std::vector<std::string>& args) = 0;
  virtual void on_tick(std::uint32_t ms) = 0;
  /// A line is about to enter the chat box; return true to block it.
  virtual bool on_chatbox(const char* /*line*/) { return false; }
  virtual void on_player_menu(const char* /*name*/) {}
  virtual void on_configure() {}
  virtual void on_player_info() {}
  virtual void on_connection(bool /*connected*/) {}
  virtual void on_logged_in() {}
  virtual void on_fast_tick(std::uint32_t /*ms*/) {}
  virtual bool on_key(unsigned /*vk*/, bool /*shift*/) { return false; }
  virtual void on_menu_command(int /*id*/, const char* /*player*/) {}
};

using ModuleFactory = std::function<std::unique_ptr<ModuleInstance>(const ModuleManifest&, std::string& error)>;

class ModuleRegistry {
 public:
  explicit ModuleRegistry(ModuleFactory factory) : factory_(std::move(factory)) {}

  /// Scans `dir` for subfolders with a valid module.ini. Returns the number of manifests found.
  std::size_t discover(const std::filesystem::path& dir, std::vector<std::string>* errors = nullptr);
  /// Adds a manifest directly (used by tests and built-in modules).
  bool add(ModuleManifest m);

  /// Loads (if needed) and enables a module by folder name or uuid string. Returns false and fills
  /// `error` on failure.
  bool enable(std::string_view id, std::string* error = nullptr);
  bool disable(std::string_view id);
  [[nodiscard]] bool is_enabled(std::string_view id) const;

  [[nodiscard]] const std::vector<ModuleManifest>& manifests() const noexcept { return manifests_; }

  /// Fan-out used by the Modules pipeline stage.
  void dispatch_inbound(Line& line);
  void dispatch_outbound(Line& line);
  bool dispatch_command(const std::vector<std::string>& args);
  void tick(std::uint32_t ms);
  /// True if any enabled module blocks the line.
  bool dispatch_chatbox(const char* line);
  void dispatch_player_menu(const char* name);
  void dispatch_menu_command(int id, const char* player);
  bool configure(std::string_view id);   ///< false if not found/enabled
  void broadcast_player_info();
  void broadcast_connection(bool connected);
  void broadcast_logged_in();
  void fast_tick(std::uint32_t ms);
  /// True if any enabled module handled the key.
  bool dispatch_key(unsigned vk, bool shift);

  /// Names of enabled modules, to persist between sessions.
  [[nodiscard]] std::vector<std::string> enabled_folders() const;

 private:
  struct Slot {
    ModuleManifest manifest;
    std::unique_ptr<ModuleInstance> instance;
    bool enabled = false;
  };
  Slot* find(std::string_view id);
  const Slot* find(std::string_view id) const;

  ModuleFactory factory_;
  std::vector<ModuleManifest> manifests_;
  std::vector<Slot> slots_;
};

}  // namespace furn
