#pragma once
// Director: pure logic. Reads the Scripts module's state file and Director form (.dfrm) files.
// .dfrm = an INI file: [Main] Desc=..., 0=name, 1=name ...; [C<name>] Type=LABEL|BUTTON|EDIT|DROPLIST, Caption, Location=top,left,height,width,
// Command, Hint, Special=CENTER. Commands may use %N% for the text of control N.
#include <algorithm>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "furn/text.hpp"

namespace director {

struct Listing {
  struct Avail { std::string name; bool autorun = false; };
  struct Running { int id = 0; std::string name; };
  std::vector<Avail> available;
  std::vector<Running> running;
};

[[nodiscard]] inline Listing parse_state(std::string_view text) {
  Listing l;
  std::size_t from = 0;
  while (from < text.size()) {
    auto nl = text.find('\n', from);
    if (nl == std::string_view::npos) nl = text.size();
    std::string line(text.substr(from, nl - from));
    from = nl + 1;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.size() < 3 || line[1] != '|') continue;
    const auto p2 = line.find('|', 2);
    if (line[0] == 'A') {
      Listing::Avail a;
      a.name = line.substr(2, p2 == std::string::npos ? std::string::npos : p2 - 2);
      a.autorun = p2 != std::string::npos && p2 + 1 < line.size() && line[p2 + 1] == '1';
      l.available.push_back(a);
    } else if (line[0] == 'R' && p2 != std::string::npos) {
      Listing::Running r;
      r.id = std::atoi(line.substr(2, p2 - 2).c_str());
      r.name = line.substr(p2 + 1);
      l.running.push_back(r);
    }
  }
  return l;
}

struct Control {
  enum class Type { Label, Button, Edit, DropList, Unknown } type = Type::Unknown;
  std::string name, caption, command, hint;
  int top = 0, left = 0, height = 20, width = 100;
  bool center = false;
  [[nodiscard]] std::vector<std::string> captions() const { return split_commas(caption); }
  [[nodiscard]] std::vector<std::string> commands() const { return split_commas(command); }
  static std::vector<std::string> split_commas(const std::string& s) {
    std::vector<std::string> v;
    std::size_t from = 0;
    while (true) {
      const auto c = s.find(',', from);
      v.push_back(s.substr(from, c == std::string::npos ? std::string::npos : c - from));
      if (c == std::string::npos) break;
      from = c + 1;
    }
    return v;
  }
};
struct Form {
  std::string desc;
  std::vector<Control> controls;  ///< in Main order (index = N in %N%)
  [[nodiscard]] bool empty() const { return controls.empty(); }
  [[nodiscard]] int width() const { int w = 0; for (auto& c : controls) w = std::max(w, c.left + c.width); return w + 20; }
  [[nodiscard]] int height() const { int h = 0; for (auto& c : controls) h = std::max(h, c.top + c.height); return h + 20; }
};

namespace detail {
using Ini = std::map<std::string, std::map<std::string, std::string>>;  // lower-case section -> lower-case key -> value
inline Ini parse_ini(std::string_view text) {
  Ini ini;
  std::string sec;
  std::size_t from = 0;
  while (from < text.size()) {
    auto nl = text.find('\n', from);
    if (nl == std::string_view::npos) nl = text.size();
    std::string line(furn::text::trim(text.substr(from, nl - from)));
    from = nl + 1;
    if (line.empty() || line[0] == ';' || line[0] == '#') continue;
    if (line.front() == '[' && line.back() == ']') { sec = furn::text::to_lower(line.substr(1, line.size() - 2)); continue; }
    const auto eq = line.find('=');
    if (eq == std::string::npos) continue;
    ini[sec][furn::text::to_lower(std::string(furn::text::trim(std::string_view(line).substr(0, eq))))] = std::string(furn::text::trim(std::string_view(line).substr(eq + 1)));
  }
  return ini;
}
inline std::string unescape_desc(std::string s) {
  std::string o;
  for (std::size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\\' && i + 1 < s.size() && s[i + 1] == 'n') { o += '\n'; ++i; } else o += s[i];
  }
  return o;
}
}  // namespace detail

[[nodiscard]] inline Form parse_form(std::string_view text) {
  const auto ini = detail::parse_ini(text);
  Form f;
  const auto main = ini.find("main");
  if (main == ini.end()) return f;
  if (const auto d = main->second.find("desc"); d != main->second.end()) f.desc = detail::unescape_desc(d->second);
  for (int i = 0; i < 256; ++i) {
    const auto it = main->second.find(std::to_string(i));
    if (it == main->second.end()) break;
    Control c;
    c.name = it->second;
    const auto sec = ini.find("c" + furn::text::to_lower(c.name));
    if (sec != ini.end()) {
      const auto& k = sec->second;
      const auto get = [&](const char* key) -> std::string { const auto v = k.find(key); return v == k.end() ? std::string() : v->second; };
      const auto t = furn::text::to_lower(get("type"));
      c.type = t == "label" ? Control::Type::Label : t == "button" ? Control::Type::Button : t == "edit" ? Control::Type::Edit : t == "droplist" ? Control::Type::DropList : Control::Type::Unknown;
      c.caption = get("caption");
      c.command = get("command");
      c.hint = get("hint");
      c.center = furn::text::to_lower(get("special")) == "center";
      int a = 0, b = 0, h = 0, w = 0;
      if (std::sscanf(get("location").c_str(), "%d,%d,%d,%d", &a, &b, &h, &w) == 4) { c.top = a; c.left = b; c.height = std::max(h, 8); c.width = std::max(w, 8); }
    }
    f.controls.push_back(c);
  }
  return f;
}

/// Replaces %N% with values[N] (unknown N stays empty).
[[nodiscard]] inline std::string substitute(std::string_view cmd, const std::vector<std::string>& values) {
  std::string out;
  for (std::size_t i = 0; i < cmd.size(); ++i) {
    if (cmd[i] == '%') {
      const auto end = cmd.find('%', i + 1);
      if (end != std::string_view::npos && end > i + 1) {
        const auto num = cmd.substr(i + 1, end - i - 1);
        if (std::all_of(num.begin(), num.end(), [](char c) { return c >= '0' && c <= '9'; })) {
          const auto n = static_cast<std::size_t>(std::atoi(std::string(num).c_str()));
          if (n < values.size()) out += values[n];
          i = end;
          continue;
        }
      }
    }
    out += cmd[i];
  }
  return out;
}

}  // namespace director
