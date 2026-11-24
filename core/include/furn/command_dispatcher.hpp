#pragma once
// Chat-command routing ("@modls", "@afk away", ...). Replaces the hand-written chain of
// on_command() calls in the original core with a registry.
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace furn {

class CommandDispatcher {
 public:
  using Args = std::vector<std::string>;
  /// Return true if the command was handled.
  using Handler = std::function<bool(const Args&)>;
  using Id = std::uint64_t;

  /// Registers a handler for `name` (case-insensitive). An empty name matches every command
  /// (used for legacy modules that parse their own commands).
  Id add(std::string name, Handler handler);
  bool remove(Id id) noexcept;

  /// Splits and dispatches a command (without the prefix). Every matching handler runs;
  /// returns true if at least one handled it.
  bool dispatch(std::string_view command_line) const;

  struct SpeechClass {
    enum class Kind { Plain, Command, EscapedSpeech } kind = Kind::Plain;
    std::string payload;  ///< Command text, or the speech to say (for EscapedSpeech).
  };
  /// Classifies something the player typed/said. With prefix "@": "@foo" is a command,
  /// "@@hi" is the speech "@hi" (the doubled prefix escapes it), anything else is plain.
  [[nodiscard]] static SpeechClass classify_speech(std::string_view message, std::string_view prefix);

  /// Same as classify_speech() but for a raw client->server line. Spoken text goes over the wire as
  /// `"<message>`, so only lines starting with a double quote can be commands. For EscapedSpeech the
  /// payload is the rewritten wire line (`"@hi`); for Command it is the command text; other lines
  /// (movement, whispers, ...) are Plain.
  [[nodiscard]] static SpeechClass classify_wire_line(std::string_view line, std::string_view prefix);

 private:
  struct Entry {
    Id id;
    std::string name;
    Handler fn;
  };
  std::vector<Entry> entries_;
  Id next_ = 0;
};

}  // namespace furn
