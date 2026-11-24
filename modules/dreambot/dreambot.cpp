// Dream Bot: a helper for dream owners. Authorized staff can whisper "Ban NAME reason" to keep someone out (the bot ejects
// them now and whenever they arrive, and banishes repeat visitors), the bot can greet arrivals, and it can summon a stored
// list of names. Everything it does is written to dreambot.log.
// Right-click the icon for the settings window.
// Commands: dbot [settings|status|ban|unban|list|staff add|staff del|greeter on|off|roster|summon all|summon NAME|summon stop|log|reload|open]
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>

#include <algorithm>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "../chatlog/chatlog_logic.hpp"
#include "dreambot_logic.hpp"
#include "furn/ui_theme.hpp"
#include "furn/module.hpp"
#include "furn/wire.hpp"

namespace fs = std::filesystem;
using namespace dreambot;

namespace {
constexpr const char* kClass = "FurnDreamBotWindow";
enum {
  ID_TAB = 100, ID_STATUS, ID_SAVE,
  LB_STAFF = 110, ED_STAFF, BT_STAFF_ADD, BT_STAFF_DEL, LB_BAN, ED_BANNAME, ED_BANREASON, BT_BAN, BT_UNBAN, ED_BANISH, ED_MAXHOUR, CK_REPLY,
  CK_GREETER = 130, CB_GREETFOR, CK_SKIPSTAFF, CK_EMOTE, ED_DELAY, ED_COOLDOWN, ED_MAXMIN, ED_REGRACE, ED_GREET, ED_GREETBACK, ED_GREETLIST,
  CK_AUTOSUM = 150, CB_SUMFOR, CK_ROSTERAUTO, CK_ROSTERWHO, LB_ROSTER, BT_ROSTER, BT_SUMALL, BT_SUMSTOP, BT_ROSTERCLR, ED_SUMNAME, BT_SUMONE,
  ED_LOG = 170, BT_OPEN, BT_README
};
LRESULT CALLBACK wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l);
LRESULT CALLBACK readme_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_SIZE: MoveWindow(GetDlgItem(h, 1), 0, 0, LOWORD(l), HIWORD(l), TRUE); return 0;
    case WM_CLOSE: DestroyWindow(h); return 0;
    default: return DefWindowProcA(h, m, w, l);
  }
}
std::string sk(const std::string& n) { return furn::protocol::make_shortname(n); }
std::vector<std::string> read_lines(const fs::path& p) {
  std::vector<std::string> v;
  std::ifstream f(p, std::ios::binary);
  for (std::string l; std::getline(f, l);) {
    while (!l.empty() && (l.back() == '\r' || l.back() == '\n')) l.pop_back();
    if (!l.empty() && l[0] != '#') v.push_back(l);
  }
  return v;
}
void write_lines(const fs::path& p, const std::vector<std::string>& v, const char* head = nullptr) {
  std::ofstream f(p, std::ios::trunc | std::ios::binary);
  if (head) f << "# " << head << "\r\n";
  for (const auto& l : v) f << l << "\r\n";
}
std::string stamp(std::time_t t) {
  char b[32];
  std::tm tmv{};
  localtime_s(&tmv, &t);
  std::strftime(b, sizeof b, "%m/%d %H:%M:%S", &tmv);
  return b;
}
bool is_chat(chatlog::Kind k) { return k == chatlog::Kind::Say || k == chatlog::Kind::Emote || k == chatlog::Kind::Whisper || k == chatlog::Kind::Roll; }
}  // namespace

struct BanInfo {
  std::string name, by, reason;
  std::time_t t = 0;
  int attempts = 0;
  bool banished = false;
};

class DreamBot;
static DreamBot* g_bot = nullptr;

class DreamBot final : public furn::Module {
 public:
  explicit DreamBot(const FurnHost& h) : Module(h) { g_bot = this; }
  ~DreamBot() override { g_bot = nullptr; }

  void on_start() override {
    register_command("dbot");
    dir_ = fs::path(data_dir()) / "dreambot";
    std::error_code ec;
    fs::create_directories(dir_, ec);
    load();
  }
  void on_enable(bool e) override { enabled_ = e; }
  void on_configure() override { open_window(); }
  void on_logged_in() override { reset_view(); }
  void on_disconnected() override { here_.clear(); gone_.clear(); }
  void on_stop() override { flush_seen(); if (readme_ && IsWindow(readme_)) DestroyWindow(readme_); if (win_ && IsWindow(win_)) DestroyWindow(win_); }

  void on_inbound(const FurnLine& line) override {
    if (!enabled_ || line.origin != FURN_ORIGIN_WIRE || !line.text || !line.text[0]) return;
    const std::string_view t = line.text;
    if (t.rfind("]c", 0) == 0) {  // a new map: the avatars that follow were already here
      if (clock_ - last_map_ms_ > 1500 || last_map_ms_ == 0) { reset_view(); }
      last_map_ms_ = clock_;
      return;
    }
    if (t.rfind("]q ", 0) == 0) {
      if (const auto key = chatlog::q_key(t); !key.empty()) tracker_.on_q(key, clock_);
      return;
    }
    if (t[0] != '(') return;
    if (const auto owner = chatlog::parse_dream_owner(t)) { tracker_.on_owner(*owner, clock_); return; }
    if (line.revision != FURN_REV_DRAFT) return;  // each line arrives once per revision; act on one of them
    const auto e = chatlog::classify(t, player_name());
    if (!e) return;
    if (e->kind == chatlog::Kind::System) {
      check_who(*e, t);
      check_join(*e, t);
      return;
    }
    if (!is_chat(e->kind) || e->who.empty() || e->who.rfind("You ->", 0) == 0) return;
    if (sk(e->who) == sk(player_name()) || e->who == "You") return;
    if (is_banned(e->who) && !is_banished(e->who)) eject(e->who, "spoke while banned", false);
    if (e->kind == chatlog::Kind::Whisper) handle_whisper(e->who, e->text);
  }

  void on_tick(unsigned ms) override {
    if (!enabled_) return;
    clock_ += ms;
    pump();
    poll_ms_ += ms;
    if (poll_ms_ >= 400) { poll_ms_ = 0; poll_view(); }
    if (clock_ - last_sweep_ >= 20000) { last_sweep_ = clock_; sweep(); }
    if (seen_dirty_ && clock_ - last_seen_save_ >= 10000) flush_seen();
    if (win_ && IsWindow(win_) && page_ == 3 && log_shown_ != events_.size() + log_base_) fill_log();
  }
  // called from the window procedure
  void window_command(int id) { handle_window(id); }
  void window_setting_changed() { if (!win_) return; read_window(); save_settings(); set_status("Saved."); }
  void window_page_changed() { show_page(static_cast<int>(SendDlgItemMessageA(win_, ID_TAB, TCM_GETCURSEL, 0, 0))); }
  void window_closed() { win_ = nullptr; }

  bool on_command(const std::vector<std::string_view>& a) override {
    if (a.empty() || a[0] != "dbot") return false;
    std::string t;
    for (std::size_t i = 1; i < a.size(); ++i) {
      const std::string w(a[i]);
      t += (t.empty() ? "" : " ") + (w.find(' ') != std::string::npos ? "\"" + w + "\"" : w);  // keep a quoted name together
    }
    command(t);
    return true;
  }

 private:
  // ---------- tiny helpers ----------
  const std::string& dream_name() const { return tracker_.current(); }
  void say(const std::string& s) { explain(furn::text::escape_markup(s)); }
  bool is_staff(const std::string& n) const { const auto k = sk(n); return !k.empty() && std::any_of(staff_.begin(), staff_.end(), [&](const std::string& s) { return sk(s) == k; }); }
  BanInfo* find_ban(const std::string& n) { const auto k = sk(n); for (auto& b : banned_) if (sk(b.name) == k) return &b; return nullptr; }
  bool is_banned(const std::string& n) { return !sk(n).empty() && find_ban(n) != nullptr; }
  bool is_banished(const std::string& n) { const auto* b = find_ban(n); return b && b->banished; }
  bool is_me(const std::string& n) const { return !sk(n).empty() && sk(n) == sk(player_name()); }

