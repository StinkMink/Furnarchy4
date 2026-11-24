#pragma once
// Parlor: game rules with no I/O, so they can be tested. Trivia question files and answer matching, the hangman
// game (join window, turns), coin / cards / tarot, and score tables.
#include <algorithm>
#include <cstdint>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "tarot_data.hpp"

namespace parlor {

// ---- text helpers -------------------------------------------------------------------------------------
inline std::string lower(std::string s) {
  for (auto& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
  return s;
}
inline std::string trim(const std::string& s) {
  const auto b = s.find_first_not_of(" \t\r\n");
  if (b == std::string::npos) return {};
  return s.substr(b, s.find_last_not_of(" \t\r\n") - b + 1);
}
/// Player names compare ignoring case; '|' and ' ' are the same.
inline std::string norm_name(const std::string& n) {
  std::string o;
  for (char c : n) o += c == '|' ? ' ' : c;
  return lower(trim(o));
}
inline std::vector<std::string> split_words(const std::string& s) {
  std::vector<std::string> v;
  std::istringstream in(s);
  for (std::string w; in >> w;) v.push_back(w);
  return v;
}

/// Small deterministic generator (xorshift), seeded by the module from the clock. pick(n) is in [0, n).
class Rng {
 public:
  explicit Rng(std::uint32_t seed = 2463534242u) : s_(seed ? seed : 1u) {}
  std::uint32_t next() { s_ ^= s_ << 13; s_ ^= s_ >> 17; s_ ^= s_ << 5; return s_; }
  unsigned pick(unsigned n) { return n ? next() % n : 0; }
  void seed(std::uint32_t v) { s_ = v ? v : 1u; }
 private:
  std::uint32_t s_;
};

// ---- trivia -------------------------------------------------------------------------------------------
struct Question {
  std::string q, hint;
  std::vector<std::string> answers;
};
struct QuestionFile {
  std::vector<Question> questions;
  std::vector<std::string> problems;
};

/// Reads the Q: / A: / H: format (see trivia/example.txt).
inline QuestionFile parse_questions(const std::string& text) {
  QuestionFile out;
  Question cur;
  bool open = false;
  int cur_line = 0;
  const auto flush = [&] {
    if (!open) return;
    if (cur.answers.empty()) out.problems.push_back("Line " + std::to_string(cur_line) + ": \"" + cur.q.substr(0, 40) + "\" has no A: line, skipped.");
    else out.questions.push_back(cur);
    cur = Question{};
    open = false;
  };
  std::istringstream in(text);
  int n = 0;
  for (std::string raw; std::getline(in, raw);) {
    ++n;
    if (n == 1 && raw.size() >= 3 && raw.compare(0, 3, "\xEF\xBB\xBF") == 0) raw.erase(0, 3);
    const std::string line = trim(raw);
    if (line.empty() || line[0] == '#') continue;
    const auto colon = line.find(':');
    const std::string key = colon == std::string::npos ? "" : lower(trim(line.substr(0, colon)));
    const std::string val = colon == std::string::npos ? "" : trim(line.substr(colon + 1));
    const bool is_q = key == "q" || key == "question", is_a = key == "a" || key == "answer", is_h = key == "h" || key == "hint";
    if (!is_q && !is_a && !is_h) { out.problems.push_back("Line " + std::to_string(n) + ": not understood (\"" + line.substr(0, 30) + "\"), ignored."); continue; }
    if (is_q) {
      flush();
      if (val.empty()) { out.problems.push_back("Line " + std::to_string(n) + ": empty question."); continue; }
      cur = Question{};
      for (char c : val) if (c != '<' && c != '>') cur.q += c;
      open = true;
      cur_line = n;
    } else if (!open) {
      out.problems.push_back("Line " + std::to_string(n) + ": " + (is_a ? "an answer" : "a hint") + " before any question, ignored.");
    } else if (is_a) {
      std::size_t from = 0;
      while (from <= val.size()) {
        const auto slash = val.find('/', from);
        const std::string a = trim(val.substr(from, slash == std::string::npos ? std::string::npos : slash - from));
        if (!a.empty()) cur.answers.push_back(a);
        if (slash == std::string::npos) break;
        from = slash + 1;
      }
    } else {
      for (char c : val) if (c != '<' && c != '>') cur.hint += c;
      cur.hint = cur.hint.substr(0, 120);
    }
  }
  flush();
  return out;
}

/// Lower-case letters and digits only, single spaces, no a / an / the.
inline std::string norm_answer(const std::string& s) {
  std::string t;
  for (char c : s) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    t += ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) ? c : ' ';
  }
  std::string out;
  for (const auto& w : split_words(t)) {
    if (w == "a" || w == "an" || w == "the") continue;
    out += (out.empty() ? "" : " ") + w;
  }
  return out;
}
/// Does a chat message contain one of the answers? Long answers may sit inside a longer reply as whole words;
/// short ones (under 4 letters) only count when the reply is at most three words.
inline bool answer_matches(const std::string& message, const std::vector<std::string>& answers) {
  const std::string m = norm_answer(message);
  if (m.empty()) return false;
  for (const auto& a : answers) {
    const std::string n = norm_answer(a);
    if (n.empty()) continue;
    if (m == n) return true;
    const bool inside = (" " + m + " ").find(" " + n + " ") != std::string::npos;
    if (n.size() >= 4 ? inside : (inside && split_words(m).size() <= 3)) return true;
  }
  return false;
}
/// "_ a _ i s" style hint: a third of the letters shown.
inline std::string auto_hint(const std::string& answer) {
  const std::string s = lower(answer);
  int letters = 0;
  for (char c : s) if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) ++letters;
  const int show = std::max(1, letters / 3);
  int shown = 0;
  std::string out;
  for (std::size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    const bool alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    if (!alnum) out += c;
    else if (shown < show && i % 3 == 0) { out += c; ++shown; }
    else out += '_';
    if (i + 1 < s.size()) out += ' ';
  }
  return out;
}

