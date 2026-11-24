// The Furnarchy scripting engine (GameMonkey), a core part of the proxy.
// Scripts live in <Furnarchy>\scripts\*.gm (imports in scripts\imports). Each script runs in its own gm machine and
// may define onRun, onKill, onInbound, onOutbound, onTick, onCommand and onChar. See scripts\scriptprimer.txt.
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <deque>
#include <functional>
#include <cstring>
#include <map>
#include <memory>
#include <regex>
#include <set>
#include <sstream>

#include "script_engine.hpp"
#include "furn/module.hpp"
#include "furn/protocol.hpp"
#include "furn/text.hpp"
#include "gm/gmCall.h"
#include "gm/gmMachine.h"
#include "gm/gmMachineLib.h"
#include "gm/gmThread.h"
#include "furn/script_util.hpp"

#undef GM_THREAD_ARG
#define GM_THREAD_ARG t

namespace fs = std::filesystem;

class ScriptsModule;
static ScriptsModule* g_mod = nullptr;

struct Term;
struct ScriptInst {
  int id = 0;
  std::string name;
  std::vector<std::string> args;
  fs::path file;
  gmMachine machine;
  gmFunctionObject *on_run = nullptr, *on_kill = nullptr, *on_tick = nullptr, *on_cmd = nullptr, *on_in = nullptr, *on_out = nullptr, *on_char = nullptr;
  bool dying = false, killed = false;
  int exit_code = 0;
  int desctag = -1;
  unsigned gc_ms = 0;
  std::map<std::string, std::map<std::string, std::string>> db;  // section -> key -> value
  bool db_open = false;
  std::vector<std::string> last_caps;
  std::vector<Term*> terms;
  std::uint32_t rng = 0x9E3779B9u;
};

namespace {

ScriptInst* inst_of(gmThread* t) { return static_cast<ScriptInst*>(t->GetMachine()->m_userParam); }

std::string var2str(const gmVariable& var) {
  std::ostringstream ss;
  switch (var.m_type) {
    case GM_INT: ss << var.m_value.m_int; break;
    case GM_FLOAT: ss << var.m_value.m_float; break;
    case GM_STRING: ss << ((gmStringObject*)var.m_value.m_ref)->GetString(); break;
    case GM_NULL: ss << "null"; break;
    case GM_TABLE: {
      auto* table = (gmTableObject*)var.m_value.m_ref;
      gmTableIterator iter;
      ss << "{";
      for (gmTableNode* n = table->GetFirst(iter); n; n = table->GetNext(iter)) {
        ss << (iter == 1 ? " " : ", ");
        if (n->m_key.m_type != GM_INT) ss << var2str(n->m_key) << "=";
        if (n->m_value.m_type == GM_STRING) ss << "\"" << var2str(n->m_value) << "\"";
        else ss << var2str(n->m_value);
      }
      ss << " }";
      break;
    }
    default: ss << "<" << var.m_type << ">"; break;
  }
  return ss.str();
}
std::string joined(gmThread* t, int from = 0) {
  std::string s;
  for (int i = from; i < t->GetNumParams(); ++i) s += var2str(t->Param(i));
  return s;
}
std::string str_param(gmThread* t, int i) { return t->Param(i).m_type == GM_STRING ? ((gmStringObject*)t->Param(i).m_value.m_ref)->GetString() : var2str(t->Param(i)); }
void push_str(gmThread* t, const std::string& s) { t->PushNewString(s.c_str(), static_cast<int>(s.size())); }
void push_strs(gmThread* t, const std::string& s) { push_str(t, s); }
int to_int(const gmVariable& v) {
  switch (v.m_type) {
    case GM_INT: return v.m_value.m_int;
    case GM_FLOAT: return static_cast<int>(v.m_value.m_float);
    case GM_STRING: return std::atoi(((gmStringObject*)v.m_value.m_ref)->GetString());
    default: return 0;
  }
}
}  // namespace

// ---------------------------------------------------------------------------------------------------------
// Terminals: a small window with an output box and an input line.
struct Term {
  int id = 0;
  ScriptInst* owner = nullptr;
  HWND wnd = nullptr, out = nullptr, in = nullptr;
  gmFunctionObject *on_input = nullptr, *on_destroy = nullptr;
  std::string title = "Terminal";
};

class ScriptsModule final : public furn::Module, public furn::win::ScriptEngine {
 public:
  ScriptsModule(const FurnHost& h, fs::path root) : Module(h), root_(std::move(root)) { g_mod = this; enabled_ = true; }
  ~ScriptsModule() override { g_mod = nullptr; }

  // ---- ScriptEngine interface (used by the Runtime) ----------------------------------------------------------
  void start() override { on_start(); }
  void stop() override { on_stop(); }
  void tick(unsigned ms) override { on_tick(ms); }
  void line(furn::Line& l, bool inbound) override { line_event(l, inbound); }
  bool command(const std::vector<std::string_view>& argv) override { return on_command(argv); }
  bool key(unsigned vk, bool shift) override { return on_key(vk, shift); }
  std::string state() override { return build_state(); }
  int script_run(const std::string& name, const std::string& args) override {
    std::vector<std::string> v;
    std::istringstream is(args);
    for (std::string w; is >> w;) v.push_back(w);
    return run(name, v);
  }
  int script_kill(const std::string& w) override {
    int n = 0;
    for (auto& s : scripts_) if (!s->killed && (furn::text::iequals(s->name, w) || std::to_string(s->id) == w)) { kill_now(*s, 0); ++n; }
    reap();
    return n;
  }
  void script_autorun(const std::string& n, bool on) override { if (on) autorun_.insert(n); else autorun_.erase(n); save_autorun(); state_dirty_ = true; }
  std::string scripts_path() override { return scripts_dir_.string(); }

  // ---- module events -------------------------------------------------------------------------------------
  void on_start() override {
    scripts_dir_ = root_ / "scripts";
    started_ = std::chrono::steady_clock::now();
    std::error_code ec;
    fs::create_directories(scripts_dir_ / "imports", ec);
    fs::create_directories(scripts_dir_ / "logs", ec);
    fs::create_directories(scripts_dir_ / "dbs", ec);
    load_autorun();
    for (const auto& n : autorun_) run(n, {});
  }
  void on_stop() override {
    for (auto& s : scripts_) kill_now(*s, 0);
    scripts_.clear();
    write_state();
  }
  void on_tick(unsigned ms) override {
    if (!enabled_) return;
    for (auto& s : scripts_) {
      if (s->killed) continue;
      if (s->on_tick) call(*s, s->on_tick, {Arg(static_cast<int>(ms))});
      s->gc_ms += ms;
      if (s->gc_ms > 10000) { s->gc_ms = 0; s->machine.CollectGarbage(); }
    }
    reap();
    if (++state_tick_ >= 6) { state_tick_ = 0; if (state_dirty_) write_state(); }
  }
  bool on_command(const std::vector<std::string_view>& argv) override {
    if (argv.empty()) return false;
    const std::string cmd = furn::text::to_lower(argv[0]);
    if (cmd == "script" || cmd == "scripts") return script_command(argv);
    if (cmd == "scrun" || cmd == "sckill") {  // Furnarchy 2 spellings: @scrun name args..., @sckill name
      std::vector<std::string_view> v2{argv[0], cmd == "scrun" ? "run" : "kill"};
      v2.insert(v2.end(), argv.begin() + 1, argv.end());
      return script_command(v2);
    }
    std::vector<std::string> v;
    for (auto a : argv) v.emplace_back(a);
    bool handled = false;
    for (auto& s : scripts_) {
      if (s->killed || !s->on_cmd) continue;
      const auto r = call(*s, s->on_cmd, {}, &v);
      if (r.type == GM_INT && r.i) handled = true;
    }
    reap();
    return handled;
  }
  bool on_key(unsigned vk, bool shift) override {
    int ch = 0;
    if (vk >= 'A' && vk <= 'Z') ch = shift ? static_cast<int>(vk) : static_cast<int>(vk) + 32;
    else if (vk >= '0' && vk <= '9') ch = static_cast<int>(vk);
    else if (vk == ' ') ch = ' ';
    else if (vk == VK_RETURN) ch = '\r';
    else if (vk == VK_ESCAPE) ch = 27;
    else if (vk == VK_BACK) ch = 8;
    else if (vk == VK_TAB) ch = '\t';
    else ch = static_cast<int>(vk) + 256;  // other keys: VK + 256
    bool handled = false;
    for (auto& s : scripts_) {
      if (s->killed || !s->on_char) continue;
      const auto r = call(*s, s->on_char, {Arg(ch), Arg(1)});
      if (r.type == GM_INT && r.i) handled = true;
    }
    return handled;
  }

  // ---- API used by the library functions -----------------------------------------------------------------------
  struct Arg { enum K { I, S } k; int i = 0; std::string s; explicit Arg(int v) : k(I), i(v) {} explicit Arg(std::string v) : k(S), s(std::move(v)) {} };
  struct Ret { int type = GM_NULL; int i = 0; std::string s; };

