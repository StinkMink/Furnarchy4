#include "furn/fox.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>

namespace furn::fox {
namespace {

class RangeDecoder {
 public:
  RangeDecoder(const std::uint8_t* p, std::size_t n) : p_(p), end_(p + n) {}
  bool init() {
    if (end_ - p_ < 5 || p_[0] != 0) return false;
    code_ = 0;
    for (int i = 1; i < 5; ++i) code_ = (code_ << 8) | p_[i];
    p_ += 5;
    range_ = 0xFFFFFFFFu;
    return code_ != range_;
  }
  [[nodiscard]] bool overrun() const { return overrun_; }
  unsigned bit(std::uint16_t& prob) {
    const std::uint32_t bound = (range_ >> 11) * prob;
    unsigned b;
    if (code_ < bound) {
      range_ = bound;
      prob = static_cast<std::uint16_t>(prob + ((2048u - prob) >> 5));
      b = 0;
    } else {
      range_ -= bound;
      code_ -= bound;
      prob = static_cast<std::uint16_t>(prob - (prob >> 5));
      b = 1;
    }
    normalize();
    return b;
  }
  std::uint32_t direct(unsigned bits) {
    std::uint32_t r = 0;
    for (; bits > 0; --bits) {
      range_ >>= 1;
      code_ -= range_;
      const std::uint32_t t = 0u - (code_ >> 31);
      code_ += range_ & t;
      r = (r << 1) + (t + 1);
      normalize();
    }
    return r;
  }
  unsigned tree(std::uint16_t* probs, unsigned bits) {
    unsigned m = 1;
    for (unsigned i = 0; i < bits; ++i) m = (m << 1) + bit(probs[m]);
    return m - (1u << bits);
  }
  unsigned reverse_tree(std::uint16_t* probs, unsigned bits) {
    unsigned m = 1, sym = 0;
    for (unsigned i = 0; i < bits; ++i) {
      const unsigned b = bit(probs[m]);
      m = (m << 1) + b;
      sym |= b << i;
    }
    return sym;
  }

