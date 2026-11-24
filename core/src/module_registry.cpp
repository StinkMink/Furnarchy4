#include "furn/module_registry.hpp"

#include <algorithm>
#include <cstdio>
#include <system_error>
#include <utility>

#include "furn/ini.hpp"
#include "furn/text.hpp"

namespace furn {

namespace {
int hex_val(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}
}  // namespace

std::optional<Uuid> Uuid::parse(std::string_view t) {
  t = text::trim(t);
  if (t.size() >= 2 && t.front() == '{' && t.back() == '}') t = t.substr(1, t.size() - 2);
  Uuid u;
  std::size_t n = 0;
  for (std::size_t i = 0; i < t.size();) {
    if (t[i] == '-') {
      if (i != 8 && i != 13 && i != 18 && i != 23) return std::nullopt;
      ++i;
      continue;
    }
    if (i + 1 >= t.size() || n >= 16) return std::nullopt;
    const int hi = hex_val(t[i]), lo = hex_val(t[i + 1]);
    if (hi < 0 || lo < 0) return std::nullopt;
    u.bytes[n++] = static_cast<std::uint8_t>(hi * 16 + lo);
    i += 2;
  }
  if (n != 16) return std::nullopt;
  return u;
}

std::string Uuid::to_string() const {
  char buf[48];
  std::snprintf(buf, sizeof buf,
                "{%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x}", bytes[0],
                bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6], bytes[7], bytes[8],
                bytes[9], bytes[10], bytes[11], bytes[12], bytes[13], bytes[14], bytes[15]);
  return buf;
}

std::optional<ModuleManifest> ModuleManifest::parse(std::string_view ini_text, std::string_view folder,
                                                    std::string* error) {
  const IniFile ini = IniFile::parse(ini_text);
  auto fail = [&](const char* msg) -> std::optional<ModuleManifest> {
    if (error) *error = std::string(folder) + ": " + msg;
    return std::nullopt;
  };
  ModuleManifest m;
  m.folder = std::string(folder);
  m.name = ini.get_or("name", folder);
  const auto uuid = ini.get("uuid");
  if (!uuid) return fail("missing uuid");
  const auto parsed = Uuid::parse(*uuid);
  if (!parsed) return fail("malformed uuid");
  m.uuid = *parsed;
  const std::string adapter = text::to_lower(ini.get_or("adapter", "native"));
  if (adapter == "native") m.adapter = Adapter::Native;
  else if (adapter == "f2" || adapter == "legacy") m.adapter = Adapter::Legacy2x;
  else return fail("unknown adapter");
  m.dll = ini.get_or("dll", std::string(folder) + ".dll");
  m.thumb = ini.get_or("thumb", "");
  return m;
}

std::size_t ModuleRegistry::discover(const std::filesystem::path& dir, std::vector<std::string>* errors) {
  namespace fs = std::filesystem;
  std::error_code ec;
  std::size_t found = 0;
  for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
    if (!it->is_directory(ec)) continue;
    std::FILE* f = std::fopen((it->path() / "module.ini").string().c_str(), "rb");
    if (!f) continue;
    std::string txt;
    char buf[1024];
    for (std::size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) txt.append(buf, n);
    std::fclose(f);
    std::string err;
    auto m = ModuleManifest::parse(txt, it->path().filename().string(), &err);
    if (!m) {
      if (errors) errors->push_back(err);
      continue;
    }
    m->root = it->path();
    if (add(std::move(*m))) ++found;
    else if (errors) errors->push_back(it->path().filename().string() + ": duplicate module");
  }
  return found;
}

bool ModuleRegistry::add(ModuleManifest m) {
  for (const auto& s : slots_)
    if (s.manifest.uuid == m.uuid || text::iequals(s.manifest.folder, m.folder)) return false;
  manifests_.push_back(m);
  slots_.push_back({std::move(m), nullptr, false});
  return true;
}