  Ret call(ScriptInst& s, gmFunctionObject* fn, std::initializer_list<Arg> args, const std::vector<std::string>* table = nullptr) {
    Ret r;
    if (!fn || s.killed) return r;
    gmCall c;
    c.BeginFunction(&s.machine, fn);
    for (const auto& a : args) { if (a.k == Arg::I) c.AddParamInt(a.i); else c.AddParamString(a.s.c_str()); }
    if (table) {
      gmTableObject* t = s.machine.AllocTableObject();
      for (std::size_t i = 0; i < table->size(); ++i) t->Set(&s.machine, static_cast<int>(i), gmVariable(s.machine.AllocStringObject((*table)[i].c_str())));
      c.AddParamTable(t);
    }
    int tid = GM_INVALID_THREAD;
    ++depth_;
    c.End(&tid);
    --depth_;
    struct Flusher { ScriptsModule* e; ~Flusher() { e->flush_deferred(); } } flusher{this};
    if (tid != GM_INVALID_THREAD && s.machine.GetThread(tid)) { report_errors(s, "exception"); return r; }
    const gmVariable v = c.GetReturnedVariable();
    r.type = v.m_type;
    if (v.m_type == GM_INT) r.i = v.m_value.m_int;
    else if (v.m_type == GM_STRING) r.s = ((gmStringObject*)v.m_value.m_ref)->GetString();
    return r;
  }
  // Anything a script asks the proxy to do while its code is running is queued and done afterwards: speak() and
  // netInLine() push a line through the pipeline, which calls scripts again, and a gm machine must not be re-entered
  // while it is still inside a library call.
  std::deque<std::function<void()>> deferred_;
  int depth_ = 0;
  bool flushing_ = false;
  void defer_or_run(std::function<void()> f) { if (depth_ > 0 || flushing_) deferred_.push_back(std::move(f)); else f(); }
  void flush_deferred() {
    if (depth_ > 0 || flushing_) return;
    flushing_ = true;
    while (!deferred_.empty()) { auto f = std::move(deferred_.front()); deferred_.pop_front(); f(); }
    flushing_ = false;
  }
  void script_speak(const std::string& s, bool err = false) { defer_or_run([this, s, err] { speak(s, err); }); }
  static std::string no_nl(std::string s) { while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back(); return s; }
  void net_in(const std::string& s) { defer_or_run([this, l = no_nl(s)] { send_to_client(l); }); }
  void net_out(const std::string& s) { defer_or_run([this, l = no_nl(s)] { send_to_server(l); }); }
  void cmd(const std::string& c, bool noecho) { defer_or_run([this, c, noecho] { run_command(c, noecho); }); }
  int in_count() const { return in_count_; }
  int out_count() const { return out_count_; }
  int next_line() { return ++line_counter_; }
  unsigned uptime() const { return static_cast<unsigned>(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - started_).count()); }
  const fs::path& scripts_dir() const { return scripts_dir_; }
  void request_exit(ScriptInst& s, int code) { s.dying = true; s.exit_code = code; }
  void log_for(ScriptInst& s, const std::string& line) {
    std::ofstream f(scripts_dir_ / "logs" / (s.name + ".log"), std::ios::app);
    f << line << "\n";
  }
  void touch_state() { state_dirty_ = true; }
  void update_key_capture() {
    bool want = false;
    for (auto& s : scripts_) if (!s->killed && s->on_char) want = true;
    if (want != key_capture_) { key_capture_ = want; key_capture(want); }
  }
  using Module::desctag_register;
  using Module::desctag_set;
  using Module::desctag_unregister;
  using Module::player_name;
  using Module::self_colors;
  using Module::self_description;
  using Module::world_avatars;
  using Module::world_self;
  using Module::world_create_line;
  using Module::client_window;
  std::vector<std::unique_ptr<ScriptInst>>& all() { return scripts_; }
  ScriptInst* find(int id) { for (auto& s : scripts_) if (s->id == id && !s->killed) return s.get(); return nullptr; }
  fs::path resolve_script(const std::string& name) const {
    for (const char* ext : {".gm", ".gm.txt"}) { const auto p = scripts_dir_ / (name + ext); if (fs::exists(p)) return p; }
    return {};
  }
  void report_errors(ScriptInst& s, const char* what) {
    gmLog& lg = s.machine.GetLog();
    bool first = true;
    const char* sz;
    while ((sz = lg.GetEntry(first))) {
      std::string text(sz);
      std::replace(text.begin(), text.end(), '\r', ' ');
      std::istringstream is(text);
      for (std::string l; std::getline(is, l);) if (!furn::text::trim(l).empty()) { speak("[f] script " + s.name + ": " + furn::text::escape_markup(l), true); log_for(s, std::string(what) + ": " + l); }
    }
  }

  // ---- running scripts --------------------------------------------------------------------------------------------
  int run(const std::string& name, const std::vector<std::string>& args);  // defined below, needs the library
  void kill_now(ScriptInst& s, int code);

 private:
  void line_event(furn::Line& l, bool inbound) {
    if (!enabled_ || l.text.empty()) return;
    (inbound ? in_count_ : out_count_)++;
    std::string cur = l.text;
    bool changed = false;
    for (auto& s : scripts_) {
      auto* fn = inbound ? s->on_in : s->on_out;
      if (s->killed || !fn) continue;
      const auto r = call(*s, fn, {Arg(cur), Arg(l.origin == furn::Origin::Wire ? 0 : 1), Arg(static_cast<int>(l.number))});
      if (r.type == GM_STRING) {
        if (r.s.empty()) { l.cancel(); reap(); return; }
        cur = r.s;
        changed = true;
      }
    }
    if (changed) l.text = cur;
    reap();
  }
  bool script_command(const std::vector<std::string_view>& a) {
    const std::string sub = a.size() > 1 ? furn::text::to_lower(a[1]) : "";
    if (sub.empty() || sub == "list") { list_to_chat(); return true; }
    if (sub == "run" && a.size() > 2) {
      std::vector<std::string> args;
      for (std::size_t i = 3; i < a.size(); ++i) args.emplace_back(a[i]);
      const int id = run(std::string(a[2]), args);
      if (id) explain("Script " + std::string(a[2]) + " is running (id " + std::to_string(id) + ").");
      return true;
    }
    if (sub == "kill" && a.size() > 2) {
      const std::string w(a[2]);
      int n = 0;
      for (auto& s : scripts_) {
        if (s->killed) continue;
        if (furn::text::iequals(s->name, w) || std::to_string(s->id) == w) { kill_now(*s, 0); ++n; }
      }
      reap();
      explain(n ? std::to_string(n) + " script(s) killed." : "No running script by that name or id.");
      return true;
    }
    if (sub == "killall") { for (auto& s : scripts_) kill_now(*s, 0); reap(); explain("All scripts killed."); return true; }
    if (sub == "autorun" && a.size() > 3) {
      const std::string n(a[2]);
      if (a[3] == "on") autorun_.insert(n); else autorun_.erase(n);
      save_autorun();
      write_state();
      explain(n + (a[3] == "on" ? " will run when Furnarchy starts." : " won't run automatically."));
      return true;
    }
    if (sub == "restart" && a.size() > 2) {
      const std::string w(a[2]);
      std::vector<std::string> args;
      for (auto& s : scripts_) if (!s->killed && furn::text::iequals(s->name, w)) { args = s->args; kill_now(*s, 0); }
      reap();
      run(w, args);
      return true;
    }
    explain("@script list | run <name> [args] | kill <name|id> | killall | restart <name> | autorun <name> on|off\n"
            "Scripts are .gm files in the scripts folder. The Director module gives you a window for this.");
    return true;
  }
  void list_to_chat() {
    std::ostringstream o;
    o << "Running:";
    int n = 0;
    for (auto& s : scripts_) if (!s->killed) { o << " " << s->name << "(" << s->id << ")"; ++n; }
    if (!n) o << " none";
    o << "\nAvailable:";
    for (const auto& n2 : available()) o << " " << n2;
    explain(o.str());
  }
  std::vector<std::string> available() const {
    std::vector<std::string> v;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(scripts_dir_, ec)) {
      if (!e.is_regular_file()) continue;
      auto n = e.path().filename().string();
      if (n.size() > 3 && furn::text::to_lower(n.substr(n.size() - 3)) == ".gm") v.push_back(n.substr(0, n.size() - 3));
      else if (n.size() > 7 && furn::text::to_lower(n.substr(n.size() - 7)) == ".gm.txt") v.push_back(n.substr(0, n.size() - 7));
    }
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
    return v;
  }
  void reap() {
    bool any = false;
    for (auto& s : scripts_) if (s->dying && !s->killed) { kill_now(*s, s->exit_code); }
    for (std::size_t i = 0; i < scripts_.size();) {
      if (scripts_[i]->killed) { scripts_.erase(scripts_.begin() + static_cast<std::ptrdiff_t>(i)); any = true; }
      else ++i;
    }
    if (any) { update_key_capture(); state_dirty_ = true; write_state(); }
  }
  void load_autorun() {
    std::ifstream f(root_ / "data" / "scripts-autorun.txt");
    for (std::string l; std::getline(f, l);) { while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back(); if (!l.empty()) autorun_.insert(l); }
  }
  void save_autorun() {
    std::ofstream f(root_ / "data" / "scripts-autorun.txt", std::ios::trunc);
    for (const auto& n : autorun_) f << n << "\n";
  }
  std::string build_state() {
    std::ostringstream o;
    for (const auto& n : available()) o << "A|" << n << "|" << (autorun_.count(n) ? 1 : 0) << "\n";
    for (auto& s : scripts_) if (!s->killed) o << "R|" << s->id << "|" << s->name << "\n";
    return o.str();
  }
  void write_state() { state_dirty_ = false; }

  fs::path root_, scripts_dir_;
  std::vector<std::unique_ptr<ScriptInst>> scripts_;
  std::set<std::string> autorun_;
  std::chrono::steady_clock::time_point started_;
  bool enabled_ = false, autorun_done_ = false, state_dirty_ = false, key_capture_ = false;
  int next_id_ = 1, in_count_ = 0, out_count_ = 0, line_counter_ = 0, state_tick_ = 0;
  friend struct LibAccess;
};