 private:
  void normalize() {
    if (range_ < (1u << 24)) {
      range_ <<= 8;
      std::uint32_t next = 0;
      if (p_ < end_) next = *p_++;
      else overrun_ = true;
      code_ = (code_ << 8) | next;
    }
  }
  const std::uint8_t* p_;
  const std::uint8_t* end_;
  std::uint32_t range_ = 0, code_ = 0;
  bool overrun_ = false;
};

struct LenDecoder {
  std::uint16_t choice = 1024, choice2 = 1024;
  std::array<std::array<std::uint16_t, 8>, 16> low;
  std::array<std::array<std::uint16_t, 8>, 16> mid;
  std::array<std::uint16_t, 256> high;
  LenDecoder() {
    for (auto& a : low) a.fill(1024);
    for (auto& a : mid) a.fill(1024);
    high.fill(1024);
  }
  unsigned decode(RangeDecoder& rc, unsigned pos_state) {
    if (rc.bit(choice) == 0) return rc.tree(low[pos_state].data(), 3);
    if (rc.bit(choice2) == 0) return 8 + rc.tree(mid[pos_state].data(), 3);
    return 16 + rc.tree(high.data(), 8);
  }
};

}  // namespace

bool lzma_alone(const std::uint8_t* in, std::size_t in_len, std::vector<std::uint8_t>& out) {
  out.clear();
  if (in_len < 13) return false;
  unsigned d = in[0];
  if (d >= 9 * 5 * 5) return false;
  const unsigned lc = d % 9;
  d /= 9;
  const unsigned lp = d % 5;
  const unsigned pb = d / 5;
  std::uint64_t size = 0;
  for (int i = 0; i < 8; ++i) size |= static_cast<std::uint64_t>(in[5 + i]) << (8 * i);
  if (size > (1ull << 28)) return false;  // frames and indexes are small; refuse absurd sizes
  RangeDecoder rc(in + 13, in_len - 13);
  if (!rc.init()) return false;

  std::vector<std::uint16_t> lit(static_cast<std::size_t>(0x300) << (lc + lp), 1024);
  std::array<std::array<std::uint16_t, 16>, 12> is_match, is_rep0_long;
  for (auto& a : is_match) a.fill(1024);
  for (auto& a : is_rep0_long) a.fill(1024);
  std::array<std::uint16_t, 12> is_rep, is_rep_g0, is_rep_g1, is_rep_g2;
  is_rep.fill(1024);
  is_rep_g0.fill(1024);
  is_rep_g1.fill(1024);
  is_rep_g2.fill(1024);
  std::array<std::array<std::uint16_t, 64>, 4> pos_slot;
  for (auto& a : pos_slot) a.fill(1024);
  std::array<std::uint16_t, 115> pos_dec;
  pos_dec.fill(1024);
  std::array<std::uint16_t, 16> align;
  align.fill(1024);
  LenDecoder len_dec, rep_len_dec;

  out.reserve(static_cast<std::size_t>(size));
  unsigned state = 0;
  std::uint32_t rep0 = 0, rep1 = 0, rep2 = 0, rep3 = 0;
  const std::size_t total = static_cast<std::size_t>(size);
  while (out.size() < total) {
    const std::size_t pos = out.size();
    const unsigned pos_state = static_cast<unsigned>(pos) & ((1u << pb) - 1);
    if (rc.bit(is_match[state][pos_state]) == 0) {
      const unsigned prev = pos ? out[pos - 1] : 0u;
      const unsigned lit_state = ((static_cast<unsigned>(pos) & ((1u << lp) - 1)) << lc) + (prev >> (8 - lc));
      std::uint16_t* probs = &lit[static_cast<std::size_t>(0x300) * lit_state];
      unsigned sym = 1;
      if (state >= 7) {
        if (rep0 >= pos) return false;
        unsigned match_byte = out[pos - rep0 - 1];
        do {
          const unsigned match_bit = (match_byte >> 7) & 1u;
          match_byte <<= 1;
          const unsigned b = rc.bit(probs[((1 + match_bit) << 8) + sym]);
          sym = (sym << 1) | b;
          if (match_bit != b) break;
        } while (sym < 0x100);
      }
      while (sym < 0x100) sym = (sym << 1) | rc.bit(probs[sym]);
      out.push_back(static_cast<std::uint8_t>(sym));
      state = state < 4 ? 0 : (state < 10 ? state - 3 : state - 6);
      continue;
    }
    unsigned len;
    if (rc.bit(is_rep[state]) != 0) {
      if (pos == 0) return false;
      if (rc.bit(is_rep_g0[state]) == 0) {
        if (rc.bit(is_rep0_long[state][pos_state]) == 0) {
          if (rep0 >= pos) return false;
          state = state < 7 ? 9 : 11;
          out.push_back(out[pos - rep0 - 1]);
          continue;
        }
      } else {
        std::uint32_t dist;
        if (rc.bit(is_rep_g1[state]) == 0) {
          dist = rep1;
        } else {
          if (rc.bit(is_rep_g2[state]) == 0) {
            dist = rep2;
          } else {
            dist = rep3;
            rep3 = rep2;
          }
          rep2 = rep1;
        }
        rep1 = rep0;
        rep0 = dist;
      }
      len = rep_len_dec.decode(rc, pos_state);
      state = state < 7 ? 8 : 11;
    } else {
      rep3 = rep2;
      rep2 = rep1;
      rep1 = rep0;
      len = len_dec.decode(rc, pos_state);
      state = state < 7 ? 7 : 10;
      const unsigned len_state = len < 3 ? len : 3;
      const unsigned slot = rc.tree(pos_slot[len_state].data(), 6);
      if (slot < 4) {
        rep0 = slot;
      } else {
        const unsigned direct_bits = (slot >> 1) - 1;
        std::uint32_t dist = (2u | (slot & 1u)) << direct_bits;
        if (slot < 14) {
          dist += rc.reverse_tree(pos_dec.data() + dist - slot, direct_bits);
        } else {
          dist += rc.direct(direct_bits - 4) << 4;
          dist += rc.reverse_tree(align.data(), 4);
        }
        rep0 = dist;
      }
      if (rep0 == 0xFFFFFFFFu) break;  // end marker
    }
    len += 2;
    if (rep0 >= pos) return false;
    for (unsigned i = 0; i < len && out.size() < total; ++i) out.push_back(out[out.size() - rep0 - 1]);
    if (rc.overrun()) return false;
  }
  return out.size() == total && !rc.overrun();
}

namespace {
std::uint32_t be32(const std::uint8_t* p) {
  return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) | (static_cast<std::uint32_t>(p[2]) << 8) | p[3];
}
int be16(const std::uint8_t* p) { return (p[0] << 8) | p[1]; }
}  // namespace

