#include "furn/character.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <system_error>

namespace furn::character {
namespace fs = std::filesystem;

namespace {
std::string lower(std::string_view s) {
  std::string o(s);
  for (auto& c : o) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return o;
}
std::string trim_cr(std::string s) {
  while (!s.empty() && (s.back() == '\r' || s.back() == '\n')) s.pop_back();
  return s;
}
std::string norm_name(std::string_view s) {
  std::string o = lower(s);
  for (auto& c : o) if (c == ' ') c = '|';
  return o;
}
constexpr const char* kV027Keys[] = {"AutoResponse", "AutoResponseMessage", "AFKTime", "AFKMessage", "AFKDescription", "AFKPortrait", "DefaultPortrait", "AFKDisconnectTime"};
}  // namespace

std::string Character::display_name() const {
  std::string s = name;
  for (auto& c : s) if (c == '|') c = ' ';
  return s;
}
std::string Character::extra_get(std::string_view key) const {
  for (const auto& [k, v] : extra) if (lower(k) == lower(key)) return v;
  return {};
}
void Character::extra_set(std::string_view key, std::string_view value) {
  for (auto& [k, v] : extra) if (lower(k) == lower(key)) { v = std::string(value); return; }
  extra.emplace_back(std::string(key), std::string(value));
}

bool is_character_header(std::string_view line) {
  while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.remove_suffix(1);
  return line == "V1.6 character" || line == "V2.0 character" || line == "V3.0 character";
}

std::optional<Character> parse(std::string_view text) {
  std::istringstream in{std::string(text)};
  std::string line;
  if (!std::getline(in, line) || !is_character_header(line)) return std::nullopt;
  Character c;
  c.header = trim_cr(line);
  while (std::getline(in, line)) {
    line = trim_cr(line);
    const auto eq = line.find('=');
    if (eq == std::string::npos || eq == 0) continue;
    std::string key = line.substr(0, eq);
    const auto b = key.find_first_not_of(" \t");
    if (b == std::string::npos) continue;
    key = key.substr(b);
    const std::string value = line.substr(eq + 1);
    if (key == "Name") c.name = value;
    else if (key == "Password") c.password = value;
    else if (key == "Desc") c.desc = value;
    else if (key == "Colors") c.colors = value;
    else if (key == "Logins") c.logins = std::strtol(value.c_str(), nullptr, 10);
    else if (key == "LastLogin") c.last_login = std::strtol(value.c_str(), nullptr, 10);
    else c.extra.emplace_back(key, value);
  }
  c.colors = normalize_colors(c.colors);
  return c;
}

std::string serialize(const Character& c) {
  std::string s = "V3.0 character\n";
  s += "Colors=" + c.colors + "\n";
  s += "Name=" + c.name + "\n";
  s += "Password=" + c.password + "\n";
  s += "Desc=" + c.desc + "\n";
  s += "Logins=" + std::to_string(c.logins) + "\n";
  for (const auto& [k, v] : c.extra) s += k + "=" + v + "\n";
  if (c.last_login) s += "LastLogin=" + std::to_string(c.last_login) + "\n";
  return s;
}

std::optional<Character> load(const fs::path& file) {
  std::ifstream f(file, std::ios::binary);
  if (!f) return std::nullopt;
  std::ostringstream ss;
  ss << f.rdbuf();
  auto c = parse(ss.str());
  if (c) c->file = file;
  return c;
}

bool save(const Character& c, std::string* error) {
  std::error_code ec;
  if (c.file.has_parent_path()) fs::create_directories(c.file.parent_path(), ec);
  std::ofstream f(c.file, std::ios::binary | std::ios::trunc);
  if (!f) { if (error) *error = "could not write " + c.file.string(); return false; }
  f << serialize(c);
  return static_cast<bool>(f);
}

std::vector<Character> scan(const std::vector<fs::path>& folders) {
  std::vector<Character> out;
  for (const auto& dir : folders) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) continue;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
      if (!e.is_regular_file(ec)) continue;
      if (lower(e.path().extension().string()) != ".ini") continue;
      if (auto c = load(e.path())) out.push_back(std::move(*c));
    }
  }
  std::sort(out.begin(), out.end(), [](const Character& a, const Character& b) {
    const auto x = lower(a.display_name()), y = lower(b.display_name());
    return x != y ? x < y : a.file < b.file;
  });
  return out;
}