// ---- score tables ---------------------------------------------------------------------------------------
struct Score { std::string name; int points = 0; };
using Scores = std::map<std::string, Score>;  // key = norm_name
inline void add_point(Scores& s, const std::string& name, int n = 1) {
  auto& e = s[norm_name(name)];
  e.name = name;
  e.points += n;
}
inline std::vector<Score> ranked(const Scores& s) {
  std::vector<Score> v;
  for (const auto& [k, e] : s) v.push_back(e);
  std::sort(v.begin(), v.end(), [](const Score& a, const Score& b) { return a.points != b.points ? a.points > b.points : norm_name(a.name) < norm_name(b.name); });
  return v;
}
inline std::string serialize_scores(const Scores& s) {
  std::ostringstream o;
  for (const auto& e : ranked(s)) o << e.points << '\t' << e.name << '\n';
  return o.str();
}
inline Scores parse_scores(const std::string& t) {
  Scores s;
  std::istringstream in(t);
  for (std::string l; std::getline(in, l);) {
    while (!l.empty() && (l.back() == '\r' || l.back() == '\n')) l.pop_back();
    const auto tab = l.find('\t');
    if (tab == std::string::npos || tab + 1 >= l.size()) continue;
    const int n = std::atoi(l.substr(0, tab).c_str());
    if (n > 0) add_point(s, l.substr(tab + 1), n);
  }
  return s;
}
/// "1. Bob 3   2. Ann 2" for the top `n`.
inline std::string board(const Scores& s, std::size_t n) {
  std::string o;
  std::size_t i = 0;
  for (const auto& e : ranked(s)) {
    if (i++ >= n) break;
    o += (o.empty() ? "" : "   ") + std::to_string(i) + ". " + e.name + " " + std::to_string(e.points);
  }
  return o;
}