namespace {
std::vector<std::pair<std::size_t, std::string>> scan_names_at(const std::vector<std::uint8_t>& idx, std::size_t from) {
  // A name is stored as: 'n', u16 length, text, then the author field ('a', 0, 1, 0, ...).
  std::vector<std::pair<std::size_t, std::string>> out;
  for (std::size_t i = from; i + 7 < idx.size(); ++i) {
    if (idx[i] != 'n' || idx[i + 1] != 0) continue;
    const std::size_t len = idx[i + 2];
    if (len == 0 || i + 3 + len + 4 > idx.size()) continue;
    bool ok = true;
    for (std::size_t k = 0; k < len; ++k) ok = ok && idx[i + 3 + k] >= 0x20 && idx[i + 3 + k] < 0x7f;
    const std::size_t a = i + 3 + len;
    // a tag follows the name: author ('a', 0, 1, 0, ...), description ('d'), rating/'t' (the "Legacy" sets) or one of the other small fields
    const bool author = idx[a] == 'a' && idx[a + 1] == 0 && idx[a + 2] >= 1 && idx[a + 2] <= 9 && idx[a + 3] == 0;
    const bool other = (idx[a] == 'd' || idx[a] == 'r' || idx[a] == 'l') && idx[a + 1] <= 1;
    const bool tag_t = idx[a] == 't' && idx[a + 2] == 0x21 && idx[a + 3] == 0;
    if (ok && (author || other || tag_t)) {
      out.emplace_back(i, std::string(reinterpret_cast<const char*>(&idx[i + 3]), len));
      i = a;
    }
  }
  return out;
}
std::vector<std::string> scan_names(const std::vector<std::uint8_t>& idx, std::size_t from) {
  std::vector<std::string> out;
  for (auto& [at, name] : scan_names_at(idx, from)) out.push_back(std::move(name));
  return out;
}
}  // namespace

