// Chat Logger: saves what you see in chat to text files, one file per day, per dream, or per dream and day.
// Commands: scene start [title] / scene stop; chatlog [help|on|off|status|mode day|dream|both|whispers on|off|emotes on|off|system on|off|time on|off|open]
#include <windows.h>
#include <shellapi.h>

#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>

#include "chatlog_logic.hpp"
#include "furn/module.hpp"

namespace fs = std::filesystem;
using namespace chatlog;

class ChatLog final : public furn::Module {
 public:
  explicit ChatLog(const FurnHost& h) : Module(h) {}

  void on_start() override {
    register_command("chatlog");
    register_command("scene");
    dir_ = fs::path(data_dir()) / "chatlog";
    std::error_code ec;
    fs::create_directories(dir_ / "logs", ec);
    load();
  }
  void on_enable(bool e) override { enabled_ = e; }
  void on_configure() override { open_folder(); }
  void on_disconnected() override { tracker_.reset(); }

  void announce(bool entered) {
    if (entered && on_) write(Entry{Kind::System, {}, "Entered: " + tracker_.current()}, true);
  }

  bool on_chatbox(std::string_view line) override {
    if (!enabled_) return false;
    if (const auto owner = parse_dream_owner(line)) announce(tracker_.on_owner(*owner, GetTickCount64()));
    return false;
  }

  void on_inbound(const FurnLine& line) override {
    if (!enabled_ || line.origin != FURN_ORIGIN_WIRE || !line.text) return;
    const std::string_view t = line.text;
    if (const std::string key = q_key(t); !key.empty()) {
      announce(tracker_.on_q(key, GetTickCount64()));
      return;
    }
    if (t[0] == '(') {
      if (const auto owner = parse_dream_owner(t)) { announce(tracker_.on_owner(*owner, GetTickCount64())); return; }
    }
    if (line.revision != FURN_REV_DRAFT || !on_ || t.empty() || t[0] != '(') return;
    const auto e = classify(t, player_name());
    if (!e) return;
    if (e->kind == Kind::Whisper && !whispers_) return;
    if ((e->kind == Kind::Emote || e->kind == Kind::Roll) && !emotes_) return;
    if (e->kind == Kind::System && !system_) return;
    write(*e, false);
  }

  bool on_command(const std::vector<std::string_view>& a) override {
    if (a.empty() || (a[0] != "chatlog" && a[0] != "scene")) return false;
    if (a[0] == "scene" || (a.size() > 1 && a[1] == "scene")) {
      const std::size_t first = a[0] == "scene" ? 1 : 2;
      const std::string verb = a.size() > first ? std::string(a[first]) : "status";
      std::string title;
      for (std::size_t i = first + 1; i < a.size(); ++i) title += (title.empty() ? "" : " ") + std::string(a[i]);
      if (verb == "start") scene_start(title);
      else if (verb == "stop" || verb == "end") scene_stop();
      else scene_status();
      return true;
    }
    const std::string sub = a.size() > 1 ? std::string(a[1]) : "status";
    const std::string val = a.size() > 2 ? std::string(a[2]) : "";
    const auto flag = [&](bool& f, const char* what) {
      if (val != "on" && val != "off") { speak("Usage: chatlog " + std::string(what) + " on|off", true); return; }
      f = val == "on";
      save();
      speak(std::string("Chat Logger: ") + what + " <b>" + (f ? "on" : "off") + "</b>.");
    };
    if (sub == "help") help();
    else if (sub == "on" || sub == "off") { on_ = sub == "on"; save(); speak(std::string("Chat Logger is <b>") + (on_ ? "logging" : "paused") + "</b>."); }
    else if (sub == "mode") {
      const auto m = parse_mode(val);
      if (!m) { speak("Usage: chatlog mode day|dream|both", true); return true; }
      mode_ = *m;
      save();
      speak(std::string("Chat Logger files: <b>") + mode_name(mode_) + "</b> (" + describe() + ").");
    }
    else if (sub == "whispers") flag(whispers_, "whispers");
    else if (sub == "emotes") flag(emotes_, "emotes");
    else if (sub == "system") flag(system_, "system lines");
    else if (sub == "time") flag(stamp_, "time stamps");
    else if (sub == "open") open_folder();
    else status();
    return true;
  }