// ---- hangman ----------------------------------------------------------------------------------------------
/// Join window, then turns: a random joined player goes first; the turn stays with a player until they guess wrong,
/// then moves to the next player. Only joined players' guesses count, and only on their own turn.
class Hangman {
 public:
  enum class Phase { Idle, Lobby, Playing };
  enum class Kind { Ignored, Repeat, Hit, Miss, Won, Lost };
  struct Result {
    Kind kind = Kind::Ignored;
    char letter = 0;
    std::string guess;  ///< a wrong whole-word guess
    std::string who;    ///< the guesser
    std::string next;   ///< whose turn it is now (after a miss)
  };

  [[nodiscard]] Phase phase() const { return phase_; }
  [[nodiscard]] const std::string& word() const { return word_; }
  [[nodiscard]] int max_wrong() const { return max_wrong_; }
  [[nodiscard]] const std::vector<std::string>& players() const { return players_; }
  [[nodiscard]] const std::vector<char>& wrong() const { return wrong_; }
  [[nodiscard]] std::string current() const { return phase_ == Phase::Playing && !players_.empty() ? players_[turn_] : std::string(); }

  void open_lobby(const std::string& word, int max_wrong) {
    word_ = lower(word);
    max_wrong_ = std::max(3, max_wrong);
    right_.clear();
    wrong_.clear();
    extra_misses_ = 0;
    players_.clear();
    turn_ = 0;
    phase_ = Phase::Lobby;
  }
  /// Only while the lobby is open. False if already joined or the game has started.
  bool join(const std::string& name) {
    if (phase_ != Phase::Lobby || name.empty() || is_joined(name)) return false;
    players_.push_back(name);
    return true;
  }
  [[nodiscard]] bool is_joined(const std::string& name) const {
    const auto k = norm_name(name);
    return std::any_of(players_.begin(), players_.end(), [&](const std::string& p) { return norm_name(p) == k; });
  }
  /// Closes the lobby. `pick` is any random number: it chooses who goes first. False if nobody joined.
  bool begin(unsigned pick) {
    if (phase_ != Phase::Lobby || players_.empty()) return false;
    turn_ = pick % players_.size();
    phase_ = Phase::Playing;
    return true;
  }
  void stop() { phase_ = Phase::Idle; }

  [[nodiscard]] std::string shown() const {
    std::string o;
    for (std::size_t i = 0; i < word_.size(); ++i) { o += right_.count(word_[i]) ? word_[i] : '_'; if (i + 1 < word_.size()) o += ' '; }
    return o;
  }
  [[nodiscard]] std::string status() const {
    std::string w;
    for (char c : wrong_) w += (w.empty() ? "" : " ") + std::string(1, c);
    return shown() + "   wrong: " + (w.empty() ? "none" : w) + " (" + std::to_string(max_wrong_ - misses()) + " left)";
  }

  /// `text` is what the player said: one letter, the bare answer, or "guess WORD" / "word WORD" (a wrong bare word is ignored; a wrong "guess WORD" costs a miss).
  Result guess(const std::string& who, const std::string& text) {
    Result r;
    r.who = who;
    if (phase_ != Phase::Playing || !is_joined(who) || norm_name(who) != norm_name(current())) return r;
    std::string t = lower(trim(text));
    while (!t.empty() && (t.back() == '.' || t.back() == '!' || t.back() == '?' || t.back() == ',')) t.pop_back();
    bool is_word = false;
    for (const char* lead : {"guess ", "word ", "the word is "})
      if (t.rfind(lead, 0) == 0) { t = trim(t.substr(std::string(lead).size())); is_word = true; break; }
    if (!is_word) {
      if (t.size() >= 3 && t == word_) { phase_ = Phase::Idle; r.kind = Kind::Won; return r; }  // the bare answer wins
      if (t.size() != 1 || t[0] < 'a' || t[0] > 'z') return r;
      const char c = t[0];
      r.letter = c;
      if (right_.count(c) || std::find(wrong_.begin(), wrong_.end(), c) != wrong_.end()) { r.kind = Kind::Repeat; return r; }
      if (word_.find(c) != std::string::npos) {
        right_.insert(c);
        if (std::all_of(word_.begin(), word_.end(), [&](char x) { return right_.count(x) > 0; })) { phase_ = Phase::Idle; r.kind = Kind::Won; return r; }
        r.kind = Kind::Hit;
        return r;
      }
      wrong_.push_back(c);
      return miss(r);
    }
    if (t.size() < 3 || t.find_first_not_of("abcdefghijklmnopqrstuvwxyz") != std::string::npos) return r;
    if (t == word_) { phase_ = Phase::Idle; r.kind = Kind::Won; return r; }
    r.guess = t;
    ++extra_misses_;
    return miss(r);
  }