namespace {
// The pose data is a small tagged stream: letters with fixed-size payloads, 'L' lists with a count, and '<' closing a tag that holds others.
struct Reader {
  const std::vector<std::uint8_t>& b;
  std::size_t i;
  bool bad = false;
  [[nodiscard]] bool have(std::size_t n) const { return i + n <= b.size(); }
  int u8() { if (!have(1)) { bad = true; return 0; } return b[i++]; }
  int u16() { if (!have(2)) { bad = true; return 0; } const int v = (b[i] << 8) | b[i + 1]; i += 2; return v; }
  int s16() { const int v = u16(); return v >= 0x8000 ? v - 0x10000 : v; }
  std::uint32_t u32() { if (!have(4)) { bad = true; return 0; } const auto v = be32(&b[i]); i += 4; return v; }
};

void read_layer(Reader& r, Part& part) {  // after the 'C' tag
  Layer l;
  l.type = r.u16();
  while (!r.bad) {
    const int t = r.u8();
    if (t == '<') break;
    if (t == 'O') { l.dx = r.s16(); l.dy = r.s16(); }
    else if (t == 'c') l.frame = r.u16() - 1;
    else { r.bad = true; break; }
  }
  if (!r.bad) part.layers.push_back(l);
}

void read_part(Reader& r, Pose& pose) {  // after the 'o' tag
  Part part;
  part.x = r.s16();
  part.y = r.s16();
  while (!r.bad) {
    const int t = r.u8();
    if (t == '<') break;
    if (t == 'f') r.i += 4;
    else if (t == 'L') {
      r.u8();
      const std::uint32_t n = r.u32();
      for (std::uint32_t k = 0; k < n && !r.bad; ++k) {
        if (r.u8() != 'C') { r.bad = true; break; }
        read_layer(r, part);
      }
    } else { r.bad = true; break; }
  }
  if (!r.bad) pose.parts.push_back(std::move(part));
}

void read_pose(Reader& r, Avatar& av) {  // after the 'p' tag
  Pose pose;
  pose.kind = r.u8();
  while (!r.bad) {
    const int t = r.u8();
    if (t == '<') break;
    if (t == 'D') pose.dir = r.u8();
    else if (t == 's') pose.state = r.u8();
    else if (t == 'R') r.i += 2;
    else if (t == 'K') r.i += static_cast<std::size_t>(r.u16()) * 6;
    else if (t == 'L') {
      r.u8();
      const std::uint32_t n = r.u32();
      for (std::uint32_t k = 0; k < n && !r.bad; ++k) {
        if (r.u8() != 'o') { r.bad = true; break; }
        read_part(r, pose);
      }
    } else { r.bad = true; break; }
  }
  if (!r.bad) av.poses.push_back(std::move(pose));
}

/// Finds each avatar's pose list, which follows a 't' <len> 21 00 marker (and, for wing sets, a '?' + 4 bytes); the avatar's name is the
/// last name stored before its marker (some files, e.g. custom ones, have none, and then the name stays empty).
std::vector<Avatar> scan_avatars(const std::vector<std::uint8_t>& idx, std::size_t from) {
  const auto names = scan_names_at(idx, from);
  std::vector<Avatar> out;
  std::size_t pos = from, name_i = 0;
  const auto list_at = [&](std::size_t k) { return k + 1 < idx.size() && idx[k] == 'L' && idx[k + 1] == 2; };
  while (true) {
    std::size_t m = pos;
    while (m + 10 < idx.size() && !(m > 0 && idx[m + 1] == 0x21 && idx[m + 2] == 0x00 && (list_at(m + 3) || (idx[m + 3] == '?' && list_at(m + 8))))) ++m;
    if (m + 10 >= idx.size()) break;
    Avatar av;
    while (name_i < names.size() && names[name_i].first < m) av.name = names[name_i++].second;
    Reader r{idx, m + 3};
    if (r.have(1) && idx[r.i] == '?') r.i += 5;
    if (r.u8() == 'L') {
      r.u8();
      const std::uint32_t n = r.u32();
      for (std::uint32_t k = 0; k < n && !r.bad; ++k) {
        if (r.u8() != 'p') { r.bad = true; break; }
        read_pose(r, av);
      }
    }
    pos = r.i > m ? r.i : m + 1;
    out.push_back(std::move(av));
  }
  return out;
}
}  // namespace

std::vector<std::string> Fox5::read_names(const std::filesystem::path& file) {
  std::ifstream in(file, std::ios::binary);
  if (!in) return {};
  in.seekg(0, std::ios::end);
  const std::streamoff size = in.tellg();
  if (size < 32) return {};
  std::uint8_t foot[16];
  in.seekg(size - 16);
  in.read(reinterpret_cast<char*>(foot), 16);
  if (!in || std::memcmp(foot + 8, "FOX5", 4) != 0) return {};
  const std::size_t comp = be32(foot);
  if (comp == 0 || comp > static_cast<std::size_t>(size)) return {};
  std::vector<std::uint8_t> head(comp);
  in.seekg(0);
  in.read(reinterpret_cast<char*>(head.data()), static_cast<std::streamsize>(comp));
  std::vector<std::uint8_t> idx;
  if (!in || !lzma_alone(head.data(), head.size(), idx) || idx.size() < 15) return {};
  const std::size_t n = be32(idx.data() + 11);
  if (n > 100000 || idx.size() < 15 + 9 * n) return {};
  return scan_names(idx, 15 + 9 * n);
}

