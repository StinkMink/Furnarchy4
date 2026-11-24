// ToasterMadness module adapter: right-click a player -> "Toaster!" turns them into a toaster (only on your screen).
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

#include "furn/module.hpp"
#include "furn/text.hpp"
#include "toaster_logic.hpp"

namespace fs = std::filesystem;

class ToasterMadness final : public furn::Module {
 public:
  explicit ToasterMadness(const FurnHost& h) : Module(h) {}

  void on_start() override {
    dir_ = fs::path(data_dir());
    register_command("toaster");
    load();
    menu_id_ = menu_add("Toaster!");
    if (!menu_id_) speak("[f] ToasterMadness: the client's right-click menu can't be extended here; use <i>@toaster toggle name</i> instead.");
  }
  void on_stop() override {
    menu_remove(menu_id_);
    if (enabled_) revert_all();
  }
  void on_enable(bool on) override {
    enabled_ = on;
    if (on) { explain("ToasterMadness enabled! " + std::to_string(list_.size()) + " people are toasters."); refresh_all(true); }
    else { explain("ToasterMadness disabled!"); revert_all(); }
  }
  void on_logged_in() override { uid_name_.clear(); orig_.clear(); }
  void on_player_menu(std::string_view player) override {
    last_menu_player_ = std::string(player);
    menu_check(menu_id_, list_.has(player));
  }
  void on_menu_command(int id, std::string_view player) override {
    if (id != menu_id_) return;
    toggle(std::string(player));
  }

  void on_inbound(const FurnLine& line) override {
    if (!line.text) return;
    std::string_view t = line.text;
    if (t.size() > 11 && t[0] == '<') {  // keep uid -> name even while disabled so enabling later works
      if (auto n = toaster::create_line_name(t)) {
        const unsigned uid = furn::protocol::decode_b220(t.substr(1, 4));
        uid_name_[uid] = *n;
        remember(uid, t.substr(12 + n->size()));
      }
    } else if (t.size() > 7 && t[0] == 'B') {
      remember(furn::protocol::decode_b220(t.substr(1, 4)), t.substr(7));
    }
    if (!enabled_) return;
    auto r = toaster::rewrite(
        t, [this](unsigned uid) { const auto it = uid_name_.find(uid); return it != uid_name_.end() && list_.has(it->second); },
        [this](const std::string& n) { return list_.has(n); });
    if (r) revise_line(*r);
  }

  bool on_command(const std::vector<std::string_view>& a) override {
    if (a.empty()) return false;
    const std::string sub = a.size() > 1 ? furn::text::to_lower(a[1]) : "";
    if (sub == "clear") {
      const auto n = list_.size();
      revert_all();
      list_.clear();
      save();
      explain(std::to_string(n) + " toasters cleared!");
    } else if (sub == "list") {
      std::string o = std::to_string(list_.size()) + " toasters: ";
      bool first = true;
      for (const auto& n : list_.all()) { o += (first ? "" : ", ") + std::string("<i>") + n + "</i>"; first = false; }
      explain(o);
    } else if ((sub == "toggle" || sub == "add" || sub == "remove") && a.size() > 2) {
      std::string name;
      for (std::size_t i = 2; i < a.size(); ++i) name += (i > 2 ? " " : "") + std::string(a[i]);
      if (sub == "toggle") toggle(name);
      else if (sub == "add") { if (!list_.has(name)) toggle(name); }
      else if (list_.has(name)) toggle(name);
    } else {
      explain("ToasterMadness 1.0\nRight-click a player and choose <b>Toaster!</b> to toaster-fy or untoaster-fy them.\n"
              "<i>@toaster clear</i>, <i>@toaster list</i>, <i>@toaster toggle name</i>.\nThis module must be enabled to see the toasters; it only changes what you see.");
    }
    return true;
  }
  void on_configure() override { on_command({"toaster"}); }

 private:
  void toggle(const std::string& player) {
    if (player.empty()) return;
    const bool now = !list_.has(player);
    const unsigned uid = uid_of(player);
    if (now) list_.add(player); else list_.remove(player);
    save();
    if (uid) push_look(uid, now);
    explain(player + (now ? (enabled_ ? " is now a toaster!" : " will be a toaster once ToasterMadness is enabled!")
                          : (enabled_ ? " is no longer a toaster!" : " will no longer be a toaster!")));
  }
  unsigned uid_of(const std::string& name) const {
    for (const auto& [uid, n] : uid_name_) if (toaster::short_name(n) == toaster::short_name(name)) return uid;
    return 0;
  }
  /// Remembers a player's real colour code (any code that isn't already the toaster form of itself).
  void remember(unsigned uid, std::string_view after) {
    const std::size_t n = toaster::code_length(after);
    if (!n) return;
    const std::string c(after.substr(0, n));
    if (toaster::toast_colors(c) != c) orig_[uid] = c;
  }
  /// Re-sends the avatar's look with the toaster species when `as_toaster`, the real colours otherwise.
  void push_look(unsigned uid, bool as_toaster) {
    if (!enabled_ && as_toaster) return;
    const auto it = orig_.find(uid);
    if (it == orig_.end()) return;
    const std::string cl = world_create_line(uid);
    if (cl.size() < 12) return;
    const unsigned frame = furn::protocol::decode_b220(std::string_view(cl).substr(9, 2));
    send_to_client(toaster::update_line(uid, frame, as_toaster ? toaster::toast_colors(it->second) : it->second));
  }
  void refresh_all(bool as_toaster) {
    for (const auto& [uid, n] : uid_name_) if (list_.has(n)) push_look(uid, as_toaster);
  }
  void revert_all() {
    for (const auto& [uid, n] : uid_name_) if (list_.has(n)) push_look(uid, false);
  }
  void load() {
    std::ifstream f(dir_ / "toasters.txt", std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    list_.parse(ss.str());
  }
  void save() {
    std::error_code ec;
    fs::create_directories(dir_, ec);
    std::ofstream f(dir_ / "toasters.txt", std::ios::binary | std::ios::trunc);
    f << list_.serialize();
    if (!f) speak("ToasterMadness: couldn't save toasters.txt", true);
  }

  fs::path dir_;
  toaster::List list_;
  std::map<unsigned, std::string> uid_name_, orig_;
  std::string last_menu_player_;
  int menu_id_ = 0;
  bool enabled_ = false;
};

FURN_DEFINE_MODULE(ToasterMadness, "ToasterMadness", "1.0", "Furnarchy 4", "Turn players into toasters (species 118) from the right-click menu")
