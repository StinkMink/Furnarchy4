#pragma once
// Furcadia wire-protocol primitives learned from the original yiffurc/Furnarchy sources.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace furn::protocol {

// ---- base-95 numbers (digits are chars 32..126; most significant first) ----------------
[[nodiscard]] unsigned decode_b95_1(char c) noexcept;
[[nodiscard]] unsigned decode_b95(std::string_view digits) noexcept;       ///< 1..3 digits
[[nodiscard]] std::string encode_b95(unsigned value, unsigned digits);     ///< digits in 1..3

// ---- base-220 numbers (digits are bytes 35..254; LEAST significant first) -------------
[[nodiscard]] unsigned decode_b220(std::string_view digits) noexcept;      ///< 1..4 digits
[[nodiscard]] std::string encode_b220(unsigned value, unsigned digits);    ///< digits in 1..4

// ---- names -----------------------------------------------------------------------------
/// Furcadia "short name": lower-case a-z0-9 only, accented Latin-1 letters folded to their
/// base letter, entity references expanded first. "Bad Dragon|" -> "baddragon".
[[nodiscard]] std::string make_shortname(std::string_view name);

/// Expands &amp; &lt; &gt; &quot; &apos; &nbsp; and numeric (&#38; / &#x26;) references into
/// Unicode code points. Unknown references are kept verbatim.
[[nodiscard]] std::u32string decode_entities(std::string_view text);

// ---- line classification ---------------------------------------------------------------
/// Returns the leading marker of a server line that identifies its kind, e.g. '(' for
/// chat text, '<' for names, ']' for commands, etc. Empty lines give '\0'.
[[nodiscard]] constexpr char line_kind(std::string_view line) noexcept {
  return line.empty() ? '\0' : line.front();
}

}  // namespace furn::protocol