// ---------------------------------------------------------------------------------------------------------
// The script library.
namespace {

#define MOD() (g_mod)

int GM_CDECL lib_tofloat(gmThread* t) { GM_CHECK_NUM_PARAMS(1); const auto& v = t->Param(0); float r = 0; if (v.m_type == GM_INT) r = static_cast<float>(v.m_value.m_int); else if (v.m_type == GM_FLOAT) r = v.m_value.m_float; else if (v.m_type == GM_STRING) r = static_cast<float>(std::atof(((gmStringObject*)v.m_value.m_ref)->GetString())); t->PushFloat(r); return GM_OK; }
int GM_CDECL lib_toint(gmThread* t) { GM_CHECK_NUM_PARAMS(1); t->PushInt(to_int(t->Param(0))); return GM_OK; }
int GM_CDECL lib_tostring(gmThread* t) { GM_CHECK_NUM_PARAMS(1); push_str(t, var2str(t->Param(0))); return GM_OK; }
int GM_CDECL lib_tochar(gmThread* t) { GM_CHECK_NUM_PARAMS(1); GM_CHECK_INT_PARAM(ch, 0); const char sz[2] = {static_cast<char>(ch), 0}; t->PushNewString(sz, 1); return GM_OK; }
int GM_CDECL lib_totypename(gmThread* t) { GM_CHECK_NUM_PARAMS(1); t->PushNewString(t->GetMachine()->GetTypeName(t->Param(0).m_type)); return GM_OK; }
int GM_CDECL lib_length(gmThread* t) {
  GM_CHECK_NUM_PARAMS(1);
  const auto& v = t->Param(0);
  t->PushInt(v.m_type == GM_STRING ? ((gmStringObject*)v.m_value.m_ref)->GetLength() : v.m_type == GM_TABLE ? ((gmTableObject*)v.m_value.m_ref)->Count() : 0);
  return GM_OK;
}
int GM_CDECL lib_stringtouint(gmThread* t) {
  GM_CHECK_NUM_PARAMS(1); GM_CHECK_STRING_PARAM(s, 0);
  const int radix = t->ParamInt(1, 10);
  t->PushInt(static_cast<int>(std::strtoul(s, nullptr, radix)));
  return GM_OK;
}
int GM_CDECL lib_uinttostring(gmThread* t) {
  GM_CHECK_NUM_PARAMS(1); GM_CHECK_INT_PARAM(n, 0);
  const int radix = std::clamp(t->ParamInt(1, 10), 2, 36);
  auto u = static_cast<unsigned>(n);
  std::string s;
  do { const unsigned d = u % static_cast<unsigned>(radix); s.insert(s.begin(), static_cast<char>(d < 10 ? '0' + d : 'a' + d - 10)); u /= static_cast<unsigned>(radix); } while (u);
  push_str(t, s);
  return GM_OK;
}
int GM_CDECL lib_b95toint(gmThread* t) { GM_CHECK_NUM_PARAMS(1); GM_CHECK_STRING_PARAM(s, 0); t->PushInt(static_cast<int>(furn::protocol::decode_b95(s))); return GM_OK; }
int GM_CDECL lib_b220toint(gmThread* t) { GM_CHECK_NUM_PARAMS(1); GM_CHECK_STRING_PARAM(s, 0); t->PushInt(static_cast<int>(furn::protocol::decode_b220(s))); return GM_OK; }
int GM_CDECL lib_inttob95(gmThread* t) { GM_CHECK_NUM_PARAMS(1); GM_CHECK_INT_PARAM(n, 0); push_str(t, furn::protocol::encode_b95(static_cast<unsigned>(n), static_cast<unsigned>(std::clamp(t->ParamInt(1, 1), 1, 3)))); return GM_OK; }
int GM_CDECL lib_inttob220(gmThread* t) { GM_CHECK_NUM_PARAMS(1); GM_CHECK_INT_PARAM(n, 0); push_str(t, furn::protocol::encode_b220(static_cast<unsigned>(n), static_cast<unsigned>(std::clamp(t->ParamInt(1, 1), 1, 4)))); return GM_OK; }

// ---- math
int GM_CDECL lib_abs(gmThread* t) { GM_CHECK_NUM_PARAMS(1); const auto& v = t->Param(0); if (v.m_type == GM_FLOAT) t->PushFloat(std::fabs(v.m_value.m_float)); else t->PushInt(std::abs(to_int(v))); return GM_OK; }
float fparam(gmThread* t) { const auto& v = t->Param(0); return v.m_type == GM_FLOAT ? v.m_value.m_float : static_cast<float>(to_int(v)); }
#define MATHFN(NAME, EXPR) int GM_CDECL NAME(gmThread* t) { GM_CHECK_NUM_PARAMS(1); const float x = fparam(t); t->PushFloat(EXPR); return GM_OK; }
MATHFN(lib_sqrt, std::sqrt(x)) MATHFN(lib_sin, std::sin(x)) MATHFN(lib_cos, std::cos(x)) MATHFN(lib_tan, std::tan(x))
MATHFN(lib_asin, std::asin(x)) MATHFN(lib_acos, std::acos(x)) MATHFN(lib_atan, std::atan(x))
int GM_CDECL lib_rand(gmThread* t) {
  auto* s = inst_of(t);
  s->rng = s->rng * 1664525u + 1013904223u;
  const int range = t->ParamInt(0, 0);
  t->PushInt(range > 0 ? static_cast<int>((s->rng >> 8) % static_cast<unsigned>(range)) : static_cast<int>((s->rng >> 8) & 0x7FFF));
  return GM_OK;
}
int GM_CDECL lib_randseed(gmThread* t) { GM_CHECK_NUM_PARAMS(1); GM_CHECK_INT_PARAM(n, 0); inst_of(t)->rng = static_cast<std::uint32_t>(n); return GM_OK; }

// ---- strings
int GM_CDECL lib_strcat(gmThread* t) { push_str(t, joined(t)); return GM_OK; }
int GM_CDECL lib_strcmp(gmThread* t) { GM_CHECK_NUM_PARAMS(2); GM_CHECK_STRING_PARAM(a, 0); GM_CHECK_STRING_PARAM(b, 1); t->PushInt(std::strcmp(a, b)); return GM_OK; }
int GM_CDECL lib_strcasecmp(gmThread* t) { GM_CHECK_NUM_PARAMS(2); GM_CHECK_STRING_PARAM(a, 0); GM_CHECK_STRING_PARAM(b, 1); const auto x = furn::text::to_lower(a), y = furn::text::to_lower(b); t->PushInt(x < y ? -1 : x > y ? 1 : 0); return GM_OK; }
int GM_CDECL lib_strlwr(gmThread* t) { GM_CHECK_NUM_PARAMS(1); GM_CHECK_STRING_PARAM(s, 0); push_str(t, furn::text::to_lower(s)); return GM_OK; }
int GM_CDECL lib_strupr(gmThread* t) { GM_CHECK_NUM_PARAMS(1); GM_CHECK_STRING_PARAM(s, 0); std::string r = s; for (auto& c : r) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32); push_str(t, r); return GM_OK; }
int GM_CDECL lib_strrev(gmThread* t) { GM_CHECK_NUM_PARAMS(1); GM_CHECK_STRING_PARAM(s, 0); std::string r = s; std::reverse(r.begin(), r.end()); push_str(t, r); return GM_OK; }
int GM_CDECL lib_strstr(gmThread* t) { GM_CHECK_NUM_PARAMS(2); GM_CHECK_STRING_PARAM(a, 0); GM_CHECK_STRING_PARAM(b, 1); const std::string s = a; const auto p = s.find(b); if (p == std::string::npos) t->PushNull(); else t->PushInt(static_cast<int>(p)); return GM_OK; }
int GM_CDECL lib_strfirst(gmThread* t) { GM_CHECK_NUM_PARAMS(2); GM_CHECK_STRING_PARAM(a, 0); GM_CHECK_STRING_PARAM(b, 1); const std::string s = a; const auto p = s.find_first_of(b); if (p == std::string::npos) t->PushNull(); else t->PushInt(static_cast<int>(p)); return GM_OK; }
int GM_CDECL lib_strlast(gmThread* t) { GM_CHECK_NUM_PARAMS(2); GM_CHECK_STRING_PARAM(a, 0); GM_CHECK_STRING_PARAM(b, 1); const std::string s = a; const auto p = s.find_last_of(b); if (p == std::string::npos) t->PushNull(); else t->PushInt(static_cast<int>(p)); return GM_OK; }
int GM_CDECL lib_strsub(gmThread* t) {
  GM_CHECK_NUM_PARAMS(2); GM_CHECK_STRING_PARAM(a, 0); GM_CHECK_INT_PARAM(off, 1);
  const std::string s = a;
  if (off < 0 || static_cast<std::size_t>(off) > s.size()) { push_str(t, ""); return GM_OK; }
  const int len = t->ParamInt(2, -1);
  push_str(t, len < 0 ? s.substr(static_cast<std::size_t>(off)) : s.substr(static_cast<std::size_t>(off), static_cast<std::size_t>(len)));
  return GM_OK;
}
int GM_CDECL lib_stresc(gmThread* t) {
  GM_CHECK_NUM_PARAMS(1); GM_CHECK_STRING_PARAM(a, 0);
  const int ch = t->ParamInt(1, '"');
  std::string out;
  const std::string s = a;
  for (std::size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\\' && i + 1 < s.size()) { out += s[i]; out += s[++i]; continue; }
    if (s[i] == static_cast<char>(ch)) out += '\\';
    out += s[i];
  }
  push_str(t, out);
  return GM_OK;
}
void push_list(gmThread* t, const std::vector<std::string>& v) {
  gmMachine* m = t->GetMachine();
  gmTableObject* tb = m->AllocTableObject();
  for (std::size_t i = 0; i < v.size(); ++i) tb->Set(m, static_cast<int>(i), gmVariable(m->AllocStringObject(v[i].c_str(), static_cast<int>(v[i].size()))));
  t->PushTable(tb);
}
int GM_CDECL lib_strtok(gmThread* t) {
  GM_CHECK_NUM_PARAMS(2); GM_CHECK_STRING_PARAM(a, 0); GM_CHECK_STRING_PARAM(d, 1);
  std::vector<std::string> v;
  std::string cur;
  const std::string delims = d;
  for (const char* p = a; *p; ++p) {
    if (delims.find(*p) != std::string::npos) { if (!cur.empty()) v.push_back(cur); cur.clear(); } else cur += *p;
  }
  if (!cur.empty()) v.push_back(cur);
  push_list(t, v);
  return GM_OK;
}
int GM_CDECL lib_strtokargs(gmThread* t) { GM_CHECK_NUM_PARAMS(1); GM_CHECK_STRING_PARAM(a, 0); push_list(t, scripts::tok_args(a)); return GM_OK; }
int GM_CDECL lib_toshortname(gmThread* t) { GM_CHECK_NUM_PARAMS(1); GM_CHECK_STRING_PARAM(a, 0); push_str(t, furn::protocol::make_shortname(a)); return GM_OK; }
int GM_CDECL lib_asciitolatin(gmThread* t) { GM_CHECK_NUM_PARAMS(1); GM_CHECK_STRING_PARAM(a, 0); push_str(t, scripts::ascii_to_latin(a)); return GM_OK; }
int GM_CDECL lib_split(gmThread* t) {
  GM_CHECK_NUM_PARAMS(1); GM_CHECK_STRING_PARAM(a, 0);
  const std::string sep = t->ParamString(1, " "), s = a;
  std::vector<std::string> v;
  if (sep.empty()) { push_list(t, {s}); return GM_OK; }
  std::size_t from = 0;
  while (from <= s.size()) {
    const auto p = s.find(sep, from);
    const auto piece = s.substr(from, p == std::string::npos ? std::string::npos : p - from);
    if (!piece.empty()) v.push_back(piece);
    if (p == std::string::npos) break;
    from = p + sep.size();
  }
  push_list(t, v);
  return GM_OK;
}
int GM_CDECL lib_join(gmThread* t) {
  GM_CHECK_NUM_PARAMS(1); GM_CHECK_TABLE_PARAM(tb, 0);
  const std::string sep = t->ParamString(1, " ");
  std::string s;
  gmTableIterator it;
  for (gmTableNode* n = tb->GetFirst(it); n; n = tb->GetNext(it)) { if (it != 1) s += sep; s += var2str(n->m_value); }
  push_str(t, s);
  return GM_OK;
}
int GM_CDECL lib_map(gmThread* t) {
  GM_CHECK_NUM_PARAMS(2); GM_CHECK_TABLE_PARAM(tb0, 0); GM_CHECK_FUNCTION_PARAM(fn, 1);
  gmMachine* m = t->GetMachine();
  gmTableObject* tb = tb0->Duplicate(m);
  gmTableIterator it;
  for (gmTableNode* n = tb->GetFirst(it); n; n = tb->GetNext(it)) {
    gmCall c;
    c.BeginFunction(m, fn);
    c.AddParam(n->m_value);
    int tid = GM_INVALID_THREAD;
    c.End(&tid);
    if (tid != GM_INVALID_THREAD && m->GetThread(tid)) { GM_EXCEPTION_MSG("map() function encountered an exception."); return GM_EXCEPTION; }
    n->m_value = c.GetReturnedVariable();
  }
  t->PushTable(tb);
  return GM_OK;
}
int GM_CDECL lib_slice(gmThread* t) {
  GM_CHECK_NUM_PARAMS(1); GM_CHECK_TABLE_PARAM(tb, 0);
  gmMachine* m = t->GetMachine();
  if (t->GetNumParams() == 1) { t->PushTable(tb->Duplicate(m)); return GM_OK; }
  gmTableObject* res = m->AllocTableObject();
  int len = 0;
  for (int a = 1; a < t->GetNumParams(); ++a) {
    GM_CHECK_TABLE_PARAM(r, a);
    const auto o = r->Get(gmVariable(0)), l = r->Get(gmVariable(1));
    const int off = std::max(o.m_type == GM_INT ? o.m_value.m_int : 0, 0);
    const int n = l.m_type == GM_INT ? l.m_value.m_int : -1;
    gmTableIterator it;
    gmTableNode* node = tb->GetFirst(it);
    for (int i = 0; i < off && node; node = tb->GetNext(it), ++i) {}
    for (int i = 0; i != n && node; node = tb->GetNext(it), ++i) res->Set(m, len++, node->m_value);
  }
  t->PushTable(res);
  return GM_OK;
}