ModuleRegistry::Slot* ModuleRegistry::find(std::string_view id) {
  return const_cast<Slot*>(std::as_const(*this).find(id));
}
const ModuleRegistry::Slot* ModuleRegistry::find(std::string_view id) const {
  const auto u = Uuid::parse(id);
  for (const auto& s : slots_)
    if (text::iequals(s.manifest.folder, id) || (u && s.manifest.uuid == *u)) return &s;
  return nullptr;
}

bool ModuleRegistry::enable(std::string_view id, std::string* error) {
  Slot* s = find(id);
  if (!s) {
    if (error) *error = "no such module";
    return false;
  }
  if (s->enabled) return true;
  if (!s->instance) {
    std::string err;
    s->instance = factory_ ? factory_(s->manifest, err) : nullptr;
    if (!s->instance) {
      if (error) *error = err.empty() ? "module failed to load" : err;
      return false;
    }
  }
  s->enabled = true;
  s->instance->on_enable(true);
  return true;
}

bool ModuleRegistry::disable(std::string_view id) {
  Slot* s = find(id);
  if (!s || !s->enabled) return false;
  s->enabled = false;
  s->instance->on_enable(false);
  return true;
}

bool ModuleRegistry::is_enabled(std::string_view id) const {
  const Slot* s = find(id);
  return s && s->enabled;
}

void ModuleRegistry::dispatch_inbound(Line& line) {
  for (auto& s : slots_)
    if (s.enabled) s.instance->on_inbound(line);
}
void ModuleRegistry::dispatch_outbound(Line& line) {
  for (auto& s : slots_)
    if (s.enabled) s.instance->on_outbound(line);
}
bool ModuleRegistry::dispatch_command(const std::vector<std::string>& args) {
  bool handled = false;
  for (auto& s : slots_)
    if (s.enabled) handled |= s.instance->on_command(args);
  return handled;
}
void ModuleRegistry::tick(std::uint32_t ms) {
  for (auto& s : slots_)
    if (s.enabled) s.instance->on_tick(ms);
}
bool ModuleRegistry::dispatch_chatbox(const char* line) {
  bool block = false;
  for (auto& s : slots_)
    if (s.enabled) block |= s.instance->on_chatbox(line);
  return block;
}
void ModuleRegistry::dispatch_player_menu(const char* name) {
  for (auto& s : slots_)
    if (s.enabled) s.instance->on_player_menu(name);
}
void ModuleRegistry::dispatch_menu_command(int id, const char* player) {
  for (auto& s : slots_)
    if (s.enabled) s.instance->on_menu_command(id, player ? player : "");
}
bool ModuleRegistry::configure(std::string_view id) {
  Slot* s = find(id);
  if (!s || !s->enabled) return false;
  s->instance->on_configure();
  return true;
}
void ModuleRegistry::broadcast_player_info() {
  for (auto& s : slots_)
    if (s.enabled) s.instance->on_player_info();
}
void ModuleRegistry::broadcast_connection(bool connected) {
  for (auto& s : slots_)
    if (s.enabled) s.instance->on_connection(connected);
}
void ModuleRegistry::broadcast_logged_in() {
  for (auto& s : slots_)
    if (s.enabled) s.instance->on_logged_in();
}
void ModuleRegistry::fast_tick(std::uint32_t ms) {
  for (auto& s : slots_)
    if (s.enabled) s.instance->on_fast_tick(ms);
}
bool ModuleRegistry::dispatch_key(unsigned vk, bool shift) {
  bool used = false;
  for (auto& s : slots_)
    if (s.enabled) used |= s.instance->on_key(vk, shift);
  return used;
}
std::vector<std::string> ModuleRegistry::enabled_folders() const {
  std::vector<std::string> out;
  for (const auto& s : slots_)
    if (s.enabled) out.push_back(s.manifest.folder);
  return out;
}

}  // namespace furn
