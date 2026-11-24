#pragma once
// Helpers for modules that drive the client's camera.
#include <string>

namespace furn {

/// Server->client "set camera" line: '@' + x and y as two base-95 digits each.
inline std::string camera_line(int x, int y) {
  const auto b95 = [](int v) {
    if (v < 0) v = 0;
    std::string s(2, ' ');
    s[1] = static_cast<char>(v % 95 + 32);
    s[0] = static_cast<char>((v / 95) % 95 + 32);
    return s;
  };
  return "@" + b95(x) + b95(y);
}

/// uid of an avatar line ('/', 'A', 'D', 'C', 'B', ')' or '<'): four base-220 digits, least significant first.
inline unsigned line_uid(const char* l) {
  unsigned v = 0, mul = 1;
  for (int i = 1; i <= 4 && l[i]; ++i, mul *= 220u) v += (static_cast<unsigned char>(l[i]) - 35u) * mul;
  return v;
}

}  // namespace furn
