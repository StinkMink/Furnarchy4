#pragma once
// Description tags: short strings (e.g. "[AFF 0h,5m]") that modules append to the player's
// description. The client sends `desc <text>` itself at login and whenever the description is
// edited, so we remember that base text, append the tags to every outgoing desc line, and
// re-send a desc line whenever a tag changes.
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace furn {

class DescTags {
 public:
  using Id = int;

  [[nodiscard]] Id add();                          ///< Registers a new, empty tag.
  /// Text this tag writes looks like prefix + anything + suffix. When the base description is learned from the
  /// server (account logins keep the description server-side, so an old run's tag may still be in it) every such
  /// run is removed from it. An empty suffix removes just the prefix.
  void set_strip(Id id, std::string prefix, std::string suffix);
  [[nodiscard]] std::string strip_all(std::string text) const;
  [[nodiscard]] bool has_tags() const;             ///< any tag currently non-empty
  /// Learns the base from the server's copy of the description (look at yourself) if no base is known yet.
  /// Returns the `desc` line to send (base + tags) when there are tags to publish.
  [[nodiscard]] std::optional<std::string> learn_base(std::string_view server_text);
  /// Returns the line to send (`desc <base> <tags>`) if the visible result changed, else nullopt.
  [[nodiscard]] std::optional<std::string> set(Id id, std::string_view text);
  [[nodiscard]] std::optional<std::string> remove(Id id);

  /// Feed every client->server line. If it is a desc/chdesc line the base is remembered and the
  /// rewritten line (tags appended) is returned.
  [[nodiscard]] std::optional<std::string> on_outbound(std::string_view line);

  /// A long description (kept per character by a module) that replaces the short one the client sends at login (`desc`, not
  /// `chdesc`). "" = none. The client's own text is still remembered, so clearing it can put that back.
  void set_long(std::string text) { long_ = std::move(text); }
  [[nodiscard]] const std::string& long_text() const noexcept { return long_; }
  /// Sends `text` as the description now (tags appended). Nullopt while the player's description is not known yet.
  [[nodiscard]] std::optional<std::string> apply_base(std::string_view text);
  /// After set_long(): the line that makes the long description (or, once cleared, the client's own) take effect now.
  [[nodiscard]] std::optional<std::string> apply_long_now();

  [[nodiscard]] std::string compose() const;       ///< base + " " + tags (non-empty ones)
  [[nodiscard]] const std::string& base() const noexcept { return base_; }
  [[nodiscard]] bool has_base() const noexcept { return has_base_; }
  /// Forget the base description (call on disconnect); tags stay registered.
  void forget_base() { base_.clear(); client_.clear(); has_base_ = false; }
  void reset() { tags_.clear(); base_.clear(); has_base_ = false; next_ = 0; }

 private:
  std::optional<std::string> refresh(const std::string& before);
  std::map<Id, std::string> tags_;
  std::map<Id, std::pair<std::string, std::string>> strips_;
  std::string base_, long_, client_;
  bool has_base_ = false;
  bool last_change_ = false;
  Id next_ = 0;
};

}  // namespace furn
