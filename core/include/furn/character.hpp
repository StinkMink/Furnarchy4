#pragma once
// Furcadia character INI files and the login lines that carry a character to the server.
//
// A character INI is "V1.6 / V2.0 / V3.0 character" on the first line, then Key=Value lines (Colors, Name, Password, Desc, Logins,
// LastLogin and, from client 027, the AFK/auto-response keys). Names use '|' for spaces, as on the wire.
//
// The client's login (client -> server) is one line:   connect <name> <password> <machine id...>
// and, once logged in, the client sends:                color <colors><gsd>     and     desc <text>
// (colors are "t" + 10 colour digits + 3 gender/species/digo digits, each digit a base-220 character: value + 35).
// Curses hands a character to the client by (1) giving Furcadia.exe the INI path and, as a backup, (2) rewriting these lines.
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace furn::character {

struct Character {
  std::filesystem::path file;  ///< where it was read from / will be written
  std::string header = "V3.0 character";
  std::string name, password, desc, colors;  ///< wire form; name has '|' for spaces
  long logins = 0;
  long last_login = 0;
  std::vector<std::pair<std::string, std::string>> extra;  ///< every other key, in file order (kept when saving)

  /// "Bad Wolf" for display ('|' -> ' ').
  [[nodiscard]] std::string display_name() const;
  [[nodiscard]] std::string extra_get(std::string_view key) const;
  void extra_set(std::string_view key, std::string_view value);
};

/// True for the first line of a character file.
[[nodiscard]] bool is_character_header(std::string_view line);
/// Parses a whole file's text. nullopt if the header is wrong.
[[nodiscard]] std::optional<Character> parse(std::string_view text);
/// Always written as V3.0. Unknown keys are kept.
[[nodiscard]] std::string serialize(const Character& c);
[[nodiscard]] std::optional<Character> load(const std::filesystem::path& file);
bool save(const Character& c, std::string* error = nullptr);
/// All character INIs found directly inside `folders`, sorted by name.
[[nodiscard]] std::vector<Character> scan(const std::vector<std::filesystem::path>& folders);
/// A blank new character with the V027 keys present.
[[nodiscard]] Character blank(const std::filesystem::path& file);

// ---- colour codes ----------------------------------------------------------------------------------------------
inline constexpr int kColorCount = 10, kGsdCount = 3;
/// Old-style codes (no leading t/u/v, <= 13 chars, digits are char-' ') become "t" + base-220 digits. Others are unchanged.
[[nodiscard]] std::string normalize_colors(std::string_view colors);
/// The 13 digit values of a "t" code (10 colours then gender, species, digo); empty if it is not a usable code.
[[nodiscard]] std::vector<int> color_digits(std::string_view colors);
[[nodiscard]] std::string make_colors(const std::vector<int>& digits);  ///< "t" + 13 digits
[[nodiscard]] bool colors_valid(std::string_view colors);

// ---- login lines -----------------------------------------------------------------------------------------------
struct ConnectLine {
  std::string name, password;
  std::vector<std::string> rest;  ///< machine id and anything else, as separate words
};
[[nodiscard]] std::optional<ConnectLine> parse_connect(std::string_view line);
[[nodiscard]] std::string build_connect(const ConnectLine& c);
/// The client's connect line with name and password swapped for the character's; everything after them is kept.
[[nodiscard]] std::string rewrite_connect(const ConnectLine& original, const Character& c);
[[nodiscard]] std::string color_line(const Character& c);  ///< "color t..."
[[nodiscard]] std::string desc_line(const Character& c);   ///< "desc ..."
/// Same player? ('|' and ' ' are equal, case ignored.)
[[nodiscard]] bool same_name(std::string_view a, std::string_view b);
/// What the log may say about a connect line: never the password, only lengths and word counts.
[[nodiscard]] std::string redacted(const ConnectLine& c);

/// First argument that names a readable character INI (command line without the program name).
[[nodiscard]] std::optional<std::filesystem::path> find_ini_argument(const std::vector<std::string>& args);


// ---- the login handshake ---------------------------------------------------------------------------------------
/// What to do with one line the client sends while logging in.
struct LoginAction {
  enum class Kind { None, Replace, Cancel } kind = Kind::None;
  std::string text;  ///< the replacement line (Replace)
  std::string note;  ///< for the log: never contains a password
};

/// Makes sure the server sees the chosen character: the client's connect/color/desc lines are compared with the character and
/// replaced when they differ. With a command-line INI the client normally sends the right lines already and nothing changes.
class LoginHandshake {
 public:
  /// `enforce` false: the client was given the INI itself (it sends the right lines); only report what it sends, change nothing.
  /// `enforce` true: the character was picked after the client started; replace name/password/colours/description when they differ.
  void set_target(Character c, bool enforce = true) { target_ = std::move(c); enforce_ = enforce; }
  void clear_target() { target_.reset(); }
  [[nodiscard]] bool has_target() const { return target_.has_value(); }
  [[nodiscard]] const Character* target() const { return target_ ? &*target_ : nullptr; }
  /// The most recent connect line the client produced (for the in-client screen to build on).
  [[nodiscard]] const std::optional<ConnectLine>& client_connect() const { return client_connect_; }

  /// Call for every line the client sends. The first line of each kind explains itself in `note`; repeats stay quiet.
  [[nodiscard]] LoginAction on_client_line(std::string_view line);

 private:
  std::optional<Character> target_;
  std::optional<ConnectLine> client_connect_;
  bool enforce_ = true;
  bool noted_connect_ = false, noted_color_ = false, noted_desc_ = false;
};

}  // namespace furn::character