// ---- regular expressions (ECMAScript flavour; case folding done by hand, never std::regex::icase)
struct ReState { std::vector<std::string> caps; };
// "\=" and friends (a backslash before a punctuation mark that needs none) make some regex libraries throw; drop it.
std::string tidy_escapes(const std::string& p) {
  std::string o;
  for (std::size_t i = 0; i < p.size(); ++i) {
    if (p[i] == '\\' && i + 1 < p.size()) {
      const char c = p[i + 1];
      const bool alnum = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
      if (!alnum && !std::strchr("^$\\.*+?()[]{}|/-", c) && static_cast<unsigned char>(c) < 128) { o += c; ++i; continue; }
      o += p[i]; o += c; ++i; continue;
    }
    o += p[i];
  }
  return o;
}
bool compile(const std::string& pat, bool icase, std::regex& out, std::string& err) {
  static std::map<std::string, std::regex> cache;  // compiling per inbound line is slow
  const std::string key = (icase ? "i:" : "c:") + pat;
  if (auto it = cache.find(key); it != cache.end()) { out = it->second; return true; }
  try {
    out = std::regex(tidy_escapes(icase ? scripts::fold_case(pat) : pat), std::regex::ECMAScript);
    if (cache.size() > 256) cache.clear();
    cache[key] = out;
    return true;
  }
  catch (const std::exception& e) { err = e.what(); return false; }
  catch (...) { err = "unknown error"; return false; }
}
// std::regex matches recursively (about 100+ bytes of stack per character), so a long line overflows the client's
// stack (exception c00000fd). Short subjects run in place; longer ones run on a helper thread with a 64 MB stack.
template <class F> DWORD WINAPI big_stack_proc(LPVOID p) {
  auto* c = static_cast<std::pair<F*, bool>*>(p);
  try { (*c->first)(); c->second = true; } catch (...) {}
  return 0;
}
template <class F> bool on_big_stack(F& f) {
  std::pair<F*, bool> ctx{&f, false};
  HANDLE th = CreateThread(nullptr, 64u << 20, big_stack_proc<F>, &ctx, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
  if (!th) return false;
  WaitForSingleObject(th, INFINITE);
  CloseHandle(th);
  return ctx.second;
}
constexpr std::size_t kInlineRegexMax = 160;
constexpr std::size_t kRegexMax = 20000;
template <class It, class M>
bool safe_regex_search(It b, It e, M& m, const std::regex& re) {
  const auto len = static_cast<std::size_t>(e - b);
  if (len > kRegexMax) return false;
  bool hit = false;
  auto run = [&] { hit = std::regex_search(b, e, m, re); };
  if (len <= kInlineRegexMax) { try { run(); } catch (...) { return false; } return hit; }
  if (!on_big_stack(run)) return false;
  return hit;
}
bool safe_search(const std::string& subj, std::smatch& m, const std::regex& re) { return safe_regex_search(subj.cbegin(), subj.cend(), m, re); }
int GM_CDECL lib_recap(gmThread* t) {
  GM_CHECK_NUM_PARAMS(1); GM_CHECK_INT_PARAM(i, 0);
  auto* s = inst_of(t);
  push_str(t, i >= 0 && static_cast<std::size_t>(i) < s->last_caps.size() ? s->last_caps[static_cast<std::size_t>(i)] : "");
  return GM_OK;
}
int do_match(gmThread* t, const std::string& subj, const std::string& pat, const std::string& flags) {
  auto* s = inst_of(t);
  s->last_caps.clear();
  std::regex re;
  std::string err;
  const bool ic = flags.find('i') != std::string::npos, inv = flags.find('v') != std::string::npos;
  if (!compile(pat, ic, re, err)) { GM_EXCEPTION_MSG("bad regular expression: %s", err.c_str()); return GM_EXCEPTION; }
  std::smatch m;
  const bool ok = safe_search(subj, m, re);
  if (ok) for (const auto& c : m) s->last_caps.push_back(c.str());
  t->PushInt((ok != inv) ? 1 : 0);
  return GM_OK;
}
int GM_CDECL lib_rematch2(gmThread* t) { GM_CHECK_NUM_PARAMS(2); GM_CHECK_STRING_PARAM(a, 0); GM_CHECK_STRING_PARAM(b, 1); return do_match(t, a, b, t->ParamString(2, "")); }
int GM_CDECL lib_rematch(gmThread* t) {  // deprecated "/pattern/flags" form
  GM_CHECK_NUM_PARAMS(2); GM_CHECK_STRING_PARAM(a, 0); GM_CHECK_STRING_PARAM(b, 1);
  const std::string op = b;
  if (op.size() < 2) { t->PushInt(0); return GM_OK; }
  const auto last = op.rfind(op[0]);
  if (last == 0 || last == std::string::npos) { t->PushInt(0); return GM_OK; }
  return do_match(t, a, op.substr(1, last - 1), op.substr(last + 1));
}
std::string expand_repl(const std::string& r, const std::smatch& m) {
  std::string out;
  for (std::size_t i = 0; i < r.size(); ++i) {
    if (r[i] == '\\' && i + 1 < r.size()) {
      const char c = r[i + 1];
      if (c >= '0' && c <= '9') { const auto k = static_cast<std::size_t>(c - '0'); if (k < m.size()) out += m[k].str(); ++i; continue; }
      out += c; ++i; continue;
    }
    out += r[i];
  }
  return out;
}
int do_subst(gmThread* t, const std::string& subj, const std::string& pat, const std::string& repl, const std::string& flags) {
  auto* s = inst_of(t);
  s->last_caps.clear();
  std::regex re;
  std::string err;
  if (!compile(pat, flags.find('i') != std::string::npos, re, err)) { GM_EXCEPTION_MSG("bad regular expression: %s", err.c_str()); return GM_EXCEPTION; }
  const bool global = flags.find('g') != std::string::npos;
  std::string out;
  auto begin = subj.cbegin();
  std::smatch m;
  bool first = true;
  if (subj.size() > kRegexMax) { push_str(t, subj); return GM_OK; }
  for (int guard = 0; guard < 4096; ++guard) {
    bool hit = false;
    hit = safe_regex_search(begin, subj.cend(), m, re);
    if (!hit) break;
    if (first) { for (const auto& c : m) s->last_caps.push_back(c.str()); first = false; }
    out.append(begin, m[0].first);
    out += expand_repl(repl, m);
    begin = m[0].second;
    if (m[0].length() == 0) { if (begin == subj.cend()) break; out += *begin; ++begin; }
    if (!global) break;
  }
  out.append(begin, subj.cend());
  push_str(t, out);
  return GM_OK;
}
int GM_CDECL lib_resubst2(gmThread* t) { GM_CHECK_NUM_PARAMS(3); GM_CHECK_STRING_PARAM(a, 0); GM_CHECK_STRING_PARAM(b, 1); GM_CHECK_STRING_PARAM(c, 2); return do_subst(t, a, b, c, t->ParamString(3, "")); }
int GM_CDECL lib_resubst(gmThread* t) {  // deprecated "s/pat/repl/flags"
  GM_CHECK_NUM_PARAMS(2); GM_CHECK_STRING_PARAM(a, 0); GM_CHECK_STRING_PARAM(b, 1);
  const std::string op = b;
  if (op.size() < 4 || op[0] != 's') { push_str(t, a); return GM_OK; }
  const char d = op[1];
  const auto p2 = op.find(d, 2);
  const auto p3 = p2 == std::string::npos ? p2 : op.find(d, p2 + 1);
  if (p3 == std::string::npos) { push_str(t, a); return GM_OK; }
  return do_subst(t, a, op.substr(2, p2 - 2), op.substr(p2 + 1, p3 - p2 - 1), op.substr(p3 + 1));
}

// ---- output / misc
int GM_CDECL lib_speak(gmThread* t) { MOD()->script_speak(joined(t)); return GM_OK; }
int GM_CDECL lib_errspeak(gmThread* t) { auto* s = inst_of(t); const auto m = joined(t); MOD()->script_speak(m, true); MOD()->log_for(*s, "error: " + m); return GM_OK; }
int GM_CDECL lib_print(gmThread* t) { auto* s = inst_of(t); MOD()->log_for(*s, joined(t)); return GM_OK; }
int GM_CDECL lib_log(gmThread* t) { auto* s = inst_of(t); MOD()->log_for(*s, joined(t)); return GM_OK; }
int GM_CDECL lib_command(gmThread* t) { GM_CHECK_NUM_PARAMS(1); GM_CHECK_STRING_PARAM(c, 0); MOD()->cmd(c, t->ParamInt(1, 0) != 0); return GM_OK; }
int GM_CDECL lib_exit(gmThread* t) { MOD()->request_exit(*inst_of(t), t->ParamInt(0, 0)); return GM_OK; }
int GM_CDECL lib_getargs(gmThread* t) {
  auto* s = inst_of(t);
  std::vector<std::string> v{s->name};
  v.insert(v.end(), s->args.begin(), s->args.end());
  push_list(t, v);
  return GM_OK;
}
int GM_CDECL lib_getscriptid(gmThread* t) { t->PushInt(inst_of(t)->id); return GM_OK; }
int GM_CDECL lib_collectgarbage(gmThread* t) { t->GetMachine()->CollectGarbage(t->ParamInt(0, 0) != 0); return GM_OK; }
int GM_CDECL lib_rgb(gmThread* t) { GM_CHECK_NUM_PARAMS(3); GM_CHECK_INT_PARAM(r, 0); GM_CHECK_INT_PARAM(g, 1); GM_CHECK_INT_PARAM(b, 2); t->PushInt(static_cast<int>(RGB(r & 255, g & 255, b & 255))); return GM_OK; }
int GM_CDECL lib_rgbunpack(gmThread* t) {
  GM_CHECK_NUM_PARAMS(1); GM_CHECK_INT_PARAM(c, 0);
  gmMachine* m = t->GetMachine();
  gmTableObject* tb = m->AllocTableObject();
  tb->Set(m, "r", gmVariable(static_cast<int>(GetRValue(static_cast<COLORREF>(c)))));
  tb->Set(m, "g", gmVariable(static_cast<int>(GetGValue(static_cast<COLORREF>(c)))));
  tb->Set(m, "b", gmVariable(static_cast<int>(GetBValue(static_cast<COLORREF>(c)))));
  t->PushTable(tb);
  return GM_OK;
}
int GM_CDECL lib_shiftstate(gmThread* t) { t->PushInt(GetKeyState(VK_SHIFT) & 0x8000 ? 1 : 0); return GM_OK; }
int GM_CDECL lib_ctrlstate(gmThread* t) { t->PushInt(GetKeyState(VK_CONTROL) & 0x8000 ? 1 : 0); return GM_OK; }
int GM_CDECL lib_altstate(gmThread* t) { t->PushInt(GetKeyState(VK_MENU) & 0x8000 ? 1 : 0); return GM_OK; }
int GM_CDECL lib_ignore(gmThread*) { return GM_OK; }  // needs client memory locations that the 2017 client profile doesn't have
int GM_CDECL lib_modfind(gmThread* t) { t->PushInt(-1); return GM_OK; }
int GM_CDECL lib_modmsg(gmThread* t) { t->PushInt(0); return GM_OK; }
int GM_CDECL lib_modmsgsz(gmThread* t) { push_str(t, ""); return GM_OK; }
int GM_CDECL lib_badgecancel(gmThread*) { return GM_OK; }

int GM_CDECL lib_getclipboard(gmThread* t) {
  std::string s;
  if (OpenClipboard(nullptr)) {
    if (HANDLE h = GetClipboardData(CF_TEXT)) if (const char* p = static_cast<const char*>(GlobalLock(h))) { s = p; GlobalUnlock(h); }
    CloseClipboard();
  }
  push_str(t, s);
  return GM_OK;
}
int GM_CDECL lib_setclipboard(gmThread* t) {
  GM_CHECK_NUM_PARAMS(1); GM_CHECK_STRING_PARAM(s, 0);
  if (OpenClipboard(nullptr)) {
    EmptyClipboard();
    const std::size_t n = std::strlen(s) + 1;
    if (HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, n)) { std::memcpy(GlobalLock(h), s, n); GlobalUnlock(h); SetClipboardData(CF_TEXT, h); }
    CloseClipboard();
  }
  return GM_OK;
}