  void log(const std::string& text) {
    const std::string line = "[" + stamp(std::time(nullptr)) + "] " + clean(text).substr(0, 300);
    events_.push_back(line);
    if (events_.size() > 300) { events_.pop_front(); ++log_base_; }
    std::ofstream f(dir_ / "dreambot.log", std::ios::app | std::ios::binary);
    if (f) f << line << "\r\n";
  }

  // ---------- files ----------
  void load() {
    staff_ = read_lines(dir_ / "staff.txt");
    greetings_ = read_lines(dir_ / "greetings.txt");
    greetings_back_ = read_lines(dir_ / "greetings_back.txt");
    greet_list_ = read_lines(dir_ / "greetlist.txt");
    banned_.clear();
    for (const auto& l : read_lines(dir_ / "banned.txt")) {
      std::vector<std::string> p;
      std::size_t from = 0;
      for (int i = 0; i < 5; ++i) {
        const auto tab = l.find('\t', from);
        if (tab == std::string::npos) break;
        p.push_back(l.substr(from, tab - from));
        from = tab + 1;
      }
      BanInfo b;
      if (p.size() == 5) {
        b.name = p[0]; b.by = p[1]; b.t = static_cast<std::time_t>(std::atoll(p[2].c_str())); b.attempts = std::atoi(p[3].c_str()); b.banished = p[4] == "1"; b.reason = l.substr(from);
      } else {
        b.name = clean(l);  // a plain name typed into banned.txt by hand
        b.by = "settings file";
      }
      if (!b.name.empty()) banned_.push_back(b);
    }
    roster_.clear();
    roster_time_ = 0;
    for (const auto& l : read_lines(dir_ / "roster.txt")) {
      if (l.rfind("time=", 0) == 0) roster_time_ = static_cast<std::time_t>(std::atoll(l.c_str() + 5));
      else roster_.push_back(l);
    }
    seen_.clear();
    for (const auto& l : read_lines(dir_ / "seen.txt")) {
      const auto tab = l.find('\t');
      if (tab != std::string::npos) seen_[l.substr(0, tab)] = static_cast<std::time_t>(std::atoll(l.c_str() + tab + 1));
    }
    std::ifstream s(dir_ / "settings.ini");
    for (std::string l; std::getline(s, l);) {
      while (!l.empty() && l.back() == '\r') l.pop_back();
      const auto eq = l.find('=');
      if (eq == std::string::npos) continue;
      const std::string k = l.substr(0, eq), v = l.substr(eq + 1);
      const int n = std::atoi(v.c_str());
      const bool b = v != "0";
      if (k == "greeter") greeter_ = b;
      else if (k == "greetfor") greet_for_ = v;
      else if (k == "skipstaff") skip_staff_ = b;
      else if (k == "cooldown") cooldown_min_ = std::clamp(n, 0, 1440);
      else if (k == "maxperminute") greet_max_ = std::clamp(n, 1, 30);
      else if (k == "delay") greet_delay_ = std::clamp(n, 0, 60);
      else if (k == "emote") greet_emote_ = b;
      else if (k == "regrace") regrace_ = std::clamp(n, 5, 3600);
      else if (k == "banishafter") banish_after_ = std::clamp(n, 0, 100);
      else if (k == "maxbansperhour") max_bans_hour_ = std::clamp(n, 1, 200);
      else if (k == "reply") reply_on_ = b;
      else if (k == "autosummon") auto_summon_ = b;
      else if (k == "autosummonfor") auto_summon_for_ = v;
      else if (k == "rosterauto") roster_auto_ = b;
      else if (k == "rosterwho") roster_who_ = b;
    }
    // first run: leave editable files behind
    if (!fs::exists(dir_ / "settings.ini")) save_settings();
    if (!fs::exists(dir_ / "greetings.txt")) write_lines(dir_ / "greetings.txt", {"Welcome, {name}!"}, "One greeting per line. {name} {dream} {me} are filled in. Type dbot reload after editing.");
    if (!fs::exists(dir_ / "greetings_back.txt")) write_lines(dir_ / "greetings_back.txt", {"Welcome back, {name}!"}, "Greetings for people the bot has seen before (used when 'greetfor' allows). Type dbot reload after editing.");
    if (!fs::exists(dir_ / "staff.txt")) write_lines(dir_ / "staff.txt", {}, "One staff name per line. Staff can whisper Ban NAME reason / Unban NAME / Banlist. Type dbot reload after editing.");
    if (!fs::exists(dir_ / "greetlist.txt")) write_lines(dir_ / "greetlist.txt", {}, "Only these names are greeted when greetfor is 'listed'.");
  }
  void save_settings() {
    std::ofstream f(dir_ / "settings.ini", std::ios::trunc);
    f << "greeter=" << greeter_ << "\ngreetfor=" << greet_for_ << "\nskipstaff=" << skip_staff_ << "\ncooldown=" << cooldown_min_ << "\nmaxperminute=" << greet_max_
      << "\ndelay=" << greet_delay_ << "\nemote=" << greet_emote_ << "\nregrace=" << regrace_ << "\nbanishafter=" << banish_after_ << "\nmaxbansperhour=" << max_bans_hour_
      << "\nreply=" << reply_on_ << "\nautosummon=" << auto_summon_ << "\nautosummonfor=" << auto_summon_for_ << "\nrosterauto=" << roster_auto_ << "\nrosterwho=" << roster_who_ << "\n";
  }
  void refresh_window_lists() { if (win_ && IsWindow(win_)) fill_lists(); }
  void save_staff() { refresh_window_lists(); write_lines(dir_ / "staff.txt", staff_, "One staff name per line. Staff can whisper Ban NAME reason / Unban NAME / Banlist. Type dbot reload after editing."); }
  void save_banned() {
    refresh_window_lists();
    std::vector<std::string> v;
    for (const auto& b : banned_)
      v.push_back(b.name + "\t" + b.by + "\t" + std::to_string(static_cast<long long>(b.t)) + "\t" + std::to_string(b.attempts) + "\t" + (b.banished ? "1" : "0") + "\t" + b.reason);
    write_lines(dir_ / "banned.txt", v, "name, by, time, attempts, banished, reason (tab separated). A plain name on its own line also works.");
  }
  void save_roster() {
    refresh_window_lists();
    std::vector<std::string> v{"time=" + std::to_string(static_cast<long long>(roster_time_))};
    v.insert(v.end(), roster_.begin(), roster_.end());
    write_lines(dir_ / "roster.txt", v);
  }
  void flush_seen() {
    seen_dirty_ = false;
    last_seen_save_ = clock_;
    std::vector<std::string> v;
    for (const auto& [k, t] : seen_) v.push_back(k + "\t" + std::to_string(static_cast<long long>(t)));
    write_lines(dir_ / "seen.txt", v);
  }
  void open_folder() {
    std::error_code ec;
    fs::create_directories(dir_, ec);
    ShellExecuteA(nullptr, "open", dir_.string().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
  }

  // ---------- who is here ----------
  void reset_view() {
    here_.clear();
    gone_.clear();
    quiet_until_ = clock_ + 4000;
    primed_ = false;
  }
  void poll_view() {
    if (player_name().empty()) return;
    const auto list = world_avatars();
    std::set<std::uint32_t> now;
    for (const auto& a : list) now.insert(a.uid);
    for (const auto& a : list) {
      const std::string name = a.name;
      if (name.empty() || is_me(name) || here_.count(a.uid)) continue;
      here_[a.uid] = name;
      arrived(name);
    }
    for (auto it = here_.begin(); it != here_.end();) {
      if (now.count(it->first)) { ++it; continue; }
      gone_[sk(it->second)] = clock_;
      sweep_tries_.erase(it->first);
      it = here_.erase(it);
    }
  }
  bool here_by_key(const std::string& key) const { for (const auto& [u, n] : here_) if (sk(n) == key) return true; return false; }
  void arrived(const std::string& name) {
    const std::string key = sk(name);
    if (key.empty()) return;
    int copies = 0;
    for (const auto& [u, n] : here_) if (sk(n) == key) ++copies;
    const bool dupe = copies > 1;
    const bool before_us = clock_ < quiet_until_;
    if (auto* b = find_ban(name)) {
      if (before_us || dupe) { eject(name, "already in the dream", true); return; }
      b->attempts++;
      if (banish_after_ > 0 && b->attempts >= banish_after_ && !b->banished) {
        b->banished = true;
        queue_cmd("banish", name);
        log("Sent \"banish " + wire_name(name) + "\" after " + std::to_string(b->attempts) + " attempts to re-enter.");
      } else {
        eject(name, "arrived, attempt " + std::to_string(b->attempts) + (banish_after_ > 0 && !b->banished ? " of " + std::to_string(banish_after_) + " before banishing" : ""), true);
      }
      save_banned();
      return;
    }
    if (dupe) return;
    std::uint64_t away = 0;
    if (const auto g = gone_.find(key); g != gone_.end()) { away = g->second; gone_.erase(g); }
    const bool returning = seen_.count(key) > 0;
    const bool quick_return = away && clock_ - away < static_cast<std::uint64_t>(regrace_) * 1000;
    if (before_us) log("Arrival: " + name + " - not greeted (was already here)");
    else if (quick_return) log("Arrival: " + name + " - not greeted (stepped back into view)");
    else {
      const std::string why = greet(name, key, returning);
      log("Arrival: " + name + (why.empty() ? " - greeting in " + std::to_string(greet_delay_) + " s" : " - not greeted (" + why + ")"));
    }
    seen_[key] = std::time(nullptr);
    seen_dirty_ = true;
    if (roster_auto_) add_roster({name});
  }

  // ---------- commands to the game, queued so it is never flooded ----------
  struct Cmd { std::string verb, name; };
  void queue_cmd(const std::string& verb, const std::string& name) { cmds_.push_back({verb, clean(name)}); }
  bool eject(const std::string& name, const std::string& why, bool force) {
    const std::string key = sk(name);
    if (key.empty() || is_me(name) || is_staff(name)) return false;
    const auto it = last_eject_.find(key);
    if (!force && it != last_eject_.end() && clock_ - it->second < 4000) return false;
    last_eject_[key] = clock_;
    queue_cmd("eject", name);
    log("Sent \"eject " + wire_name(name) + "\" (" + why + ").");
    return true;
  }
  void reply(const std::string& name, const std::string& text) {
    if (reply_on_) replies_.push_back({sk(name), text});
  }
  void queue_summon(const std::string& name, const std::string& why, bool& queued, bool force = false) {
    const std::string n = clean(name), key = sk(n);
    queued = false;
    if (key.empty() || is_me(n) || is_banned(n)) return;
    // one summon per person: anyone already summoned in the last 10 minutes is skipped (a name typed in by hand is always sent)
    const auto done = summoned_.find(key);
    if (!force && done != summoned_.end() && clock_ - done->second < 600000) return;
    if (std::any_of(summons_.begin(), summons_.end(), [&](const std::string& q) { return sk(q) == key; })) return;
    summons_.push_back(n);
    summoned_[key] = clock_ ? clock_ : 1;
    queued = true;
    if (!why.empty()) log("Queued summon for " + n + " (" + why + ").");
  }
  void pump() {
    if (!cmds_.empty() && clock_ >= next_cmd_) {
      const Cmd c = cmds_.front();
      cmds_.pop_front();
      if (c.verb == "unbanish" || is_banned(c.name)) send_to_server("\"" + c.verb + " " + wire_name(c.name));  // dream commands are read from speech
      next_cmd_ = clock_ + 900;
    }
    if (!replies_.empty() && clock_ >= next_reply_) {
      const auto r = replies_.front();
      replies_.pop_front();
      send_to_server(furn::wire::encode_whisper("%" + r.first, r.second));
      next_reply_ = clock_ + 1500;
    }
    if (!summons_.empty() && clock_ >= next_summon_) {
      const std::string n = summons_.front();
      summons_.pop_front();
      send_to_server("summon " + wire_name(n));
      next_summon_ = clock_ + 2000;
    }
    for (auto it = greets_.begin(); it != greets_.end();) {
      if (clock_ < it->at) { ++it; continue; }
      if (greeter_ && here_by_key(it->key)) { send_to_server((greet_emote_ ? ":" : "\"") + it->text); log("Greeted " + it->key + ": " + it->text); }
      else log("Greeting for " + it->key + " dropped (they left or the greeter was switched off)");
      it = greets_.erase(it);
    }
    if (who_active_ && clock_ > who_until_) {
      log("who: collected " + std::to_string(who_got_) + " name(s)" + (who_lines_ ? "" : " (no \"Current players\" line arrived)") + ".");
      who_active_ = false;
    }
  }
  void sweep() {  // anyone on the ban list who is still in view gets another eject (at most 3 times)
    for (const auto& [uid, name] : here_) {
      const auto* b = find_ban(name);
      if (!b || b->banished) { sweep_tries_.erase(uid); continue; }
      int& n = sweep_tries_[uid];
      if (n >= 3) continue;
      if (eject(name, "still here", false)) ++n;
    }
  }

  // ---------- the ban list ----------
  struct Result { bool ok; std::string text; };
  Result add_ban(const std::string& arg, const std::string& by, const std::string& via) {
    const auto nr = split_name_reason(arg);
    const std::string name = nr.name.substr(0, 32);
    const std::string key = sk(name);
    if (key.empty()) return {false, "That is not a valid name."};
    if (nr.reason.empty()) return {false, "Heard, but NOT stored: a reason is required. Use: Ban NAME reason (or Ban NAME: reason for names with spaces)."};
    if (is_me(name)) return {false, "Heard, but NOT stored: I will not ban myself."};
    if (is_staff(name)) return {false, "Heard, but NOT stored: " + name + " is on the staff list, so I cannot ban them."};
    if (is_banned(name)) return {true, "Heard: " + name + " was already on the ban list, nothing changed."};
    if (banned_.size() >= 500) return {false, "Heard, but NOT stored: the ban list is full (500 names)."};
    BanInfo b;
    b.name = name; b.by = by; b.reason = nr.reason.substr(0, 150); b.t = std::time(nullptr);
    banned_.push_back(b);
    save_banned();
    log(by + " added " + name + " to the ban list" + (via.empty() ? "" : " (" + via + ")") + ". Reason: " + b.reason);
    for (const auto& [uid, n] : here_) if (sk(n) == key) eject(n, "on the ban list", true);
    return {true, "Heard and stored: " + name + " is on the ban list. Reason: " + b.reason.substr(0, 80)};
  }
  Result remove_ban(const std::string& arg, const std::string& by, const std::string& via) {
    std::string name = clean(arg);
    if (!is_banned(name) || name[0] == '"') name = split_name_reason(arg).name;
    const auto key = sk(name);
    const auto it = std::find_if(banned_.begin(), banned_.end(), [&](const BanInfo& b) { return sk(b.name) == key; });
    if (key.empty() || it == banned_.end()) return {false, "Heard, but not stored: " + clean(name) + " is not on the ban list."};
    if (it->banished) { queue_cmd("unbanish", it->name); log("Sent \"unbanish " + wire_name(it->name) + "\" (removed from the ban list)."); }
    banned_.erase(it);
    save_banned();
    log(by + " removed " + clean(name) + " from the ban list" + (via.empty() ? "" : " (" + via + ")") + ".");
    return {true, "Heard and stored: " + clean(name) + " is off the ban list."};
  }
  bool allowed(const std::string& key) {
    auto& v = staff_use_[key];
    const auto now = clock_;
    v.erase(std::remove_if(v.begin(), v.end(), [&](std::uint64_t t) { return now - t >= 3600000; }), v.end());
    if (static_cast<int>(v.size()) >= max_bans_hour_) return false;
    v.push_back(now);
    return true;
  }
  void handle_whisper(const std::string& from, const std::string& message) {
    const auto cmd = parse_staff_command(message);
    if (!cmd) return;
    const std::string key = sk(from);
    if (!is_staff(from)) {
      const int c = ++reject_seen_[key];  // only the first few are logged, so nobody can fill the log
      if (c <= 5) log("REFUSED: " + clean(from) + " is not authorized but tried \"" + clean(message).substr(0, 80) + "\".");
      if (c == 1) reply(from, "Sorry, you are not authorized to use that.");
      return;
    }
    if (cmd->verb == "banlist") {
      log(clean(from) + " asked for the ban list.");
      std::string s;
      int n = 0;
      for (const auto& b : banned_) { if (n++ >= 25) { s += ", ..."; break; } s += (s.empty() ? "" : ", ") + b.name; }
      reply(from, banned_.empty() ? "The ban list is empty." : "Banned (" + std::to_string(banned_.size()) + "): " + s);
      return;
    }
    if (cmd->arg.empty()) { reply(from, cmd->verb == "ban" ? "Usage: Ban NAME reason" : "Usage: Unban NAME"); return; }
    if (!allowed(key)) { log(clean(from) + " hit the hourly limit for ban commands and was ignored."); reply(from, "Heard, but NOT stored: too many ban commands this hour."); return; }
    const Result r = cmd->verb == "ban" ? add_ban(cmd->arg, clean(from), "whisper") : remove_ban(cmd->arg, clean(from), "whisper");
    reply(from, r.text);
  }

  // ---------- roster, who, summon ----------
  void add_roster(const std::vector<std::string>& names) {
    if (roster_time_ == 0 || std::time(nullptr) - roster_time_ > 12 * 3600) roster_.clear();
    for (const auto& n : names) {
      const auto k = sk(n);
      if (k.empty() || std::any_of(roster_.begin(), roster_.end(), [&](const std::string& r) { return sk(r) == k; })) continue;
      if (roster_.size() < 300) roster_.push_back(clean(n));
    }
    roster_time_ = std::time(nullptr);
    save_roster();
  }
  std::vector<std::string> here_names() const {
    std::vector<std::string> v;
    for (const auto& [u, n] : here_) if (!is_me(n)) v.push_back(n);
    return v;
  }
  bool start_who() {
    if (who_active_ && clock_ < who_until_) return false;
    who_active_ = true; who_until_ = clock_ + 8000; who_got_ = 0; who_lines_ = 0;
    send_to_server("who");  // the game's own `who command
    return true;
  }
  void check_who(const chatlog::Entry& e, std::string_view raw) {
    if (!who_active_ || clock_ > who_until_) return;
    if (e.text.find("players in the dream of") != std::string::npos || e.text.find("player in the dream of") != std::string::npos) { who_until_ = clock_; return; }
    if (const auto names = parse_current_players(raw)) {
      ++who_lines_;
      std::vector<std::string> keep;
      for (const auto& n : *names) if (!sk(n).empty() && !is_me(chatlog::plain(n))) keep.push_back(chatlog::plain(n));
      who_got_ += static_cast<int>(keep.size());
      if (!keep.empty()) add_roster(keep);
    }
  }
  void check_join(const chatlog::Entry& e, std::string_view raw) {
    if (!auto_summon_) return;
    const auto who = parse_join_request(e.text, raw);
    if (!who) return;
    const std::string name = chatlog::plain(*who), key = sk(name);
    if (is_me(name)) return;
    if (here_by_key(key)) return;  // already with us
    if (is_banned(name)) { log("Did not summon " + name + ": on the ban list."); return; }
    if (auto_summon_for_ == "staff" && !is_staff(name)) return;
    auto& last = join_seen_[key];
    if (last && clock_ - last < 10000) return;
    last = clock_ ? clock_ : 1;
    bool q = false;
    queue_summon(name, "asked to join you", q);
  }

  // ---------- greeter ----------
  /// Queues a greeting; returns why not, or "" when one is on its way.
  std::string greet(const std::string& name, const std::string& key, bool returning) {
    if (!greeter_) return "greeter is off";
    if (greet_for_ == "listed" && std::none_of(greet_list_.begin(), greet_list_.end(), [&](const std::string& g) { return sk(g) == key; })) return "not in the greeting list";
    if (greet_for_ == "newcomers" && returning) return "seen before";
    if (skip_staff_ && is_staff(name)) return "staff";
    if (is_banned(name)) return "banned";
    const auto last = last_greet_.find(key);
    if (last != last_greet_.end() && clock_ - last->second < static_cast<std::uint64_t>(cooldown_min_) * 60000) return "greeted recently";
    greet_times_.erase(std::remove_if(greet_times_.begin(), greet_times_.end(), [&](std::uint64_t t) { return clock_ - t >= 60000; }), greet_times_.end());
    if (static_cast<int>(greet_times_.size()) >= greet_max_) return "too many greetings this minute";
    const auto& pool = returning && !greetings_back_.empty() ? greetings_back_ : greetings_;
    const std::string tpl = pool.empty() ? "Welcome, {name}!" : pool[static_cast<std::size_t>(clock_ / 7 + greet_times_.size() + key.size()) % pool.size()];
    last_greet_[key] = clock_;
    greet_times_.push_back(clock_);
    greets_.push_back({clock_ + static_cast<std::uint64_t>(greet_delay_) * 1000, key, expand_greeting(tpl, name, chatlog::to_utf8(dream_name()), player_name())});
    return {};
  }

  static HINSTANCE instance() {
    HMODULE inst = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(&wnd_proc), &inst);
    return inst;
  }
  // ---------- the settings window ----------
  void open_window() {
    if (win_ && IsWindow(win_)) { ShowWindow(win_, SW_SHOW); SetForegroundWindow(win_); fill_window(); return; }
    INITCOMMONCONTROLSEX icc{sizeof icc, ICC_TAB_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    inst_ = instance();
    WNDCLASSA wc{};
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst_;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kClass;
    RegisterClassA(&wc);
    RECT want{0, 0, 530, 446};
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&want, style, FALSE);
    win_ = CreateWindowExA(WS_EX_TOOLWINDOW, kClass, "Dream Bot", style, CW_USEDEFAULT, CW_USEDEFAULT, want.right - want.left, want.bottom - want.top,
                           static_cast<HWND>(client_window()), nullptr, inst_, nullptr);
    if (win_) furn::ui::skin(win_, data_dir());
    if (!win_) { speak("Could not open the Dream Bot window.", true); return; }
    pages_.clear();
    cur_page_ = -1;
    HWND tab = mk("SysTabControl32", "", WS_TABSTOP | WS_CLIPSIBLINGS, 6, 6, 518, 398, ID_TAB);
    const char* names[] = {"Staff and bans", "Greeter", "Summoning", "Log"};
    for (int i = 0; i < 4; ++i) {
      TCITEMA it{};
      it.mask = TCIF_TEXT;
      it.pszText = const_cast<char*>(names[i]);
      SendMessageA(tab, TCM_INSERTITEMA, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(&it));
    }
    const DWORD ml = ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL | WS_TABSTOP;
    // page 0: staff and bans
    cur_page_ = 0;
    label("Staff (may whisper Ban and Unban)", 14, 38, 240);
    mk("LISTBOX", "", LBS_NOTIFY | WS_VSCROLL | WS_TABSTOP, 14, 58, 230, 120, LB_STAFF, WS_EX_CLIENTEDGE);
    mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, 14, 184, 110, 22, ED_STAFF, WS_EX_CLIENTEDGE);
    mk("BUTTON", "Add", BS_PUSHBUTTON | WS_TABSTOP, 128, 183, 56, 24, BT_STAFF_ADD);
    mk("BUTTON", "Remove", BS_PUSHBUTTON | WS_TABSTOP, 188, 183, 56, 24, BT_STAFF_DEL);
    label("Banned names", 262, 38, 254);
    mk("LISTBOX", "", LBS_NOTIFY | WS_VSCROLL | WS_HSCROLL | WS_TABSTOP, 262, 58, 254, 120, LB_BAN, WS_EX_CLIENTEDGE);
    label("Name", 262, 188, 34);
    mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, 298, 184, 90, 22, ED_BANNAME, WS_EX_CLIENTEDGE);
    label("Reason", 394, 188, 40);
    mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, 434, 184, 82, 22, ED_BANREASON, WS_EX_CLIENTEDGE);
    mk("BUTTON", "Ban", BS_PUSHBUTTON | WS_TABSTOP, 262, 212, 70, 24, BT_BAN);
    mk("BUTTON", "Unban selected", BS_PUSHBUTTON | WS_TABSTOP, 336, 212, 110, 24, BT_UNBAN);
    label("A reason is always required. Names with spaces: type them in the Name box.", 14, 252, 500);
    label("Banish after", 14, 284, 70);
    mk("EDIT", "", ES_NUMBER | WS_TABSTOP, 90, 280, 40, 22, ED_BANISH, WS_EX_CLIENTEDGE);
    label("attempts to come back (0 = only eject)", 138, 284, 260);
    label("Most ban commands one staff member may give per hour", 14, 316, 304);
    mk("EDIT", "", ES_NUMBER | WS_TABSTOP, 320, 312, 40, 22, ED_MAXHOUR, WS_EX_CLIENTEDGE);
    mk("BUTTON", "Whisper the result back to staff", BS_AUTOCHECKBOX | WS_TABSTOP, 14, 344, 300, 20, CK_REPLY);
    // page 1: greeter
    cur_page_ = 1;
    mk("BUTTON", "Greet people who arrive", BS_AUTOCHECKBOX | WS_TABSTOP, 14, 38, 250, 20, CK_GREETER);
    label("Greet", 14, 68, 40);
    HWND gf = mk("COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 54, 64, 150, 100, CB_GREETFOR);
    for (const char* t : {"everyone", "newcomers only", "names in the list below"}) SendMessageA(gf, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(t));
    mk("BUTTON", "Not staff", BS_AUTOCHECKBOX | WS_TABSTOP, 216, 66, 90, 20, CK_SKIPSTAFF);
    mk("BUTTON", "Use an emote, not speech", BS_AUTOCHECKBOX | WS_TABSTOP, 312, 66, 200, 20, CK_EMOTE);
    label("Wait (s)", 14, 96, 50);
    mk("EDIT", "", ES_NUMBER | WS_TABSTOP, 66, 92, 36, 22, ED_DELAY, WS_EX_CLIENTEDGE);
    label("Same person again after (min)", 116, 96, 170);
    mk("EDIT", "", ES_NUMBER | WS_TABSTOP, 290, 92, 44, 22, ED_COOLDOWN, WS_EX_CLIENTEDGE);
    label("Max per minute", 350, 96, 90);
    mk("EDIT", "", ES_NUMBER | WS_TABSTOP, 444, 92, 36, 22, ED_MAXMIN, WS_EX_CLIENTEDGE);
    label("A person who steps out of view and back within", 14, 126, 280);
    mk("EDIT", "", ES_NUMBER | WS_TABSTOP, 300, 122, 44, 22, ED_REGRACE, WS_EX_CLIENTEDGE);
    label("seconds is not greeted again", 350, 126, 170);
    label("Greetings, one per line ({name} {dream} {me})", 14, 154, 252);
    mk("EDIT", "", ml, 14, 172, 250, 100, ED_GREET, WS_EX_CLIENTEDGE);
    label("For people seen before (optional)", 270, 154, 246);
    mk("EDIT", "", ml, 270, 172, 246, 100, ED_GREETBACK, WS_EX_CLIENTEDGE);
    label("Names to greet when \"names in the list\" is chosen, one per line", 14, 278, 480);
    mk("EDIT", "", ml, 14, 296, 502, 90, ED_GREETLIST, WS_EX_CLIENTEDGE);
    // page 2: summoning
    cur_page_ = 2;
    mk("BUTTON", "Answer \"wants to join you\" requests with a summon, for", BS_AUTOCHECKBOX | WS_TABSTOP, 14, 38, 330, 20, CK_AUTOSUM);
    HWND sf = mk("COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 350, 36, 110, 80, CB_SUMFOR);
    for (const char* t : {"everyone", "staff only"}) SendMessageA(sf, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(t));
    mk("BUTTON", "Add people to the roster as they arrive", BS_AUTOCHECKBOX | WS_TABSTOP, 14, 66, 330, 20, CK_ROSTERAUTO);
    mk("BUTTON", "Ask the game for its full list (who) when storing the roster", BS_AUTOCHECKBOX | WS_TABSTOP, 14, 90, 400, 20, CK_ROSTERWHO);
    label("Roster (kept for 12 hours)", 14, 126, 250);
    mk("LISTBOX", "", LBS_NOTIFY | WS_VSCROLL | WS_TABSTOP, 14, 144, 250, 220, LB_ROSTER, WS_EX_CLIENTEDGE);
    mk("BUTTON", "Store everyone here now", BS_PUSHBUTTON | WS_TABSTOP, 282, 144, 170, 26, BT_ROSTER);
    mk("BUTTON", "Summon all (2 s apart)", BS_PUSHBUTTON | WS_TABSTOP, 282, 176, 170, 26, BT_SUMALL);
    mk("BUTTON", "Stop summoning", BS_PUSHBUTTON | WS_TABSTOP, 282, 208, 170, 26, BT_SUMSTOP);
    mk("BUTTON", "Clear roster", BS_PUSHBUTTON | WS_TABSTOP, 282, 240, 170, 26, BT_ROSTERCLR);
    label("Summon one name", 282, 284, 170);
    mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, 282, 302, 170, 22, ED_SUMNAME, WS_EX_CLIENTEDGE);
    mk("BUTTON", "Summon", BS_PUSHBUTTON | WS_TABSTOP, 282, 330, 170, 26, BT_SUMONE);
    // page 3: log
    cur_page_ = 3;
    mk("EDIT", "", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL | WS_TABSTOP, 14, 38, 502, 320, ED_LOG, WS_EX_CLIENTEDGE);
    mk("BUTTON", "Open the data folder", BS_PUSHBUTTON | WS_TABSTOP, 14, 366, 150, 26, BT_OPEN);
    // always visible
    cur_page_ = -1;
    mk("BUTTON", "Save settings", BS_PUSHBUTTON | WS_TABSTOP, 12, 412, 110, 26, ID_SAVE);
    mk("BUTTON", "Read me", BS_PUSHBUTTON | WS_TABSTOP, 130, 412, 90, 26, BT_README);
    mk("STATIC", "", SS_LEFT, 230, 418, 294, 18, ID_STATUS);
    fill_window();
    show_page(0);
    ShowWindow(win_, SW_SHOW);
    SetForegroundWindow(win_);
  }
  HWND mk(const char* cls, const char* text, DWORD style, int x, int y, int w, int h, int id, DWORD ex = 0) {
    HWND c = CreateWindowExA(ex, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, win_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), inst_, nullptr);
    SendMessageA(c, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    if (cur_page_ >= 0) pages_.emplace_back(c, cur_page_);
    return c;
  }
  HWND label(const char* t, int x, int y, int w) { return mk("STATIC", t, SS_LEFT, x, y + 2, w, 16, 0, WS_EX_TRANSPARENT); }
  void show_page(int p) {
    page_ = p;
    for (const auto& [c, pg] : pages_) ShowWindow(c, pg == p ? SW_SHOW : SW_HIDE);
    if (p == 3) fill_log();
  }
  void check(int id, bool on) const { SendDlgItemMessageA(win_, id, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0); }
  bool checked(int id) const { return SendDlgItemMessageA(win_, id, BM_GETCHECK, 0, 0) == BST_CHECKED; }
  std::string text_of(int id) const {
    char b[4096];
    GetDlgItemTextA(win_, id, b, sizeof b);
    return b;
  }
  int number_of(int id, int lo, int hi, int fallback) const {
    const std::string t = text_of(id);
    if (t.empty()) return fallback;
    return std::clamp(std::atoi(t.c_str()), lo, hi);
  }
  void set_status(const std::string& s) const { if (win_) SetDlgItemTextA(win_, ID_STATUS, s.c_str()); }
  static std::string lines_text(const std::vector<std::string>& v) {
    std::string s;
    for (const auto& l : v) s += l + "\r\n";
    return s;
  }
  static std::vector<std::string> text_lines(const std::string& t) {
    std::vector<std::string> v;
    std::string cur;
    for (char c : t) {
      if (c == '\n' || c == '\r') { if (!clean(cur).empty()) v.push_back(clean(cur)); cur.clear(); }
      else cur.push_back(c);
    }
    if (!clean(cur).empty()) v.push_back(clean(cur));
    return v;
  }
  void fill_lists() {
    SendDlgItemMessageA(win_, LB_STAFF, LB_RESETCONTENT, 0, 0);
    for (const auto& n : staff_) SendDlgItemMessageA(win_, LB_STAFF, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(n.c_str()));
    SendDlgItemMessageA(win_, LB_BAN, LB_RESETCONTENT, 0, 0);
    for (const auto& b : banned_) {
      const std::string row = b.name + " - " + (b.reason.empty() ? "no reason recorded" : "by " + b.by + " on " + stamp(b.t) + ": " + b.reason) + " | attempts " + std::to_string(b.attempts) + (b.banished ? " | BANISHED" : "");
      SendDlgItemMessageA(win_, LB_BAN, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(row.c_str()));
    }
    SendDlgItemMessageA(win_, LB_ROSTER, LB_RESETCONTENT, 0, 0);
    const bool fresh = roster_time_ != 0 && std::time(nullptr) - roster_time_ <= 12 * 3600;
    if (fresh) for (const auto& n : roster_) SendDlgItemMessageA(win_, LB_ROSTER, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(n.c_str()));
  }
  void fill_log() {
    std::string s;
    for (std::size_t i = events_.size(); i-- > 0;) s += events_[i] + "\r\n";
    SetDlgItemTextA(win_, ED_LOG, s.c_str());
    log_shown_ = events_.size() + log_base_;
  }
  void fill_window() {
    fill_lists();
    SetDlgItemTextA(win_, ED_BANISH, std::to_string(banish_after_).c_str());
    SetDlgItemTextA(win_, ED_MAXHOUR, std::to_string(max_bans_hour_).c_str());
    check(CK_REPLY, reply_on_);
    check(CK_GREETER, greeter_);
    SendDlgItemMessageA(win_, CB_GREETFOR, CB_SETCURSEL, greet_for_ == "newcomers" ? 1 : greet_for_ == "listed" ? 2 : 0, 0);
    check(CK_SKIPSTAFF, skip_staff_);
    check(CK_EMOTE, greet_emote_);
    SetDlgItemTextA(win_, ED_DELAY, std::to_string(greet_delay_).c_str());
    SetDlgItemTextA(win_, ED_COOLDOWN, std::to_string(cooldown_min_).c_str());
    SetDlgItemTextA(win_, ED_MAXMIN, std::to_string(greet_max_).c_str());
    SetDlgItemTextA(win_, ED_REGRACE, std::to_string(regrace_).c_str());
    SetDlgItemTextA(win_, ED_GREET, lines_text(greetings_).c_str());
    SetDlgItemTextA(win_, ED_GREETBACK, lines_text(greetings_back_).c_str());
    SetDlgItemTextA(win_, ED_GREETLIST, lines_text(greet_list_).c_str());
    check(CK_AUTOSUM, auto_summon_);
    SendDlgItemMessageA(win_, CB_SUMFOR, CB_SETCURSEL, auto_summon_for_ == "staff" ? 1 : 0, 0);
    check(CK_ROSTERAUTO, roster_auto_);
    check(CK_ROSTERWHO, roster_who_);
  }
  void read_window() {
    banish_after_ = number_of(ED_BANISH, 0, 100, banish_after_);
    max_bans_hour_ = number_of(ED_MAXHOUR, 1, 200, max_bans_hour_);
    reply_on_ = checked(CK_REPLY);
    greeter_ = checked(CK_GREETER);
    const auto gf = SendDlgItemMessageA(win_, CB_GREETFOR, CB_GETCURSEL, 0, 0);
    greet_for_ = gf == 1 ? "newcomers" : gf == 2 ? "listed" : "all";
    skip_staff_ = checked(CK_SKIPSTAFF);
    greet_emote_ = checked(CK_EMOTE);
    greet_delay_ = number_of(ED_DELAY, 0, 60, greet_delay_);
    cooldown_min_ = number_of(ED_COOLDOWN, 0, 1440, cooldown_min_);
    greet_max_ = number_of(ED_MAXMIN, 1, 30, greet_max_);
    regrace_ = number_of(ED_REGRACE, 5, 3600, regrace_);
    greetings_ = text_lines(text_of(ED_GREET));
    greetings_back_ = text_lines(text_of(ED_GREETBACK));
    greet_list_ = text_lines(text_of(ED_GREETLIST));
    auto_summon_ = checked(CK_AUTOSUM);
    auto_summon_for_ = SendDlgItemMessageA(win_, CB_SUMFOR, CB_GETCURSEL, 0, 0) == 1 ? "staff" : "all";
    roster_auto_ = checked(CK_ROSTERAUTO);
    roster_who_ = checked(CK_ROSTERWHO);
  }
  void open_readme() {
    if (readme_ && IsWindow(readme_)) { ShowWindow(readme_, SW_SHOW); SetForegroundWindow(readme_); return; }
    const char* text =
        "DREAM BOT - READ ME\r\n"
        "\r\n"
        "Dream Bot helps a dream owner: it keeps banned people out, greets arrivals and summons names. It logs everything it does (Log tab).\r\n"
        "\r\n"
        "COMMANDS YOU TYPE IN THE GAME (start with the Furnarchy prefix, e.g. @dbot)\r\n"
        "  dbot                       short status\r\n"
        "  dbot help                  list of commands in the chat box\r\n"
        "  dbot settings              open this window\r\n"
        "  dbot ban NAME reason       add to the ban list (a reason is required)\r\n"
        "  dbot ban \"Two Words\" reason    quote names with spaces (or use Two|Words, or Two Words: reason)\r\n"
        "  dbot unban NAME            remove from the ban list (quotes work here too)\r\n"
        "  dbot list                  staff, banned names, reasons and re-entry attempts\r\n"
        "  dbot staff add NAME        allow someone to whisper ban commands to you\r\n"
        "  dbot staff del NAME        take that away\r\n"
        "  dbot banish N              banish after N attempts to come back (0 = only eject)\r\n"
        "  dbot reply on|off          whisper the result of staff commands back to them\r\n"
        "  dbot greeter on|off        switch the greeter\r\n"
        "  dbot greeter for all|newcomers|listed\r\n"
        "  dbot greeter delay N | cooldown MINUTES | max N | emote on|off | staff on|off\r\n"
        "  dbot roster                store everyone here now (and ask the game with who)\r\n"
        "  dbot summon all            summon every stored name, 2 seconds apart\r\n"
        "  dbot summon NAME           summon one player\r\n"
        "  dbot summon stop           cancel waiting summons\r\n"
        "  dbot autosummon on|staff|off   answer \"wants to join you\" requests (each person once)\r\n"
        "  dbot log                   the last log lines\r\n"
        "  dbot open                  the folder with Dream Bot's files\r\n"
        "  dbot reload                read the files again after editing them by hand\r\n"
        "\r\n"
        "WHISPERS STAFF CAN SEND YOU (only people on the Staff list; others are refused)\r\n"
        "  Ban NAME reason            e.g.  Ban Bad|Wolf spamming   or   Ban \"Bad Wolf\" spamming\r\n"
        "  Unban NAME                 take a name off the ban list\r\n"
        "  Banlist                    the bot whispers back the banned names\r\n"
        "\r\n"
        "HOW IT WORKS\r\n"
        "  - Banned names are ejected when they arrive, when they speak, and every 20 seconds if still here (3 times).\r\n"
        "  - A banned name that comes back after being ejected is banished after the number of attempts set on the first tab.\r\n"
        "  - Staff can give at most the hourly limit of ban commands. Staff can not be banned, and the bot never bans itself.\r\n"
        "  - The greeter does not greet people who were already here when you arrived, or who step out of view and back quickly.\r\n"
        "  - Summons are sent 2 seconds apart and each person is summoned once (a name you type yourself is always sent).\r\n"
        "  - Switches in this window take effect at once. Greeting text and numbers are saved with Save settings.\r\n";
    WNDCLASSA wc{};
    wc.lpfnWndProc = readme_proc;
    wc.hInstance = inst_;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = "FurnDreamBotReadme";
    RegisterClassA(&wc);
    RECT want{0, 0, 640, 520};
    const DWORD style = WS_OVERLAPPEDWINDOW;
    AdjustWindowRect(&want, style, FALSE);
    readme_ = CreateWindowExA(WS_EX_TOOLWINDOW, "FurnDreamBotReadme", "Dream Bot - Read me", style, CW_USEDEFAULT, CW_USEDEFAULT, want.right - want.left, want.bottom - want.top,
                              nullptr, nullptr, inst_, nullptr);
    if (readme_) furn::ui::skin(readme_, data_dir());
    if (!readme_) return;
    HWND ed = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "", WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, 0, 0, 640, 520, readme_, reinterpret_cast<HMENU>(1), inst_, nullptr);
    HFONT f = CreateFontA(-14, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, "Consolas");
    SendMessageA(ed, WM_SETFONT, reinterpret_cast<WPARAM>(f ? f : GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    SetWindowTextA(ed, text);
    SendMessageA(ed, EM_SETSEL, 0, 0);
    RECT rc;
    GetClientRect(readme_, &rc);
    MoveWindow(ed, 0, 0, rc.right, rc.bottom, TRUE);
    ShowWindow(readme_, SW_SHOW);
    SetForegroundWindow(readme_);
  }
  std::string selected_name(int list) const {
    const LRESULT i = SendDlgItemMessageA(win_, list, LB_GETCURSEL, 0, 0);
    if (i == LB_ERR) return {};
    char b[512];
    if (SendDlgItemMessageA(win_, list, LB_GETTEXT, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(b)) == LB_ERR) return {};
    std::string t = b;
    if (list == LB_BAN) { const auto d = t.find(" - "); if (d != std::string::npos) t.resize(d); }
    return t;
  }
  void handle_window(int id) {
    switch (id) {
      case ID_SAVE:
        read_window();
        save_settings();
        write_lines(dir_ / "greetings.txt", greetings_, "One greeting per line. {name} {dream} {me} are filled in.");
        write_lines(dir_ / "greetings_back.txt", greetings_back_, "Greetings for people the bot has seen before.");
        write_lines(dir_ / "greetlist.txt", greet_list_, "Only these names are greeted when the greeter is set to the list.");
        set_status("Saved.");
        break;
      case BT_STAFF_ADD: {
        const std::string n = clean(text_of(ED_STAFF)).substr(0, 32);
        if (n.empty()) { set_status("Type a name first."); break; }
        if (is_staff(n)) { set_status(n + " is already staff."); break; }
        if (is_banned(n)) { set_status(n + " is on the ban list; unban them first."); break; }
        staff_.push_back(n); save_staff(); log("You (owner) authorized " + n + " as staff.");
        SetDlgItemTextA(win_, ED_STAFF, "");
        fill_lists();
        set_status(n + " is now staff.");
        break;
      }
      case BT_STAFF_DEL: {
        const std::string n = selected_name(LB_STAFF);
        if (n.empty()) { set_status("Select a staff name first."); break; }
        const auto k = sk(n);
        staff_.erase(std::remove_if(staff_.begin(), staff_.end(), [&](const std::string& s) { return sk(s) == k; }), staff_.end());
        save_staff(); log("You (owner) removed " + n + " from staff.");
        fill_lists();
        set_status("Removed " + n + ".");
        break;
      }
      case BT_BAN: {
        const std::string n = clean(text_of(ED_BANNAME)), r = clean(text_of(ED_BANREASON));
        const Result res = add_ban("\"" + n + "\" " + r, "You (owner)", "settings window");
        if (res.ok) { SetDlgItemTextA(win_, ED_BANNAME, ""); SetDlgItemTextA(win_, ED_BANREASON, ""); }
        fill_lists();
        set_status(res.text);
        break;
      }
      case BT_UNBAN: {
        const std::string n = selected_name(LB_BAN);
        if (n.empty()) { set_status("Select a banned name first."); break; }
        const Result res = remove_ban("\"" + n + "\"", "You (owner)", "settings window");
        fill_lists();
        set_status(res.text);
        break;
      }
      case BT_ROSTER: {
        read_window();
        roster_.clear();
        roster_time_ = 0;
        add_roster(here_names());
        const bool asked = roster_who_ && start_who();
        fill_lists();
        set_status("Stored " + std::to_string(roster_.size()) + " name(s) from view." + (asked ? " Asking the game for the full list; press Store again in a moment to see more." : ""));
        break;
      }
      case BT_SUMALL: {
        int c = 0;
        if (roster_time_ != 0 && std::time(nullptr) - roster_time_ <= 12 * 3600) for (const auto& n : roster_) { bool q; queue_summon(n, "", q); c += q; }
        set_status(c ? "Summoning " + std::to_string(c) + " name(s), 2 seconds apart." : "Nothing queued. Store the roster first.");
        break;
      }
      case BT_SUMSTOP: summons_.clear(); set_status("Summons cancelled."); break;
      case BT_ROSTERCLR: roster_.clear(); roster_time_ = 0; save_roster(); fill_lists(); set_status("Roster cleared."); break;
      case BT_SUMONE: {
        bool q = false;
        const std::string n = clean(text_of(ED_SUMNAME));
        queue_summon(n, "settings window", q, true);
        set_status(q ? "Summoning " + n + "." : "Not queued (empty, banned, yourself, or already waiting).");
        break;
      }
      case BT_OPEN: open_folder(); break;
      case BT_README: open_readme(); break;
      default: break;
    }
  }

  // ---------- the owner's commands ----------
  void command(const std::string& t) {
    const auto args = furn::text::split_args(t);
    const std::string verb = args.empty() ? "" : args[0];
    const auto rest = [&](std::size_t from) {
      std::string s;
      for (std::size_t i = from; i < args.size(); ++i) s += (s.empty() ? "" : " ") + (args[i].find(' ') != std::string::npos ? "\"" + args[i] + "\"" : args[i]);
      return s;
    };
    const auto is = [&](const char* v) { return furn::text::iequals(verb, v); };
    const auto sub = [&](std::size_t i) { return args.size() > i ? args[i] : std::string(); };
    if (is("settings") || is("window")) {
      open_window();
    } else if (verb.empty() || is("status")) {
      say("Dream Bot: " + std::to_string(staff_.size()) + " staff, " + std::to_string(banned_.size()) + " banned, greeter " + (greeter_ ? "on" : "off") + ", " +
          std::to_string(here_.size()) + " in view. Type dbot help for the commands.");
    } else if (is("help")) {
      explain("<b>Dream Bot</b> keeps people out of your dream, greets arrivals and summons names. Everything can be set in the settings window (right-click its icon or <b>dbot settings</b>); the settings are also plain files (<b>dbot open</b>, then <b>dbot reload</b>).");
      explain("dbot ban NAME reason - add to the ban list (use NAME: reason for names with spaces); dbot unban NAME; dbot list");
      explain("dbot staff add NAME / dbot staff del NAME - who may whisper Ban NAME reason, Unban NAME or Banlist to the bot");
      explain("dbot greeter on|off; dbot greeter for all|newcomers|listed; dbot greeter delay N|cooldown MIN|max N|emote on|off|staff on|off");
      explain("dbot banish N - banish after N attempts to come back (0 = never); dbot reply on|off - whisper answers to staff");
      explain("dbot roster - store everyone here; dbot summon all|NAME|stop; dbot autosummon on|off|staff|all (answers join requests)");
      explain("dbot settings - open the settings window (right-click the icon does the same); dbot log - last log lines; dbot open - the data folder; dbot reload");
    } else if (is("ban")) {
      say(add_ban(rest(1), "You (owner)", "in game").text);
    } else if (is("unban")) {
      say(remove_ban(rest(1), "You (owner)", "in game").text);
    } else if (is("list")) {
      std::string s;
      for (const auto& x : staff_) s += (s.empty() ? "" : ", ") + x;
      say("Staff: " + (s.empty() ? std::string("none") : s));
      if (banned_.empty()) say("Banned: none");
      for (const auto& b : banned_)
        say(b.name + " - " + (b.reason.empty() ? "no reason recorded" : "by " + b.by + " on " + stamp(b.t) + ": " + b.reason) + " | re-entry attempts: " + std::to_string(b.attempts) + (b.banished ? " | BANISHED" : ""));
    } else if (is("staff")) {
      const std::string n = split_name_reason(rest(2)).name.substr(0, 32);
      if (sub(1) == "add") {
        if (n.empty()) { say("Give a name."); return; }
        if (is_staff(n)) { say(n + " is already staff."); return; }
        if (is_banned(n)) { say(n + " is on the ban list; unban them first."); return; }
        staff_.push_back(n); save_staff(); log("You (owner) authorized " + n + " as staff."); say(n + " is now authorized.");
      } else if (sub(1) == "del" || sub(1) == "remove") {
        const auto k = sk(n);
        const auto before = staff_.size();
        staff_.erase(std::remove_if(staff_.begin(), staff_.end(), [&](const std::string& s) { return sk(s) == k; }), staff_.end());
        if (staff_.size() == before) { say("They were not on the staff list."); return; }
        save_staff(); log("You (owner) removed " + n + " from staff."); say("Removed.");
      } else say("Use: dbot staff add NAME or dbot staff del NAME");
    } else if (is("greeter")) {
      const std::string v = sub(1), w = sub(2);
      const auto onoff = [&](bool& f, const char* what) { if (w != "on" && w != "off") { say(std::string("Use: dbot greeter ") + what + " on|off"); return; } f = w == "on"; save_settings(); say(std::string("Greeter ") + what + " " + w + "."); };
      if (v == "on" || v == "off") { greeter_ = v == "on"; save_settings(); say("Greeter " + v + "."); }
      else if (v == "for" && (w == "all" || w == "newcomers" || w == "listed")) { greet_for_ = w; save_settings(); say("The greeter now greets: " + w + (w == "listed" ? " (names in greetlist.txt)." : ".")); }
      else if (v == "delay") { greet_delay_ = std::clamp(std::atoi(w.c_str()), 0, 60); save_settings(); say("Greeting delay: " + std::to_string(greet_delay_) + " s."); }
      else if (v == "cooldown") { cooldown_min_ = std::clamp(std::atoi(w.c_str()), 0, 1440); save_settings(); say("The same person is greeted again after " + std::to_string(cooldown_min_) + " min."); }
      else if (v == "max") { greet_max_ = std::clamp(std::atoi(w.c_str()), 1, 30); save_settings(); say("At most " + std::to_string(greet_max_) + " greetings a minute."); }
      else if (v == "emote") onoff(greet_emote_, "emote");
      else if (v == "staff") onoff(skip_staff_, "skip-staff");
      else say(std::string("Greeter is ") + (greeter_ ? "on" : "off") + ", greeting " + greet_for_ + ". Edit greetings.txt (then dbot reload) for the wording.");
    } else if (is("banish")) {
      banish_after_ = std::clamp(std::atoi(sub(1).c_str()), 0, 100);
      save_settings();
      say(banish_after_ ? "Banish after " + std::to_string(banish_after_) + " attempts to re-enter." : "Banishing is off; arrivals are only ejected.");
    } else if (is("reply")) {
      if (sub(1) != "on" && sub(1) != "off") { say("Use: dbot reply on|off"); return; }
      reply_on_ = sub(1) == "on"; save_settings(); say(std::string("Whisper answers to staff are ") + (reply_on_ ? "on." : "off."));
    } else if (is("roster")) {
      roster_.clear();
      roster_time_ = 0;
      add_roster(here_names());
      const bool asked = roster_who_ && start_who();
      say("Stored " + std::to_string(roster_.size()) + " name(s) from view." + (asked ? " Asking the game for the full list (who)..." : ""));
    } else if (is("summon")) {
      const std::string w = sub(1);
      if (w == "stop") { summons_.clear(); say("Summons cancelled."); }
      else if (w == "all") {
        if (roster_time_ == 0 || std::time(nullptr) - roster_time_ > 12 * 3600) roster_.clear();
        int c = 0;
        for (const auto& n : roster_) { bool q; queue_summon(n, "", q); c += q; }
        say(c ? "Summoning " + std::to_string(c) + " name(s), 2 seconds apart." : "Nothing queued. Use dbot roster first.");
      } else if (!w.empty()) {
        bool q;
        queue_summon(rest(1), "in game", q, true);
        say(q ? "Summoning " + clean(rest(1)) + "." : "Not queued (banned, yourself, or already waiting).");
      } else say("Use: dbot summon all | NAME | stop");
    } else if (is("autosummon")) {
      const std::string w = sub(1);
      if (w == "on" || w == "all") { auto_summon_ = true; auto_summon_for_ = "all"; }
      else if (w == "staff") { auto_summon_ = true; auto_summon_for_ = "staff"; }
      else if (w == "off") auto_summon_ = false;
      else { say("Use: dbot autosummon on|staff|off"); return; }
      save_settings();
      say(auto_summon_ ? "Join requests are summoned automatically (" + auto_summon_for_ + ")." : "Join requests are not answered automatically.");
    } else if (is("log")) {
      if (events_.empty()) say("The log is empty.");
      for (std::size_t i = events_.size() > 10 ? events_.size() - 10 : 0; i < events_.size(); ++i) say(events_[i]);
    } else if (is("open")) {
      open_folder();
    } else if (is("reload")) {
      load();
      say("Settings reloaded: " + std::to_string(staff_.size()) + " staff, " + std::to_string(banned_.size()) + " banned.");
    } else {
      say("Unknown. Type dbot help.");
    }
  }

  fs::path dir_;
  HWND win_ = nullptr, readme_ = nullptr;
  HINSTANCE inst_ = nullptr;
  int page_ = 0, cur_page_ = -1;
  std::size_t log_shown_ = 0, log_base_ = 0;
  std::vector<std::pair<HWND, int>> pages_;
  bool enabled_ = false;
  std::uint64_t clock_ = 0, last_map_ms_ = 0, quiet_until_ = 0, last_sweep_ = 0, last_seen_save_ = 0, next_cmd_ = 0, next_reply_ = 0, next_summon_ = 0, who_until_ = 0;
  unsigned poll_ms_ = 0;
  bool primed_ = false, seen_dirty_ = false, who_active_ = false;
  int who_got_ = 0, who_lines_ = 0;
  chatlog::DreamTracker tracker_;
  // settings
  bool greeter_ = false, skip_staff_ = true, greet_emote_ = false, reply_on_ = true, auto_summon_ = false, roster_auto_ = false, roster_who_ = true;
  std::string greet_for_ = "all", auto_summon_for_ = "all";
  int cooldown_min_ = 60, greet_max_ = 4, greet_delay_ = 3, regrace_ = 120, banish_after_ = 3, max_bans_hour_ = 20;
  // data
  std::vector<std::string> staff_, greetings_, greetings_back_, greet_list_, roster_;
  std::vector<BanInfo> banned_;
  std::time_t roster_time_ = 0;
  std::map<std::string, std::time_t> seen_;
  std::map<std::uint32_t, std::string> here_;
  std::map<std::string, std::uint64_t> summoned_, gone_, last_eject_, last_greet_, join_seen_;
  std::map<std::uint32_t, int> sweep_tries_;
  std::map<std::string, int> reject_seen_;
  std::map<std::string, std::vector<std::uint64_t>> staff_use_;
  std::vector<std::uint64_t> greet_times_;
  std::deque<Cmd> cmds_;
  std::deque<std::pair<std::string, std::string>> replies_;
  std::deque<std::string> summons_;
  struct Greet { std::uint64_t at; std::string key, text; };
  std::vector<Greet> greets_;
  std::deque<std::string> events_;
};