 private:
  std::string describe() const {
    return mode_ == Mode::Day ? "one file per day" : mode_ == Mode::Dream ? "one file per dream" : "a folder per dream, one file per day inside it";
  }
  void help() {
    explain("<b>Chat Logger</b> saves chat to text files. Right-click its icon (or use chatlog open) to open the folder.");
    explain("chatlog on|off - start or pause logging");
    explain("chatlog mode day|dream|both - one file per day, per dream, or a folder per dream with a file per day");
    explain("chatlog whispers|emotes|system|time on|off - what goes in the files");
    explain("chatlog status - show the settings, chatlog open - open the log folder");
    explain("scene start [title] - also record everything into logs\\Scenes\\ (the normal logs keep going); scene stop - finish the scene");
  }
  void status() {
    explain(std::string("Chat Logger is ") + (on_ ? "logging" : "paused") + ", files: " + describe() + ".");
    explain(std::string("Whispers ") + (whispers_ ? "on" : "off") + ", emotes " + (emotes_ ? "on" : "off") + ", system lines " + (system_ ? "on" : "off") +
            ", time stamps " + (stamp_ ? "on" : "off") + ". Current dream: " + (tracker_.current().empty() ? "(unknown)" : furn::text::escape_markup(tracker_.current())));
    explain("Folder: " + furn::text::escape_markup((dir_ / "logs").string()));
  }
  void open_folder() {
    std::error_code ec;
    fs::create_directories(dir_ / "logs", ec);
    ShellExecuteA(nullptr, "open", (dir_ / "logs").string().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
  }
  void write(const Entry& e, bool header) {
    const std::time_t now = std::time(nullptr);
    const fs::path p = log_path(dir_ / "logs", mode_, tracker_.current(), date_text(now));
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::app | std::ios::binary);
    if (!f) return;
    if (header) f << "\r\n";
    f << format(e, stamp_ ? time_text(now) : "") << "\r\n";
    if (scene_on_) {
      std::ofstream sf(scene_path_, std::ios::app | std::ios::binary);
      if (sf) {
        if (header) sf << "\r\n";
        sf << format(e, stamp_ ? time_text(now) : "") << "\r\n";
      }
      if (!header && e.kind != Kind::System) {
        ++scene_lines_;
        if (!e.who.empty() && e.who.rfind("You ->", 0) != 0) scene_people_[e.who]++;
      }
    }
  }
  void scene_say(const std::string& s) { explain(s); }
  void scene_start(const std::string& title_in) {
    if (scene_on_) { scene_say("A scene is already being recorded (<b>scene stop</b> ends it)."); return; }
    scene_title_ = title_in.empty() ? "Untitled scene" : title_in.substr(0, 60);
    const std::time_t now = std::time(nullptr);
    scene_start_ = now;
    const fs::path dir = dir_ / "logs" / "Scenes";
    std::error_code ec;
    fs::create_directories(dir, ec);
    scene_path_ = dir / (date_text(now) + " " + sanitize(scene_title_) + ".log");
    for (int n = 2; fs::exists(scene_path_, ec); ++n) scene_path_ = dir / (date_text(now) + " " + sanitize(scene_title_) + " (" + std::to_string(n) + ").log");
    scene_lines_ = 0;
    scene_people_.clear();
    {
      std::ofstream f(scene_path_, std::ios::binary);
      f << "=== " << scene_title_ << " ===\r\nStarted " << date_text(now) << " " << time_text(now);
      if (!tracker_.current().empty()) f << " in " << tracker_.current();
      f << "\r\n\r\n";
    }
    scene_on_ = true;
    scene_say("Recording scene <b>" + furn::text::escape_markup(scene_title_) + "</b>. Type <b>scene stop</b> when it is over. It is also kept in the normal logs.");
  }
  void scene_stop() {
    if (!scene_on_) { scene_say("No scene is being recorded."); return; }
    const std::time_t now = std::time(nullptr);
    const long mins = static_cast<long>((now - scene_start_ + 30) / 60);
    std::string who;
    for (const auto& [n, c] : scene_people_) who += (who.empty() ? "" : ", ") + n;
    {
      std::ofstream f(scene_path_, std::ios::app | std::ios::binary);
      f << "\r\nEnded " << time_text(now) << " (" << (mins < 60 ? std::to_string(mins) + " min" : std::to_string(mins / 60) + " h " + std::to_string(mins % 60) + " min")
        << "). Speakers: " << (who.empty() ? "none" : who) << ". " << scene_lines_ << " line(s).\r\n";
    }
    scene_on_ = false;
    scene_say("Scene saved: <b>" + furn::text::escape_markup(scene_path_.filename().string()) + "</b> (" + std::to_string(scene_lines_) + " lines, " + std::to_string(scene_people_.size()) + " speakers) in the Scenes folder.");
  }
  void scene_status() {
    if (!scene_on_) { scene_say("No scene is being recorded. Use <b>scene start Title</b> and <b>scene stop</b>."); return; }
    scene_say("Recording <b>" + furn::text::escape_markup(scene_title_) + "</b>: " + std::to_string(scene_lines_) + " line(s), " + std::to_string(scene_people_.size()) + " speaker(s).");
  }
  void load() {
    std::ifstream s(dir_ / "settings.ini");
    for (std::string l; std::getline(s, l);) {
      while (!l.empty() && l.back() == '\r') l.pop_back();
      const auto eq = l.find('=');
      if (eq == std::string::npos) continue;
      const auto k = l.substr(0, eq), v = l.substr(eq + 1);
      if (k == "on") on_ = v != "0";
      else if (k == "mode") { if (const auto m = parse_mode(v)) mode_ = *m; }
      else if (k == "whispers") whispers_ = v != "0";
      else if (k == "emotes") emotes_ = v != "0";
      else if (k == "system") system_ = v != "0";
      else if (k == "time") stamp_ = v != "0";
    }
  }
  void save() {
    std::ofstream f(dir_ / "settings.ini", std::ios::trunc);
    f << "on=" << on_ << "\nmode=" << mode_name(mode_) << "\nwhispers=" << whispers_ << "\nemotes=" << emotes_ << "\nsystem=" << system_ << "\ntime=" << stamp_ << "\n";
  }

  fs::path dir_;
  bool enabled_ = false, on_ = true, whispers_ = false, emotes_ = true, system_ = true, stamp_ = true;
  Mode mode_ = Mode::DreamDay;
  DreamTracker tracker_;
  bool scene_on_ = false;
  fs::path scene_path_;
  std::string scene_title_;
  std::time_t scene_start_ = 0;
  int scene_lines_ = 0;
  std::map<std::string, int> scene_people_;
};

FURN_DEFINE_MODULE(ChatLog, "Chat Logger", "1.0.0", "Furnarchy 4", "Saves chat to text files, per day and/or per dream")