 private:
  [[nodiscard]] int misses() const { return static_cast<int>(wrong_.size()) + extra_misses_; }
  Result miss(Result r) {
    if (misses() >= max_wrong_) { phase_ = Phase::Idle; r.kind = Kind::Lost; return r; }
    turn_ = (turn_ + 1) % players_.size();  // the turn moves on after a wrong guess
    r.next = players_[turn_];
    r.kind = Kind::Miss;
    return r;
  }
  Phase phase_ = Phase::Idle;
  std::string word_;
  int max_wrong_ = 7, extra_misses_ = 0;
  std::set<char> right_;
  std::vector<char> wrong_;
  std::vector<std::string> players_;
  std::size_t turn_ = 0;
};

// ---- coin, cards, tarot ----------------------------------------------------------------------------------
inline std::vector<std::string> fresh_deck(bool jokers) {
  static const char* ranks[] = {"Ace", "2", "3", "4", "5", "6", "7", "8", "9", "10", "Jack", "Queen", "King"};
  static const char* suits[] = {"Spades", "Hearts", "Diamonds", "Clubs"};
  std::vector<std::string> d;
  for (const char* s : suits) for (const char* r : ranks) d.push_back(std::string(r) + " of " + s);
  if (jokers) { d.push_back("Joker"); d.push_back("Joker"); }
  return d;
}
inline void shuffle(std::vector<std::string>& d, Rng& rng) {
  for (std::size_t i = d.size(); i > 1; --i) std::swap(d[i - 1], d[rng.pick(static_cast<unsigned>(i))]);
}
struct TarotCard { std::string name, upright, reversed; };
inline std::vector<TarotCard> tarot_deck() {
  std::vector<TarotCard> v;
  for (const auto& m : data::kMajor) v.push_back({m.name, m.up, m.rev});
  for (const auto& s : data::kSuits)
    for (const auto& r : data::kRanks)
      v.push_back({std::string(r.name) + " of " + s.name, std::string(r.meaning) + " in matters of " + s.meaning,
                   std::string(r.meaning) + " blocked or turned inward, in matters of " + s.meaning});
  return v;
}
inline const std::vector<std::string>& spread(int n) {
  static const std::vector<std::string> one = {"Your card"}, three = {"Past", "Present", "Future"},
                                        five = {"Situation", "Challenge", "Past", "Future", "Outcome"}, none;
  return n == 1 ? one : n == 3 ? three : n == 5 ? five : none;
}
inline const std::vector<std::string>& eight_ball_answers() {
  static const std::vector<std::string> a = {
      "It is certain.", "It is decidedly so.", "Without a doubt.", "Yes, definitely.", "You may rely on it.", "As I see it, yes.", "Most likely.",
      "Outlook good.", "Yes.", "Signs point to yes.", "Reply hazy, try again.", "Ask again later.", "Better not tell you now.", "Cannot predict now.",
      "Concentrate and ask again.", "Don't count on it.", "My reply is no.", "My sources say no.", "Outlook not so good.", "Very doubtful."};
  return a;
}

}  // namespace parlor