namespace {
LRESULT CALLBACK wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (!g_bot) return DefWindowProcA(h, m, w, l);
  switch (m) {
    case WM_COMMAND: {
      const int id = LOWORD(w);
      const int code = HIWORD(w);
      const bool setting = id == CK_REPLY || id == CK_GREETER || id == CK_SKIPSTAFF || id == CK_EMOTE || id == CK_AUTOSUM || id == CK_ROSTERAUTO || id == CK_ROSTERWHO;
      if (code == BN_CLICKED && setting) g_bot->window_setting_changed();  // switches take effect at once
      else if (code == CBN_SELCHANGE && (id == CB_GREETFOR || id == CB_SUMFOR)) g_bot->window_setting_changed();
      else if (code == BN_CLICKED) g_bot->window_command(id);
      return 0;
    }
    case WM_NOTIFY:
      if (reinterpret_cast<NMHDR*>(l)->idFrom == ID_TAB && reinterpret_cast<NMHDR*>(l)->code == TCN_SELCHANGE) g_bot->window_page_changed();
      return 0;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: g_bot->window_closed(); return 0;
    default: return DefWindowProcA(h, m, w, l);
  }
}
}  // namespace

FURN_DEFINE_MODULE(DreamBot, "Dream Bot", "1.0.0", "Furnarchy 4", "Dream-owner helper: staff bans by whisper, greeter, summoning, full log")
