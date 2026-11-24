#include "furn/ini.hpp"

#include <charconv>
#include <fstream>
#include <iterator>

#include "furn/text.hpp"

namespace furn {

std::string IniFile::make_key(std::string_view section, std::string_view key) {
  std::string k = text::to_lower(section);
  k.push_back('\x1f');
  k += text::to_lower(key);
  return k;
}

IniFile IniFile::parse(std::string_view text_in) {
  IniFile ini;
  std::string section;
  std::size_t pos = 0;
  while (pos <= text_in.size()) {
    std::size_t eol = text_in.find('\n', pos);
    if (eol == std::string_view::npos) eol = text_in.size();
    std::string_view line = text::trim(text_in.substr(pos, eol - pos));
    pos = eol + 1;

    if (line.empty() || line.front() == '#' || line.front() == ';') continue;
    if (line.front() == '[') {
      const auto close = line.find(']');
      if (close != std::string_view::npos) section = text::to_lower(line.substr(1, close - 1));
      continue;
    }
    const auto eq = line.find('=');
    if (eq == std::string_view::npos) continue;
    std::string_view key = text::trim(line.substr(0, eq));
    std::string_view value = text::trim(line.substr(eq + 1));
    if (key.empty()) continue;
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
      value = value.substr(1, value.size() - 2);
    ini.values_[make_key(section, key)] = std::string(value);
  }
  return ini;
}

std::optional<IniFile> IniFile::load(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return std::nullopt;
  const std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  return parse(content);
}

std::optional<std::string> IniFile::get(std::string_view key, std::string_view section) const {
  const auto it = values_.find(make_key(section, key));
  if (it == values_.end()) return std::nullopt;
  return it->second;
}

std::string IniFile::get_or(std::string_view key, std::string_view fallback,
                            std::string_view section) const {
  auto v = get(key, section);
  return v ? *v : std::string(fallback);
}

std::optional<std::uint32_t> IniFile::get_hex(std::string_view key, std::string_view section) const {
  const auto v = get(key, section);
  if (!v) return std::nullopt;
  std::string_view s = *v;
  if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s.remove_prefix(2);
  std::uint32_t out = 0;
  const auto r = std::from_chars(s.data(), s.data() + s.size(), out, 16);
  if (r.ec != std::errc{} || r.ptr != s.data() + s.size()) return std::nullopt;
  return out;
}

std::optional<long> IniFile::get_int(std::string_view key, std::string_view section) const {
  const auto v = get(key, section);
  if (!v) return std::nullopt;
  long out = 0;
  const auto r = std::from_chars(v->data(), v->data() + v->size(), out, 10);
  if (r.ec != std::errc{} || r.ptr != v->data() + v->size()) return std::nullopt;
  return out;
}

std::optional<bool> IniFile::get_bool(std::string_view key, std::string_view section) const {
  const auto v = get(key, section);
  if (!v) return std::nullopt;
  if (text::iequals(*v, "1") || text::iequals(*v, "true") || text::iequals(*v, "yes") ||
      text::iequals(*v, "on"))
    return true;
  if (text::iequals(*v, "0") || text::iequals(*v, "false") || text::iequals(*v, "no") ||
      text::iequals(*v, "off"))
    return false;
  return std::nullopt;
}

}  // namespace furn