// ---- time
int GM_CDECL lib_gettime(gmThread* t) { t->PushInt(static_cast<int>(std::time(nullptr))); return GM_OK; }
int GM_CDECL lib_tolocaltime(gmThread* t) {
  GM_CHECK_NUM_PARAMS(1); GM_CHECK_INT_PARAM(u, 0);
  const std::time_t tt = static_cast<std::time_t>(u);
  const std::tm* l = std::localtime(&tt);
  gmMachine* m = t->GetMachine();
  gmTableObject* tb = m->AllocTableObject();
  if (l) {
    tb->Set(m, "sec", gmVariable(l->tm_sec)); tb->Set(m, "min", gmVariable(l->tm_min)); tb->Set(m, "hour", gmVariable(l->tm_hour));
    tb->Set(m, "mday", gmVariable(l->tm_mday)); tb->Set(m, "mon", gmVariable(l->tm_mon + 1)); tb->Set(m, "year", gmVariable(l->tm_year + 1900));
    tb->Set(m, "wday", gmVariable(l->tm_wday)); tb->Set(m, "yday", gmVariable(l->tm_yday)); tb->Set(m, "isdst", gmVariable(l->tm_isdst));
  }
  t->PushTable(tb);
  return GM_OK;
}
int GM_CDECL lib_uptime(gmThread* t) { t->PushInt(static_cast<int>(MOD()->uptime())); return GM_OK; }

