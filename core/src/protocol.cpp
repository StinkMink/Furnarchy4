#include "furn/protocol.hpp"

#include <array>

namespace furn::protocol {

unsigned decode_b95_1(char c) noexcept { return (static_cast<unsigned>(static_cast<unsigned char>(c)) - 32U) % 95U; }

unsigned decode_b95(std::string_view digits) noexcept {
  unsigned v = 0;
  for (char c : digits.substr(0, 3)) v = v * 95U + decode_b95_1(c);
  return v;
}

std::string encode_b95(unsigned value, unsigned digits) {
  if (digits < 1) digits = 1;
  if (digits > 3) digits = 3;
  std::string out(digits, ' ');
  for (unsigned i = digits; i-- > 0;) {
    out[i] = static_cast<char>(value % 95U + 32U);
    value /= 95U;
  }
  return out;
}

unsigned decode_b220(std::string_view digits) noexcept {
  unsigned v = 0;
  unsigned mul = 1;
  for (char c : digits.substr(0, 4)) {
    v += (static_cast<unsigned>(static_cast<unsigned char>(c)) - 35U) * mul;
    mul *= 220U;
  }
  return v;
}

std::string encode_b220(unsigned value, unsigned digits) {
  if (digits < 1) digits = 1;
  if (digits > 4) digits = 4;
  std::string out(digits, '\0');
  for (unsigned i = 0; i < digits; ++i) {
    out[i] = static_cast<char>(value % 220U + 35U);
    value /= 220U;
  }
  return out;
}

namespace {

// Folds Latin-1 code points to the characters allowed in a short name ('\0' = dropped).
// Identical in effect to the table in the original furnarchycore/shortname.cpp.
constexpr std::array<char, 256> make_shortname_lut() {
  std::array<char, 256> t{};
  for (int c = '0'; c <= '9'; ++c) t[static_cast<std::size_t>(c)] = static_cast<char>(c);
  for (int c = 'a'; c <= 'z'; ++c) {
    t[static_cast<std::size_t>(c)] = static_cast<char>(c);
    t[static_cast<std::size_t>(c - 32)] = static_cast<char>(c);
  }
  // 0xC0-0xFF: accented letters.
  constexpr const char upper[] = "aaaaaaaceeeeiiiidnooooo\0ouuuuy\0\0";   // 0xC0..0xDF
  constexpr const char lower[] = "aaaaaaaceeeeiiiionooooo\0ouuuuy\0y";   // 0xE0..0xFF
  for (int i = 0; i < 32; ++i) {
    t[static_cast<std::size_t>(0xC0 + i)] = upper[i];
    t[static_cast<std::size_t>(0xE0 + i)] = lower[i];
  }
  return t;
}
constexpr auto kShortnameLut = make_shortname_lut();

struct NamedEntity {
  std::string_view name;
  char32_t cp;
};
constexpr NamedEntity kNamed[] = {{"amp", U'&'},  {"lt", U'<'},       {"gt", U'>'},
                                  {"quot", U'"'}, {"apos", U'\''},    {"nbsp", 0xA0}};

}  // namespace

std::u32string decode_entities(std::string_view text) {
  std::u32string out;
  out.reserve(text.size());
  for (std::size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (c != '&') {
      out.push_back(static_cast<char32_t>(static_cast<unsigned char>(c)));
      continue;
    }
    const auto semi = text.find(';', i + 1);
    if (semi == std::string_view::npos || semi - i > 10) {
      out.push_back(U'&');
      continue;
    }
    const std::string_view ref = text.substr(i + 1, semi - i - 1);
    char32_t cp = 0;
    bool ok = false;
    if (!ref.empty() && ref[0] == '#') {
      const bool hex = ref.size() > 1 && (ref[1] == 'x' || ref[1] == 'X');
      std::uint32_t v = 0;
      std::size_t k = hex ? 2 : 1;
      ok = k < ref.size();
      for (; k < ref.size() && ok; ++k) {
        const char d = ref[k];
        int digit = -1;
        if (d >= '0' && d <= '9') digit = d - '0';
        else if (hex && d >= 'a' && d <= 'f') digit = d - 'a' + 10;
        else if (hex && d >= 'A' && d <= 'F') digit = d - 'A' + 10;
        if (digit < 0) ok = false;
        else v = v * (hex ? 16U : 10U) + static_cast<std::uint32_t>(digit);
      }
      cp = v;
    } else {
      for (const auto& e : kNamed)
        if (e.name == ref) {
          cp = e.cp;
          ok = true;
          break;
        }
    }
    if (ok) {
      out.push_back(cp);
      i = semi;
    } else {
      out.push_back(U'&');
    }
  }
  return out;
}

std::string make_shortname(std::string_view name) {
  // Furcadia has no "&amp;" entity of its own: a literal "&amp;" in a name means the text
  // "&amp;", so escape the ampersand before expanding references.
  std::string escaped;
  escaped.reserve(name.size());
  for (std::size_t i = 0; i < name.size(); ++i) {
    if (name.compare(i, 5, "&amp;") == 0) {
      escaped += "&amp;amp;";
      i += 4;
    } else {
      escaped.push_back(name[i]);
    }
  }

  std::string out;
  for (char32_t cp : decode_entities(escaped))
    if (cp < 256 && kShortnameLut[cp] != '\0') out.push_back(kShortnameLut[cp]);
  return out;
}

}  // namespace furn::protocol