std::optional<std::vector<Avatar>> Fox5::read_avatars(const std::filesystem::path& file) {
  std::ifstream in(file, std::ios::binary);
  if (!in) return std::nullopt;
  in.seekg(0, std::ios::end);
  const std::streamoff size = in.tellg();
  if (size < 32) return std::nullopt;
  std::uint8_t foot[16];
  in.seekg(size - 16);
  in.read(reinterpret_cast<char*>(foot), 16);
  if (!in || std::memcmp(foot + 8, "FOX5", 4) != 0) return std::nullopt;
  const std::size_t comp = be32(foot);
  if (comp == 0 || comp > static_cast<std::size_t>(size)) return std::nullopt;
  std::vector<std::uint8_t> head(comp);
  in.seekg(0);
  in.read(reinterpret_cast<char*>(head.data()), static_cast<std::streamsize>(comp));
  std::vector<std::uint8_t> idx;
  if (!in || !lzma_alone(head.data(), head.size(), idx) || idx.size() < 15) return std::nullopt;
  const std::size_t n = be32(idx.data() + 11);
  if (n > 100000 || idx.size() < 15 + 9 * n) return std::nullopt;
  return scan_avatars(idx, 15 + 9 * n);
}

std::optional<Fox5> Fox5::open(const std::filesystem::path& file) {
  std::ifstream in(file, std::ios::binary);
  if (!in) return std::nullopt;
  std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  return from_bytes(std::move(bytes));
}

std::optional<Fox5> Fox5::from_bytes(std::vector<std::uint8_t> bytes) {
  static const char kTag[] = "FOX5";
  // Footer: ... u32 index size (compressed), u32 index size (plain), "FOX5.1.1"
  if (bytes.size() < 8 + 8 + 13 || std::memcmp(bytes.data() + bytes.size() - 8, kTag, 4) != 0) return std::nullopt;
  const std::uint8_t* foot = bytes.data() + bytes.size() - 8;
  const std::size_t comp = be32(foot - 8);
  if (comp == 0 || comp > bytes.size()) return std::nullopt;
  std::vector<std::uint8_t> idx;
  if (!lzma_alone(bytes.data(), comp, idx) || idx.size() < 15) return std::nullopt;
  const std::size_t n = be32(idx.data() + 11);
  if (n > 100000 || idx.size() < 15 + 9 * n) return std::nullopt;
  Fox5 f;
  std::size_t off = comp;
  for (std::size_t i = 0; i < n; ++i) {
    const std::uint8_t* r = idx.data() + 15 + 9 * i;
    Rec rec;
    rec.size = be32(r);
    rec.w = be16(r + 4);
    rec.h = be16(r + 6);
    rec.offset = off;
    off += rec.size;
    if (off > bytes.size()) return std::nullopt;
    f.frames_.push_back(rec);
  }
  f.names_ = scan_names(idx, 15 + 9 * n);
  f.avatars_ = scan_avatars(idx, 15 + 9 * n);
  f.bytes_ = std::move(bytes);
  return f;
}

std::optional<Frame> Fox5::frame(std::size_t i) const {
  if (i >= frames_.size()) return std::nullopt;
  const Rec& r = frames_[i];
  Frame fr;
  fr.width = r.w;
  fr.height = r.h;
  if (r.w == 0 || r.h == 0) return fr;
  if (!lzma_alone(bytes_.data() + r.offset, r.size, fr.pixels)) return std::nullopt;
  if (fr.pixels.size() != static_cast<std::size_t>(r.w) * static_cast<std::size_t>(r.h) * 4) return std::nullopt;
  return fr;
}

}  // namespace furn::fox
