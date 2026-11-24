#pragma once
// String helpers shared by the core and modules. ASCII-oriented on purpose: the
// Furcadia protocol is a Latin-1 byte stream, not UTF-8.
#include <string>
#include <string_view>
#include <vector>

namespace furn::text {

[[nodiscard]] std::string to_lower(std::string_view s);
[[nodiscard]] bool iequals(std::string_view a, std::string_view b) noexcept;
[[nodiscard]] bool istarts_with(std::string_view s, std::string_view prefix) noexcept;
[[nodiscard]] std::string_view trim(std::string_view s) noexcept;

/// Splits a command line into arguments exactly like the original Furnarchy's
/// make_arg_list(): space separated; '..', ".." and `..` group; backslash escapes
/// the delimiter (and a space); other backslashes are kept verbatim.
[[nodiscard]] std::vector<std::string> split_args(std::string_view line);

/// Escapes '<' and '>' so text is shown literally in the chat box.
[[nodiscard]] std::string escape_markup(std::string_view s);
/// Escapes '&' as an entity reference (&#38;).
[[nodiscard]] std::string escape_entities(std::string_view s);
/// Removes <tags> from a markup string (does not decode entities).
[[nodiscard]] std::string strip_markup(std::string_view s);

/// Clips at the first CR or LF.
[[nodiscard]] std::string_view clip_line(std::string_view s) noexcept;

}  // namespace furn::text
