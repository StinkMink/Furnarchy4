#include "furn/module_verify.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>

#include "furn/sha256.hpp"

namespace furn {
namespace {
std::string lower(std::string s) {
  for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}
/// "<64 hex>  name" lines -> name (lower-case) -> hash
std::map<std::string, std::string> read_list(const std::filesystem::path& p) {
  std::map<std::string, std::string> out;
  std::ifstream in(p);
  for (std::string l; std::getline(in, l);) {
    while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
    if (l.size() < 66 || l[64] != ' ') continue;
    std::string h = lower(l.substr(0, 64));
    if (!std::all_of(h.begin(), h.end(), [](unsigned char c) { return std::isxdigit(c) != 0; })) continue;
    std::size_t n = 64;
    while (n < l.size() && (l[n] == ' ' || l[n] == '*')) ++n;
    out[lower(l.substr(n))] = h;
  }
  return out;
}
}  // namespace

ModuleCheck verify_module(const std::filesystem::path& folder, const std::string& dll, const std::filesystem::path& trusted_list) {
  ModuleCheck r;
  r.file = dll;
  r.sha256 = sha256_file(folder / dll);
  const auto listed = read_list(folder / "module.sha256");
  const auto it = listed.find(lower(dll));
  if (it != listed.end()) {
    if (r.sha256 != it->second) { r.trust = ModuleTrust::Modified; return r; }
    // the other files of the module (engines, helper programs) must match too when they are present
    for (const auto& [name, hash] : listed) {
      if (name == lower(dll)) continue;
      std::error_code ec;
      if (!std::filesystem::exists(folder / name, ec)) continue;
      if (sha256_file(folder / name) != hash) { r.trust = ModuleTrust::Modified; r.file = name; return r; }
    }
    r.trust = ModuleTrust::Verified;
    return r;
  }
  // not on a release list: did the user approve this exact file?
  const auto mine = read_list(trusted_list);
  const auto key = lower(folder.filename().string() + "/" + dll);
  const auto t = mine.find(key);
  r.trust = (t != mine.end() && t->second == r.sha256 && !r.sha256.empty()) ? ModuleTrust::Trusted : ModuleTrust::Unlisted;
  return r;
}

bool trust_module(const std::filesystem::path& folder, const std::string& dll, const std::filesystem::path& trusted_list) {
  const std::string h = sha256_file(folder / dll);
  if (h.empty()) return false;
  auto mine = read_list(trusted_list);
  mine[lower(folder.filename().string() + "/" + dll)] = h;
  std::ofstream out(trusted_list, std::ios::trunc);
  if (!out) return false;
  for (const auto& [name, hash] : mine) out << hash << "  " << name << "\n";
  return static_cast<bool>(out);
}

const char* describe(ModuleTrust t) {
  switch (t) {
    case ModuleTrust::Verified: return "verified";
    case ModuleTrust::Trusted: return "trusted by you";
    case ModuleTrust::Unlisted: return "not from a release (no checksum on file)";
    case ModuleTrust::Modified: return "CHANGED since the release";
  }
  return "";
}

}  // namespace furn