Character blank(const fs::path& file) {
  Character c;
  c.file = file;
  c.colors = make_colors({0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
  for (const char* k : kV027Keys) c.extra.emplace_back(k, "");
  return c;
}

std::string normalize_colors(std::string_view colors) {
  if (colors.empty()) return {};
  const char f = colors[0];
  if (f != 't' && f != 'u' && f != 'v' && colors.size() <= 13) {
    std::string out = "t";
    for (std::size_t i = 0; i < 13 && i < colors.size(); ++i) {
      const unsigned v = static_cast<unsigned char>(colors[i]) >= ' ' ? static_cast<unsigned char>(colors[i]) - ' ' : 0u;
      out += static_cast<char>(v % 220 + 35);
    }
    while (out.size() < 14) out += static_cast<char>(35);
    return out;
  }
  return std::string(colors);
}

std::vector<int> color_digits(std::string_view colors) {
  const auto digit = [&](std::size_t i) { return static_cast<unsigned char>(colors[i]) - 35; };
  if (colors.size() >= 16 && colors[0] == 'w') {
    // "w" = 12 colours, gender, species (low, high; number = high * 220 + low = the avatar ID), as Furcadia.exe reads it.
    // Shown in the "t" layout (first 10 colours, gender, species digit = number - 1, digo 0); the last two colours are not kept.
    std::vector<int> d;
    for (std::size_t i = 1; i <= 13; ++i) {
      if (digit(i) < 0 || digit(i) >= 220) return {};
      if (i <= 10 || i == 13) d.push_back(digit(i));
    }
    int number = digit(14);
    const int high = digit(15);
    if (number < 0 || number >= 220 || high < 0 || high >= 220) return {};
    if (high < 10) number += high * 220;  // a high part beyond any avatar is damage (mis-encoded text); use the low part only
    d.push_back(number > 0 ? number - 1 : 0);
    d.push_back(0);
    return d;
  }
  if (colors.size() < 14 || colors[0] != 't') return {};
  std::vector<int> d;
  for (std::size_t i = 1; i < 14; ++i) {
    const int v = digit(i);
    if (v < 0 || v >= 220) return {};
    d.push_back(v);
  }
  return d;
}

std::string make_colors(const std::vector<int>& digits) {
  std::string s = "t";
  for (int i = 0; i < kColorCount + kGsdCount; ++i) {
    const int v = i < static_cast<int>(digits.size()) ? digits[static_cast<std::size_t>(i)] : 0;
    s += static_cast<char>((v % 220 + 220) % 220 + 35);
  }
  return s;
}

bool colors_valid(std::string_view colors) { return !color_digits(colors).empty(); }

std::optional<ConnectLine> parse_connect(std::string_view line) {
  constexpr std::string_view kHead = "connect ";
  if (line.substr(0, kHead.size()) != kHead) return std::nullopt;
  std::vector<std::string> words;
  std::string cur;
  for (const char ch : line.substr(kHead.size())) {
    if (ch == ' ') { if (!cur.empty()) { words.push_back(cur); cur.clear(); } }
    else cur += ch;
  }
  if (!cur.empty()) words.push_back(cur);
  if (words.empty()) return std::nullopt;
  ConnectLine c;
  c.name = words[0];
  if (words.size() > 1) c.password = words[1];
  for (std::size_t i = 2; i < words.size(); ++i) c.rest.push_back(words[i]);
  return c;
}

std::string build_connect(const ConnectLine& c) {
  std::string s = "connect " + c.name + " " + c.password;
  for (const auto& r : c.rest) s += " " + r;
  return s;
}

std::string rewrite_connect(const ConnectLine& original, const Character& c) {
  ConnectLine n = original;
  n.name = c.name;
  n.password = c.password;
  return build_connect(n);
}

std::string color_line(const Character& c) { return "color " + c.colors; }
std::string desc_line(const Character& c) { return "desc " + c.desc; }
bool same_name(std::string_view a, std::string_view b) { return norm_name(a) == norm_name(b); }

std::string redacted(const ConnectLine& c) {
  std::string s = "connect name='" + c.name + "' password=<" + std::to_string(c.password.size()) + " chars> extra words=" + std::to_string(c.rest.size());
  for (std::size_t i = 0; i < c.rest.size(); ++i) s += (i ? "," : " (lengths ") + std::to_string(c.rest[i].size());
  if (!c.rest.empty()) s += ")";
  return s;
}

std::optional<fs::path> find_ini_argument(const std::vector<std::string>& args) {
  for (const auto& a : args) {
    if (lower(fs::path(a).extension().string()) != ".ini") continue;
    std::error_code ec;
    if (!fs::exists(a, ec)) continue;
    std::ifstream f(a, std::ios::binary);
    std::string first;
    if (f && std::getline(f, first) && is_character_header(first)) return fs::path(a);
  }
  return std::nullopt;
}


LoginAction LoginHandshake::on_client_line(std::string_view line) {
  LoginAction a;
  auto note_once = [&](bool& flag, std::string n) {
    if (!flag) { flag = true; a.note = std::move(n); }
  };
  if (const auto cl = parse_connect(line)) {
    client_connect_ = *cl;
    if (!target_) { note_once(noted_connect_, "login: client connect line (" + redacted(*cl) + "), no character chosen"); return a; }
    const bool same = same_name(cl->name, target_->name) && cl->password == target_->password;
    if (same) {
      note_once(noted_connect_, "login: client connect line already names the chosen character (" + redacted(*cl) + ")");
    } else if (!enforce_) {
      note_once(noted_connect_, "login: client connect line differs from the INI's name/password (" + redacted(*cl) + "); left alone");
    } else {
      a.kind = LoginAction::Kind::Replace;
      a.text = rewrite_connect(*cl, *target_);
      note_once(noted_connect_, "login: client connect line replaced with the chosen character (client sent " + redacted(*cl) + ")");
    }
    return a;
  }
  if (line.compare(0, 6, "color ") == 0) {
    const std::string have = std::string(line.substr(6));
    const bool same = target_ && have == target_->colors;
    std::string info = "login: client color line, length " + std::to_string(have.size()) + ", first char '" +
                       (have.empty() ? std::string() : std::string(1, have[0])) + "'";
    if (target_) info += std::string(", ") + (same ? "equals" : "differs from") + " the INI's (length " + std::to_string(target_->colors.size()) + ")";
    if (target_ && enforce_ && !same && colors_valid(target_->colors)) {
      a.kind = LoginAction::Kind::Replace;
      a.text = color_line(*target_);
      info += "; replaced";
    }
    note_once(noted_color_, info);
    return a;
  }
  if (line.compare(0, 5, "desc ") == 0) {
    const bool same = target_ && line.substr(5) == target_->desc;
    std::string info = "login: client desc line, length " + std::to_string(line.size() - 5);
    if (target_) info += std::string(", ") + (same ? "equals" : "differs from") + " the INI's (length " + std::to_string(target_->desc.size()) + ")";
    if (target_ && enforce_ && !same) {
      a.kind = LoginAction::Kind::Replace;
      a.text = desc_line(*target_);
      info += "; replaced";
    }
    note_once(noted_desc_, info);
    return a;
  }
  return a;
}

}  // namespace furn::character
