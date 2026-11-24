#include "furn/command_dispatcher.hpp"

#include <algorithm>

#include "furn/text.hpp"

namespace furn {

CommandDispatcher::Id CommandDispatcher::add(std::string name, Handler handler) {
  entries_.push_back({++next_, text::to_lower(name), std::move(handler)});
  return next_;
}

bool CommandDispatcher::remove(Id id) noexcept {
  const auto it = std::find_if(entries_.begin(), entries_.end(), [id](const Entry& e) { return e.id == id; });
  if (it == entries_.end()) return false;
  entries_.erase(it);
  return true;
}

bool CommandDispatcher::dispatch(std::string_view command_line) const {
  const Args args = text::split_args(command_line);
  if (args.empty()) return false;
  const std::string name = text::to_lower(args.front());
  bool handled = false;
  // Copy: handlers may register/unregister commands while running.
  const auto snapshot = entries_;
  for (const auto& e : snapshot)
    if (e.name.empty() || e.name == name) handled |= e.fn(args);
  return handled;
}

CommandDispatcher::SpeechClass CommandDispatcher::classify_speech(std::string_view message,
                                                                  std::string_view prefix) {
  SpeechClass out;
  if (prefix.empty() || message.substr(0, prefix.size()) != prefix) return out;
  const std::string_view rest = message.substr(prefix.size());
  if (rest.substr(0, prefix.size()) == prefix) {
    out.kind = SpeechClass::Kind::EscapedSpeech;
    out.payload = std::string(rest);  // one prefix remains in the spoken text
  } else {
    out.kind = SpeechClass::Kind::Command;
    out.payload = std::string(rest);
  }
  return out;
}

CommandDispatcher::SpeechClass CommandDispatcher::classify_wire_line(std::string_view line,
                                                                    std::string_view prefix) {
  // Spoken text is `"message`. Be tolerant: a bare prefix at the start (no quote) is also treated as
  // speech, because no other client->server line begins with the command prefix.
  const bool quoted = !line.empty() && line.front() == '"';
  if (!quoted && (prefix.empty() || line.substr(0, prefix.size()) != prefix)) return {};
  SpeechClass sc = classify_speech(quoted ? line.substr(1) : line, prefix);
  if (quoted && sc.kind == SpeechClass::Kind::EscapedSpeech) sc.payload.insert(sc.payload.begin(), '"');
  return sc;
}

}  // namespace furn
