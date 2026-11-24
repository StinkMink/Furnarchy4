// Reader for ferretgatchi.fga, the one file that holds all of Ferretgatchi's pictures.
// Layout (after the 8-byte nonce everything is scrambled with a keystream): "FGA1", u32 count, then per picture
// u8 name length, name, u32 size; then the picture bytes in the same order; then a 64-bit FNV-1a check of all of it.
// This is a private format: no existing tool opens it. It is obfuscation, not strong encryption (the key is in the module).
#pragma once
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace gatchi {

inline void fga_stream(std::string& d, std::size_t from, std::uint64_t nonce) {
  std::uint64_t s = (nonce ^ 0x9E3779B97F4A7C15ull ^ 0x46474152542D3031ull) | 1ull;
  for (std::size_t i = from; i < d.size(); ++i) {
    s ^= s >> 12; s ^= s << 25; s ^= s >> 27;
    d[i] = static_cast<char>(static_cast<unsigned char>(d[i]) ^ static_cast<unsigned char>((s * 0x2545F4914F6CDD1Dull) >> 56));
  }
}
inline std::uint64_t fga_hash(const std::string& d, std::size_t from, std::size_t to) {
  std::uint64_t h = 1469598103934665603ull;
  for (std::size_t i = from; i < to; ++i) { h ^= static_cast<unsigned char>(d[i]); h *= 1099511628211ull; }
  return h;
}

/// Decodes the container; false if it is damaged or not one of ours.
inline bool fga_read(std::string d, std::map<std::string, std::string>& out) {
  if (d.size() < 8 + 4 + 4 + 8) return false;
  std::uint64_t nonce; std::memcpy(&nonce, d.data(), 8);
  fga_stream(d, 8, nonce);
  const std::size_t end = d.size() - 8;
  std::uint64_t want; std::memcpy(&want, d.data() + end, 8);
  if (fga_hash(d, 8, end) != want || d.compare(8, 4, "FGA1") != 0) return false;
  auto u32 = [&](std::size_t p) { std::uint32_t v; std::memcpy(&v, d.data() + p, 4); return v; };
  const std::uint32_t count = u32(12);
  std::size_t p = 16;
  if (count > 1000) return false;
  struct E { std::string name; std::uint32_t size; };
  std::vector<E> es;
  for (std::uint32_t i = 0; i < count; ++i) {
    if (p + 1 > end) return false;
    const std::size_t nl = static_cast<unsigned char>(d[p++]);
    if (p + nl + 4 > end) return false;
    E e{d.substr(p, nl), 0}; p += nl; e.size = u32(p); p += 4; es.push_back(e);
  }
  for (const auto& e : es) {
    if (p + e.size > end) return false;
    out[e.name] = d.substr(p, e.size); p += e.size;
  }
  return true;
}
}  // namespace gatchi