// ---- network
int GM_CDECL lib_countin(gmThread* t) { t->PushInt(MOD()->in_count()); return GM_OK; }
int GM_CDECL lib_countout(gmThread* t) { t->PushInt(MOD()->out_count()); return GM_OK; }
int GM_CDECL lib_netin(gmThread* t) { MOD()->net_in(joined(t)); return GM_OK; }
int GM_CDECL lib_netinline(gmThread* t) { MOD()->net_in(joined(t)); t->PushInt(MOD()->next_line()); return GM_OK; }
int GM_CDECL lib_colorspecies(gmThread* t) {
  GM_CHECK_NUM_PARAMS(1); GM_CHECK_STRING_PARAM(c, 0);
  t->PushInt(scripts::colour_species(c));
  return GM_OK;
}
int GM_CDECL lib_colorsetspecies(gmThread* t) {
  GM_CHECK_NUM_PARAMS(2); GM_CHECK_STRING_PARAM(c, 0); GM_CHECK_INT_PARAM(n, 1);
  push_str(t, scripts::colour_set_species(c, n));
  return GM_OK;
}
int GM_CDECL lib_netout(gmThread* t) { MOD()->net_out(joined(t)); return GM_OK; }
int GM_CDECL lib_netoutline(gmThread* t) { MOD()->net_out(joined(t)); t->PushInt(MOD()->next_line()); return GM_OK; }
int GM_CDECL lib_netscan(gmThread* t) {
  GM_CHECK_NUM_PARAMS(2); GM_CHECK_STRING_PARAM(p, 0); GM_CHECK_STRING_PARAM(s, 1);
  const auto r = scripts::net_scan(p, s);
  if (!r) { t->PushNull(); return GM_OK; }
  gmMachine* m = t->GetMachine();
  gmTableObject* tb = m->AllocTableObject();
  int i = 0;
  for (const auto& it : *r) {
    if (std::holds_alternative<int>(it)) tb->Set(m, i++, gmVariable(std::get<int>(it)));
    else { const auto& v = std::get<std::string>(it); tb->Set(m, i++, gmVariable(m->AllocStringObject(v.c_str(), static_cast<int>(v.size())))); }
  }
  t->PushTable(tb);
  return GM_OK;
}
void set_str(gmMachine* m, gmTableObject* tb, const char* k, const std::string& v) { tb->Set(m, k, gmVariable(m->AllocStringObject(v.c_str(), static_cast<int>(v.size())))); }
int GM_CDECL lib_parsechat(gmThread* t) {
  GM_CHECK_NUM_PARAMS(1); GM_CHECK_STRING_PARAM(l, 0);
  const auto c = scripts::parse_chat(l);
  if (!c) { t->PushNull(); return GM_OK; }
  gmMachine* m = t->GetMachine();
  gmTableObject* tb = m->AllocTableObject();
  tb->Set(m, "type", gmVariable(c->type));
  if (c->type != scripts::kEmit) { set_str(m, tb, "from", c->from); set_str(m, tb, "from_short", c->from_short); }
  set_str(m, tb, "message", c->message);
  t->PushTable(tb);
  return GM_OK;
}

// ---- database: one ini-style file per script
fs::path db_path(ScriptInst& s) { return MOD()->scripts_dir() / "dbs" / (s.name + ".ini"); }
void db_load(ScriptInst& s) {
  s.db.clear();
  std::ifstream f(db_path(s));
  std::string sec;
  for (std::string l; std::getline(f, l);) {
    if (!l.empty() && l.back() == '\r') l.pop_back();
    if (l.size() > 2 && l.front() == '[' && l.back() == ']') { sec = l.substr(1, l.size() - 2); continue; }
    const auto eq = l.find('=');
    if (eq != std::string::npos) s.db[sec][l.substr(0, eq)] = l.substr(eq + 1);
  }
}
void db_save(ScriptInst& s) {
  std::ofstream f(db_path(s), std::ios::trunc);
  for (const auto& [sec, kv] : s.db) {
    if (kv.empty()) continue;
    if (!sec.empty()) f << "[" << sec << "]\n";
    for (const auto& [k, v] : kv) f << k << "=" << v << "\n";
  }
}
int GM_CDECL lib_dbopen(gmThread* t) { auto* s = inst_of(t); db_load(*s); s->db_open = true; return GM_OK; }
int GM_CDECL lib_dbclose(gmThread* t) { auto* s = inst_of(t); if (s->db_open) db_save(*s); s->db_open = false; return GM_OK; }
int GM_CDECL lib_dbread(gmThread* t) {
  GM_CHECK_NUM_PARAMS(1); GM_CHECK_STRING_PARAM(k, 0);
  auto* s = inst_of(t);
  const auto sec = s->db.find(t->ParamString(1, ""));
  if (sec != s->db.end()) { const auto v = sec->second.find(k); if (v != sec->second.end()) { push_str(t, v->second); return GM_OK; } }
  push_str(t, "");
  return GM_OK;
}
int GM_CDECL lib_dbwrite(gmThread* t) {
  GM_CHECK_NUM_PARAMS(2); GM_CHECK_STRING_PARAM(k, 0);
  auto* s = inst_of(t);
  s->db[t->ParamString(2, "")][k] = str_param(t, 1);
  return GM_OK;
}
int GM_CDECL lib_dberase(gmThread* t) { GM_CHECK_NUM_PARAMS(1); GM_CHECK_STRING_PARAM(k, 0); inst_of(t)->db[t->ParamString(1, "")].erase(k); return GM_OK; }
int GM_CDECL lib_dberasesection(gmThread* t) { inst_of(t)->db.erase(t->ParamString(0, "")); return GM_OK; }
int GM_CDECL lib_dbpurge(gmThread* t) { auto* s = inst_of(t); s->db.clear(); std::error_code ec; fs::remove(db_path(*s), ec); return GM_OK; }
int GM_CDECL lib_dbcount(gmThread* t) { auto* s = inst_of(t); const auto it = s->db.find(t->ParamString(0, "")); t->PushInt(it == s->db.end() ? 0 : static_cast<int>(it->second.size())); return GM_OK; }
int GM_CDECL lib_dbcountsections(gmThread* t) { t->PushInt(static_cast<int>(inst_of(t)->db.size())); return GM_OK; }
int GM_CDECL lib_dbreadat(gmThread* t) {
  GM_CHECK_NUM_PARAMS(1); GM_CHECK_INT_PARAM(idx, 0);
  auto* s = inst_of(t);
  const auto it = s->db.find(t->ParamString(1, ""));
  if (it == s->db.end() || idx < 0 || static_cast<std::size_t>(idx) >= it->second.size()) { t->PushNull(); return GM_OK; }
  auto kv = it->second.begin();
  std::advance(kv, idx);
  gmMachine* m = t->GetMachine();
  gmTableObject* tb = m->AllocTableObject();
  set_str(m, tb, "key", kv->first);
  set_str(m, tb, "value", kv->second);
  t->PushTable(tb);
  return GM_OK;
}
int GM_CDECL lib_dbreadsectionname(gmThread* t) {
  GM_CHECK_NUM_PARAMS(1); GM_CHECK_INT_PARAM(idx, 0);
  auto* s = inst_of(t);
  if (idx < 0 || static_cast<std::size_t>(idx) >= s->db.size()) { t->PushNull(); return GM_OK; }
  auto it = s->db.begin();
  std::advance(it, idx);
  push_str(t, it->first);
  return GM_OK;
}

// ---- world
int GM_CDECL lib_getname(gmThread* t) { push_str(t, MOD()->player_name()); return GM_OK; }
int GM_CDECL lib_getdesc(gmThread* t) { push_str(t, MOD()->self_description()); return GM_OK; }
int GM_CDECL lib_getcolors(gmThread* t) { push_str(t, MOD()->self_colors()); return GM_OK; }
int GM_CDECL lib_getpos(gmThread* t) {
  FurnAvatar a{};
  gmMachine* m = t->GetMachine();
  if (!MOD()->world_self(a)) { t->PushNull(); return GM_OK; }
  gmTableObject* tb = m->AllocTableObject();
  tb->Set(m, "x", gmVariable(static_cast<int>(a.x)));
  tb->Set(m, "y", gmVariable(static_cast<int>(a.y)));
  t->PushTable(tb);
  return GM_OK;
}
int GM_CDECL lib_getmonsters(gmThread* t) {
  gmMachine* m = t->GetMachine();
  gmTableObject* tb = m->AllocTableObject();
  int i = 0;
  for (const auto& a : MOD()->world_avatars()) tb->Set(m, i++, gmVariable(static_cast<int>(a.uid)));
  t->PushTable(tb);
  return GM_OK;
}
int GM_CDECL lib_getmonsterinfo(gmThread* t) {
  GM_CHECK_NUM_PARAMS(1);
  const auto& p = t->Param(0);
  std::optional<FurnAvatar> found;
  for (const auto& a : MOD()->world_avatars()) {
    if (p.m_type == GM_INT ? static_cast<int>(a.uid) == p.m_value.m_int : furn::protocol::make_shortname(a.name) == furn::protocol::make_shortname(var2str(p))) { found = a; break; }
  }
  if (!found) { t->PushNull(); return GM_OK; }
  gmMachine* m = t->GetMachine();
  gmTableObject* tb = m->AllocTableObject();
  tb->Set(m, "guid", gmVariable(static_cast<int>(found->uid)));
  set_str(m, tb, "name", found->name);
  gmTableObject* pos = m->AllocTableObject();
  pos->Set(m, "x", gmVariable(static_cast<int>(found->x)));
  pos->Set(m, "y", gmVariable(static_cast<int>(found->y)));
  tb->Set(m, "pos", gmVariable(pos));
  tb->Set(m, "frame", gmVariable(static_cast<int>(found->frame)));
  tb->Set(m, "visible", gmVariable(1));
  tb->Set(m, "has_profile", gmVariable(0));
  const std::string cl = MOD()->world_create_line(found->uid);
  std::string colors;
  if (cl.size() > 12) {
    const std::size_t at = 12 + static_cast<std::size_t>(std::max(0, static_cast<int>(static_cast<unsigned char>(cl[11])) - 35));
    if (at < cl.size()) { const std::size_t n = cl[at] == 't' ? 14 : cl[at] == 'w' ? 16 : 0; if (n && at + n <= cl.size()) colors = cl.substr(at, n); }
  }
  set_str(m, tb, "color", colors);
  t->PushTable(tb);
  return GM_OK;
}
int GM_CDECL lib_desctag(gmThread* t) {
  GM_CHECK_NUM_PARAMS(1); GM_CHECK_STRING_PARAM(tag, 0);
  auto* s = inst_of(t);
  if (s->desctag < 0) s->desctag = MOD()->desctag_register();
  MOD()->desctag_set(s->desctag, tag);
  return GM_OK;
}
int GM_CDECL lib_flashwindow(gmThread*) {
  if (HWND w = static_cast<HWND>(MOD()->client_window())) if (GetForegroundWindow() != w) FlashWindow(w, TRUE);
  return GM_OK;
}
int GM_CDECL lib_getwindowtitle(gmThread* t) {
  char b[256] = {};
  if (HWND w = static_cast<HWND>(MOD()->client_window())) GetWindowTextA(w, b, sizeof b);
  push_str(t, b);
  return GM_OK;
}
int GM_CDECL lib_setwindowtitle(gmThread* t) {
  GM_CHECK_NUM_PARAMS(1); GM_CHECK_STRING_PARAM(s, 0);
  if (HWND w = static_cast<HWND>(MOD()->client_window())) SetWindowTextA(w, s);
  return GM_OK;
}

