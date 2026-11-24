#include "furn/wire.hpp"

namespace furn::wire {

namespace {
constexpr std::string_view kWhisperHead = "(<font color='whisper'>[ <name shortname='";
}

std::optional<InboundWhisper> parse_inbound_whisper(std::string_view line) {
  if (line.substr(0, kWhisperHead.size()) != kWhisperHead) return std::nullopt;
  std::size_t pos = kWhisperHead.size();
  const auto q = line.find('\'', pos);
  if (q == std::string_view::npos) return std::nullopt;
  InboundWhisper w;
  w.from_short = std::string(line.substr(pos, q - pos));
  constexpr std::string_view kSrc = "' src='whisper-from'>";
  if (line.substr(q, kSrc.size()) != kSrc) return std::nullopt;
  pos = q + kSrc.size();
  const auto close = line.find("</name> whispers, \"", pos);
  if (close == std::string_view::npos) return std::nullopt;
  w.from_name = std::string(line.substr(pos, close - pos));
  pos = close + std::string_view("</name> whispers, \"").size();
  constexpr std::string_view kTail = "\" to you. ]</font>";
  if (line.size() < kTail.size() || line.substr(line.size() - kTail.size()) != kTail) return std::nullopt;
  if (line.size() - kTail.size() < pos) return std::nullopt;
  w.message = std::string(line.substr(pos, line.size() - kTail.size() - pos));
  return w;
}

std::optional<OutboundWhisperEcho> parse_whisper_echo(std::string_view line) {
  constexpr std::string_view kHead = "(<font color='whisper'>[ You whisper \"";
  if (line.substr(0, kHead.size()) != kHead) return std::nullopt;
  const auto mid = line.rfind("\" to <name shortname='");
  if (mid == std::string_view::npos || mid < kHead.size()) return std::nullopt;
  OutboundWhisperEcho e;
  e.message = std::string(line.substr(kHead.size(), mid - kHead.size()));
  std::size_t pos = mid + std::string_view("\" to <name shortname='").size();
  const auto q = line.find('\'', pos);
  if (q == std::string_view::npos) return std::nullopt;
  e.to_short = std::string(line.substr(pos, q - pos));
  const auto gt = line.find('>', q);
  if (gt == std::string_view::npos) return std::nullopt;
  const auto close = line.find("</name>", gt);
  if (close == std::string_view::npos) return std::nullopt;
  e.to_name = std::string(line.substr(gt + 1, close - gt - 1));
  if (line.substr(close) != "</name>. ]</font>") return std::nullopt;
  return e;
}

std::optional<DescLine> parse_desc_line(std::string_view line) {
  if (line.substr(0, 5) == "desc ") return DescLine{false, std::string(line.substr(5))};
  if (line.substr(0, 7) == "chdesc ") return DescLine{true, std::string(line.substr(7))};
  return std::nullopt;
}

std::string encode_desc(std::string_view text, bool change) {
  std::string s = change ? "chdesc " : "desc ";
  s.append(text);
  return s;
}

std::optional<std::string> parse_login_name(std::string_view line) {
  constexpr std::string_view kHead = "connect ";
  if (line.substr(0, kHead.size()) != kHead) return std::nullopt;
  const auto rest = line.substr(kHead.size());
  const auto sp = rest.find(' ');
  if (sp == std::string_view::npos || sp == 0) return std::nullopt;
  return std::string(rest.substr(0, sp));
}

std::string encode_whisper(std::string_view target, std::string_view message) {
  std::string s = "wh ";
  s.append(target);
  s.push_back(' ');
  s.append(message);
  return s;
}

std::optional<std::string> mask_login_password(std::string_view line, std::string& secret) {
  constexpr std::string_view kHead = "connect ";
  if (line.substr(0, kHead.size()) != kHead) return std::nullopt;
  const auto name_end = line.find(' ', kHead.size());
  if (name_end == std::string_view::npos || name_end == kHead.size()) return std::nullopt;
  const auto pw_begin = name_end + 1;
  auto pw_end = line.find(' ', pw_begin);
  if (pw_end == std::string_view::npos) pw_end = line.size();
  if (pw_end == pw_begin) return std::nullopt;
  secret.assign(line.substr(pw_begin, pw_end - pw_begin));
  std::string out(line.substr(0, pw_begin));
  out.append(kPasswordMask);
  out.append(line.substr(pw_end));
  return out;
}

std::string unmask_login_password(std::string_view line, std::string_view secret) {
  constexpr std::string_view kHead = "connect ";
  if (secret.empty() || line.substr(0, kHead.size()) != kHead) return std::string(line);
  const auto name_end = line.find(' ', kHead.size());
  if (name_end == std::string_view::npos) return std::string(line);
  const auto pw_begin = name_end + 1;
  if (line.substr(pw_begin, kPasswordMask.size()) != kPasswordMask) return std::string(line);
  const auto after = pw_begin + kPasswordMask.size();
  if (after != line.size() && line[after] != ' ') return std::string(line);
  std::string out(line.substr(0, pw_begin));
  out.append(secret);
  out.append(line.substr(after));
  return out;
}

std::string display_name(std::string_view wire_name) {
  std::string s(wire_name);
  for (char& c : s)
    if (c == '|') c = ' ';
  return s;
}

}  // namespace furn::wire
