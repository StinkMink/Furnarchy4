#pragma once
// Parsers/encoders for the specific protocol lines Furnarchy modules need. Patterns are taken from
// the yiffurc library (the reverse-engineered protocol reference used by Furnarchy 2).
#include <optional>
#include <string>
#include <string_view>

namespace furn::wire {

struct InboundWhisper {
  std::string from_short;  ///< shortname attribute, e.g. "badwolf"
  std::string from_name;   ///< display name as sent
  std::string message;
};
/// `(<font color='whisper'>[ <name shortname='x' src='whisper-from'>Name</name> whispers, "msg" to you. ]</font>`
[[nodiscard]] std::optional<InboundWhisper> parse_inbound_whisper(std::string_view line);

struct OutboundWhisperEcho {
  std::string to_short;
  std::string to_name;
  std::string message;
};
/// `(<font color='whisper'>[ You whisper "msg" to <name shortname='x' forced src='whisper-to'>Name</name>. ]</font>`
[[nodiscard]] std::optional<OutboundWhisperEcho> parse_whisper_echo(std::string_view line);

/// Client->server `desc <text>` / `chdesc <text>`. Returns the text after the command.
struct DescLine {
  bool change = false;  ///< true for chdesc
  std::string text;
};
[[nodiscard]] std::optional<DescLine> parse_desc_line(std::string_view line);
[[nodiscard]] std::string encode_desc(std::string_view text, bool change = false);

/// Client->server `connect <name> <password> ...`. Only the (pipe-separated) name is returned;
/// the password is never extracted. Names use '|' for spaces on the wire.
[[nodiscard]] std::optional<std::string> parse_login_name(std::string_view line);

/// `wh <target> <message>`; the target may be a shortname prefixed with '%' to force an exact match.
[[nodiscard]] std::string encode_whisper(std::string_view target, std::string_view message);

inline constexpr std::string_view kKeepAlive = "iamhere";
/// What scripts and modules see in place of the login password.
inline constexpr std::string_view kPasswordMask = "********";

/// "Bad|Wolf" -> "Bad Wolf"
[[nodiscard]] std::string display_name(std::string_view wire_name);

/// "connect NAME PASSWORD ..." -> the line with the password replaced by kPasswordMask; the real password goes to `secret`.
/// Returns nullopt if the line is not a connect line with a password.
std::optional<std::string> mask_login_password(std::string_view line, std::string& secret);
/// Puts `secret` back into a line made by mask_login_password (unchanged if the mask is not there).
std::string unmask_login_password(std::string_view line, std::string_view secret);

}  // namespace furn::wire