// "text"[i] -> character code (null past the end)
void GM_CDECL str_get_ind(gmThread*, gmVariable* a_operands) {
  auto* obj = (gmStringObject*)a_operands[0].m_value.m_ref;
  const int i = a_operands[1].m_value.m_int;
  if (a_operands[1].m_type == GM_INT && static_cast<unsigned>(i) < static_cast<unsigned>(obj->GetLength())) a_operands[0].SetInt(static_cast<unsigned char>(obj->GetString()[i]));
  else a_operands[0].Nullify();
}

// ---- import
int GM_CDECL lib_import(gmThread* t) {
  GM_CHECK_NUM_PARAMS(1); GM_CHECK_STRING_PARAM(name, 0);
  const std::string n = name;
  if (n.find_first_of("/\\:") != std::string::npos || n.find("..") != std::string::npos) { GM_EXCEPTION_MSG("import: bad script name"); return GM_EXCEPTION; }
  std::ifstream f(MOD()->scripts_dir() / "imports" / (n + ".gm"), std::ios::binary);
  if (!f) { GM_EXCEPTION_MSG("import: no such import script '%s'", n.c_str()); return GM_EXCEPTION; }
  std::ostringstream ss;
  ss << f.rdbuf();
  int tid = GM_INVALID_THREAD;
  gmMachine* mach = t->GetMachine();
  if (mach->ExecuteString(ss.str().c_str(), &tid, true, n.c_str())) { GM_EXCEPTION_MSG("import: '%s' has compile errors", n.c_str()); return GM_EXCEPTION; }
  // A finished thread is gone; one that is still there stopped on an exception.
  if (tid != GM_INVALID_THREAD && mach->GetThread(tid)) { GM_EXCEPTION_MSG("import: '%s' raised an exception", n.c_str()); return GM_EXCEPTION; }
  return GM_OK;
}

// ---- terminals
constexpr const char* kTermClass = "Furnarchy4ScriptTerm";
int g_next_term = 1;
std::map<HWND, Term*> g_term_by_wnd;
LRESULT CALLBACK in_proc(HWND h, UINT m, WPARAM w, LPARAM l);
WNDPROC g_edit_proc = nullptr;

void term_append(Term& tm, const std::string& line) {
  if (!tm.out) return;
  std::string s = line;
  std::string fixed;
  for (std::size_t i = 0; i < s.size(); ++i) { if (s[i] == '\n' && (i == 0 || s[i - 1] != '\r')) fixed += '\r'; fixed += s[i]; }
  fixed += "\r\n";
  const int len = GetWindowTextLengthA(tm.out);
  SendMessageA(tm.out, EM_SETSEL, static_cast<WPARAM>(len), static_cast<LPARAM>(len));
  SendMessageA(tm.out, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(fixed.c_str()));
}
void term_fire_input(Term& tm, const std::string& text) {
  if (tm.on_input && tm.owner && !tm.owner->killed) {
    gmCall c;
    c.BeginFunction(&tm.owner->machine, tm.on_input);
    c.AddParamInt(tm.id);
    c.AddParamString(text.c_str());
    int tid = GM_INVALID_THREAD;
    c.End(&tid);
    if (tid != GM_INVALID_THREAD && tm.owner->machine.GetThread(tid)) MOD()->report_errors(*tm.owner, "terminal input");
  }
}
LRESULT CALLBACK term_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  const auto it = g_term_by_wnd.find(h);
  Term* tm = it == g_term_by_wnd.end() ? nullptr : it->second;
  switch (m) {
    case WM_SIZE:
      if (tm && tm->out && tm->in) {
        RECT r; GetClientRect(h, &r);
        MoveWindow(tm->out, 0, 0, r.right, r.bottom - 24, TRUE);
        MoveWindow(tm->in, 0, r.bottom - 24, r.right, 24, TRUE);
      }
      return 0;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY:
      if (tm) {
        if (tm->on_destroy && tm->owner && !tm->owner->killed) {
          gmCall c; c.BeginFunction(&tm->owner->machine, tm->on_destroy); c.AddParamInt(tm->id);
          int tid = GM_INVALID_THREAD; c.End(&tid);
        }
        if (tm->owner) { auto& v = tm->owner->terms; v.erase(std::remove(v.begin(), v.end(), tm), v.end()); }
        g_term_by_wnd.erase(h);
        delete tm;
      }
      return 0;
    default: break;
  }
  return DefWindowProcA(h, m, w, l);
}
LRESULT CALLBACK in_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (m == WM_KEYDOWN && w == VK_RETURN) {
    char b[1024] = {};
    GetWindowTextA(h, b, sizeof b);
    SetWindowTextA(h, "");
    if (HWND p = GetParent(h)) { const auto it = g_term_by_wnd.find(p); if (it != g_term_by_wnd.end()) term_fire_input(*it->second, b); }
    return 0;
  }
  if (m == WM_CHAR && w == '\r') return 0;
  return CallWindowProcA(g_edit_proc, h, m, w, l);
}
Term* find_term(ScriptInst* s, int id) { for (auto* t : s->terms) if (t->id == id) return t; return nullptr; }
int GM_CDECL lib_termcreate(gmThread* t) {
  auto* s = inst_of(t);
  static bool reg = false;
  HINSTANCE inst = GetModuleHandleA(nullptr);
  if (!reg) { WNDCLASSA wc{}; wc.lpfnWndProc = term_proc; wc.hInstance = inst; wc.hCursor = LoadCursor(nullptr, IDC_ARROW); wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1); wc.lpszClassName = kTermClass; RegisterClassA(&wc); reg = true; }
  auto* tm = new Term;
  tm->id = g_next_term++;
  tm->owner = s;
  tm->wnd = CreateWindowExA(WS_EX_TOOLWINDOW, kTermClass, "Terminal", WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT, 520, 340, nullptr, nullptr, inst, nullptr);
  if (!tm->wnd) { delete tm; t->PushInt(-1); return GM_OK; }
  tm->out = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "", WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, 0, 0, 100, 100, tm->wnd, nullptr, inst, nullptr);
  tm->in = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 100, 100, 24, tm->wnd, nullptr, inst, nullptr);
  const auto old = reinterpret_cast<WNDPROC>(SetWindowLongPtrA(tm->in, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(in_proc)));
  if (!g_edit_proc) g_edit_proc = old;
  g_term_by_wnd[tm->wnd] = tm;
  s->terms.push_back(tm);
  SendMessageA(tm->wnd, WM_SIZE, 0, 0);
  RECT r; GetClientRect(tm->wnd, &r);
  SendMessageA(tm->wnd, WM_SIZE, 0, MAKELPARAM(r.right, r.bottom));
  if (t->GetNumParams() > 0 && t->Param(0).m_type == GM_TABLE) { /* attributes handled by termSet below */ }
  t->PushInt(tm->id);
  return GM_OK;
}
void term_apply(ScriptInst* s, Term* tm, gmTableObject* atts, gmMachine* m) {
  (void)s;
  const auto title = atts->Get(m, "title");
  if (title.m_type == GM_STRING) { tm->title = ((gmStringObject*)title.m_value.m_ref)->GetString(); SetWindowTextA(tm->wnd, tm->title.c_str()); }
  const auto oi = atts->Get(m, "onInput");
  if (oi.m_type == GM_FUNCTION) { tm->on_input = (gmFunctionObject*)oi.m_value.m_ref; tm->on_input->Mark(m, GM_MARK_PERSIST); }
  const auto od = atts->Get(m, "onDestroy");
  if (od.m_type == GM_FUNCTION) { tm->on_destroy = (gmFunctionObject*)od.m_value.m_ref; tm->on_destroy->Mark(m, GM_MARK_PERSIST); }
  const auto font = atts->Get(m, "font");
  if (font.m_type == GM_TABLE) {
    auto* ft = (gmTableObject*)font.m_value.m_ref;
    const auto nm = ft->Get(m, "name"), ht = ft->Get(m, "height");
    const std::string face = nm.m_type == GM_STRING ? ((gmStringObject*)nm.m_value.m_ref)->GetString() : "Courier New";
    const int h = ht.m_type == GM_INT ? ht.m_value.m_int : 14;
    HFONT hf = CreateFontA(-h, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, DEFAULT_QUALITY, 0, face.c_str());
    SendMessageA(tm->out, WM_SETFONT, reinterpret_cast<WPARAM>(hf), TRUE);
    SendMessageA(tm->in, WM_SETFONT, reinterpret_cast<WPARAM>(hf), TRUE);
  }
}
int GM_CDECL lib_termset(gmThread* t) {
  GM_CHECK_NUM_PARAMS(2); GM_CHECK_INT_PARAM(id, 0); GM_CHECK_TABLE_PARAM(atts, 1);
  if (Term* tm = find_term(inst_of(t), id)) term_apply(inst_of(t), tm, atts, t->GetMachine());
  return GM_OK;
}
int GM_CDECL lib_termget(gmThread* t) {
  GM_CHECK_NUM_PARAMS(1); GM_CHECK_INT_PARAM(id, 0);
  Term* tm = find_term(inst_of(t), id);
  if (!tm) { t->PushNull(); return GM_OK; }
  gmMachine* m = t->GetMachine();
  gmTableObject* tb = m->AllocTableObject();
  tb->Set(m, "id", gmVariable(tm->id));
  set_str(m, tb, "title", tm->title);
  t->PushTable(tb);
  return GM_OK;
}
int GM_CDECL lib_termdestroy(gmThread* t) { GM_CHECK_NUM_PARAMS(1); GM_CHECK_INT_PARAM(id, 0); if (Term* tm = find_term(inst_of(t), id)) DestroyWindow(tm->wnd); return GM_OK; }
int GM_CDECL lib_termwrite(gmThread* t) { GM_CHECK_NUM_PARAMS(2); GM_CHECK_INT_PARAM(id, 0); GM_CHECK_STRING_PARAM(s, 1); if (Term* tm = find_term(inst_of(t), id)) term_append(*tm, s); return GM_OK; }

bool register_library(gmMachine* machine) {
  static gmFunctionEntry entries[] = {
      {"toFloat", lib_tofloat}, {"toInt", lib_toint}, {"toString", lib_tostring}, {"toChar", lib_tochar}, {"toTypename", lib_totypename},
      {"length", lib_length}, {"stringToUint", lib_stringtouint}, {"uintToString", lib_uinttostring},
      {"base95ToInt", lib_b95toint}, {"furcToInt", lib_b95toint}, {"base220ToInt", lib_b220toint},
      {"intToBase95", lib_inttob95}, {"intToFurc", lib_inttob95}, {"intToBase220", lib_inttob220},
      {"abs", lib_abs}, {"sqrt", lib_sqrt}, {"sin", lib_sin}, {"cos", lib_cos}, {"tan", lib_tan}, {"asin", lib_asin}, {"acos", lib_acos}, {"atan", lib_atan},
      {"rand", lib_rand}, {"randSeed", lib_randseed},
      {"strCat", lib_strcat}, {"strCmp", lib_strcmp}, {"strCaseCmp", lib_strcasecmp}, {"strLwr", lib_strlwr}, {"strUpr", lib_strupr},
      {"strRev", lib_strrev}, {"strStr", lib_strstr}, {"strFirst", lib_strfirst}, {"strLast", lib_strlast}, {"strSub", lib_strsub},
      {"strEsc", lib_stresc}, {"strTok", lib_strtok}, {"strTokArgs", lib_strtokargs}, {"toShortname", lib_toshortname}, {"asciiToLatin", lib_asciitolatin},
      {"split", lib_split}, {"join", lib_join}, {"map", lib_map}, {"slice", lib_slice},
      {"reCap", lib_recap}, {"reMatch", lib_rematch}, {"reMatch2", lib_rematch2}, {"reSubst", lib_resubst}, {"reSubst2", lib_resubst2},
      {"speak", lib_speak}, {"errSpeak", lib_errspeak}, {"print", lib_print}, {"log", lib_log}, {"command", lib_command}, {"exit", lib_exit},
      {"getArgs", lib_getargs}, {"getScriptID", lib_getscriptid}, {"collectGarbage", lib_collectgarbage}, {"rgb", lib_rgb}, {"rgbUnpack", lib_rgbunpack},
      {"shiftState", lib_shiftstate}, {"ctrlState", lib_ctrlstate}, {"altState", lib_altstate}, {"ignore", lib_ignore}, {"unignore", lib_ignore},
      {"modFind", lib_modfind}, {"modMsg", lib_modmsg}, {"modMsgSz", lib_modmsgsz}, {"badgeCancel", lib_badgecancel},
      {"getClipboard", lib_getclipboard}, {"setClipboard", lib_setclipboard},
      {"getTime", lib_gettime}, {"toLocalTime", lib_tolocaltime}, {"uptime", lib_uptime},
      {"countInbound", lib_countin}, {"countOutbound", lib_countout}, {"netIn", lib_netin}, {"netInLine", lib_netinline},
      {"colorSpecies", lib_colorspecies}, {"colorSetSpecies", lib_colorsetspecies}, {"netOut", lib_netout}, {"netOutLine", lib_netoutline}, {"netScan", lib_netscan}, {"parseChat", lib_parsechat},
      {"dbOpen", lib_dbopen}, {"dbClose", lib_dbclose}, {"dbRead", lib_dbread}, {"dbWrite", lib_dbwrite}, {"dbErase", lib_dberase},
      {"dbEraseSection", lib_dberasesection}, {"dbPurge", lib_dbpurge}, {"dbCount", lib_dbcount}, {"dbCountSections", lib_dbcountsections},
      {"dbReadAt", lib_dbreadat}, {"dbReadSectionName", lib_dbreadsectionname},
      {"getName", lib_getname}, {"getDesc", lib_getdesc}, {"getColors", lib_getcolors}, {"getPos", lib_getpos},
      {"getMonsters", lib_getmonsters}, {"getMonsterInfo", lib_getmonsterinfo}, {"desctag", lib_desctag},
      {"flashWindow", lib_flashwindow}, {"getWindowTitle", lib_getwindowtitle}, {"setWindowTitle", lib_setwindowtitle},
      {"import", lib_import},
      {"termCreate", lib_termcreate}, {"termSet", lib_termset}, {"termGet", lib_termget}, {"termDestroy", lib_termdestroy},
      {"termWrite", lib_termwrite}, {"termPrint", lib_termwrite},
  };
  machine->RegisterLibrary(entries, static_cast<int>(sizeof entries / sizeof entries[0]));
  machine->RegisterTypeOperator(GM_STRING, O_GETIND, nullptr, str_get_ind);  // line[0] gives the character code, as in Furnarchy 2
  return true;
}

gmFunctionObject* handler(ScriptInst& s, const char* name) {
  const gmVariable v = s.machine.GetGlobals()->Get(gmVariable(s.machine.AllocStringObject(name)));
  if (v.m_type != GM_FUNCTION || !v.m_value.m_ref) return nullptr;
  auto* f = (gmFunctionObject*)v.m_value.m_ref;
  f->Mark(&s.machine, GM_MARK_PERSIST);  // keep the function object even if the global is reassigned
  return f;
}

}  // namespace

int ScriptsModule::run(const std::string& name, const std::vector<std::string>& args) {
  if (name.empty() || name.find_first_of("/\\:") != std::string::npos || name.find("..") != std::string::npos) { speak("[f] Bad script name.", true); return 0; }
  for (auto& s : scripts_) if (!s->killed && furn::text::iequals(s->name, name)) { speak("[f] " + name + " is already running.", true); return 0; }
  const auto path = resolve_script(name);
  if (path.empty()) { speak("[f] No script named " + furn::text::escape_markup(name) + " in the scripts folder.", true); return 0; }
  std::ifstream f(path, std::ios::binary);
  std::ostringstream ss;
  ss << f.rdbuf();
  auto s = std::make_unique<ScriptInst>();
  s->id = next_id_++;
  s->name = name;
  s->args = args;
  s->file = path;
  s->machine.m_userParam = s.get();
  s->machine.SetDebugMode(true);
  gmMachineLib(&s->machine);  // gm core functions (tableCount, format, ...); ours below override clashing names
  register_library(&s->machine);
  ScriptInst& ref = *s;
  scripts_.push_back(std::move(s));
  int tid = GM_INVALID_THREAD;
  const int compile_err = ref.machine.ExecuteString(ss.str().c_str(), &tid, true, name.c_str());
  if (compile_err) {
    report_errors(ref, "compile");
    speak("[f] Script " + furn::text::escape_markup(name) + " could not be compiled.", true);
    ref.killed = true;
    reap();
    return 0;
  }
  if (tid != GM_INVALID_THREAD && ref.machine.GetThread(tid)) { report_errors(ref, "exception"); ref.killed = true; reap(); return 0; }
  ref.on_run = handler(ref, "onRun"); ref.on_kill = handler(ref, "onKill"); ref.on_tick = handler(ref, "onTick");
  ref.on_cmd = handler(ref, "onCommand"); ref.on_in = handler(ref, "onInbound"); ref.on_out = handler(ref, "onOutbound"); ref.on_char = handler(ref, "onChar");
  if (ref.on_run) {
    std::vector<std::string> a{name};
    a.insert(a.end(), args.begin(), args.end());
    call(ref, ref.on_run, {}, &a);
  }
  update_key_capture();
  state_dirty_ = true;
  write_state();
  const int id = ref.id;
  reap();
  return ref.killed ? 0 : id;
}

void ScriptsModule::kill_now(ScriptInst& s, int code) {
  if (s.killed) return;
  s.exit_code = code;
  if (s.on_kill) { const auto fn = s.on_kill; s.on_kill = nullptr; call(s, fn, {}); }
  s.killed = true;
  for (auto* t : std::vector<Term*>(s.terms)) { t->owner = nullptr; if (t->wnd) DestroyWindow(t->wnd); }
  s.terms.clear();
  if (s.db_open) db_save(s);
  if (s.desctag >= 0) { desctag_unregister(s.desctag); s.desctag = -1; }
  state_dirty_ = true;
}

std::unique_ptr<furn::win::ScriptEngine> furn::win::make_script_engine(const FurnHost& host, const std::filesystem::path& root) {
  return std::make_unique<ScriptsModule>(host, root);
}
