// Parlor: chat games in one module - Magic 8-Ball, coin / playing cards / tarot, Trivia and Hangman.
// Ported from the "Magic 8-Ball", "Coin, Cards and Tarot", "Trivia Host" and "Hangman" plugins.
//  - Trivia asks questions from a text file you pick; the first player to say the answer gets the point.
//  - Hangman opens a two minute join window (players type *join), picks a random first player, and passes the
//    turn on after each wrong guess. Only joined players can guess, and only on their turn.
// Right-click the module icon for the window. Commands: parlor, 8ball, flip, draw, shuffle, deck, tarot, trivia, hangman
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>

#include <algorithm>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>

#include "../chatty/notify_logic.hpp"
#include "furn/ui_theme.hpp"
#include "furn/module.hpp"
#include "parlor_logic.hpp"

namespace fs = std::filesystem;
using namespace parlor;

namespace {
enum {
  ID_HELP = 100, ID_FILES, ID_BROWSE, ID_RELOAD, ID_ROUNDS, ID_TSTART, ID_TSTOP, ID_TSCORES, ID_TFORMAT, ID_TFOLDER,
  ID_CAT, ID_HSTART, ID_HGO, ID_HSTOP, ID_HSCORES, ID_STATUS
};
const char kClass[] = "FurnarchyParlorWindow";
LRESULT CALLBACK wnd_proc(HWND, UINT, WPARAM, LPARAM);
constexpr int kJoinMs = 120000;      // the hangman join window
constexpr int kLineGapMs = 1600;     // spacing between chat lines we say (the server floods out fast talkers)
constexpr int kQuestionMs = 30000, kBetweenMs = 5000;

const char kCommandsText[] =
    "PARLOR - chat games. Add the word public to make the answer an emote everyone sees.\r\n"
    "\r\n"
    "8ball QUESTION            shake the magic 8-ball (8ball public QUESTION tells the room)\r\n"
    "flip [N]                  flip coins           draw [N]      draw playing cards\r\n"
    "shuffle                   shuffle the deck     deck          cards left in the deck\r\n"
    "tarot [3|5]               one card, or a 3 / 5 card spread (just for fun)\r\n"
    "\r\n"
    "trivia start [N]          ask N questions (default 10) from the chosen file; first right answer scores\r\n"
    "trivia stop / skip        end the game / reveal the answer and move on\r\n"
    "trivia scores [all]       this game's scores / all-time scores (shown to you)\r\n"
    "trivia file PATH          use a question file (or pick one below)    trivia reset   clear all-time scores\r\n"
    "\r\n"
    "hangman start [category]  open a 2 minute join window (animals, food, places, things)\r\n"
    "hangman word WORD         same, with a word you choose        hangman go     start before the 2 minutes are up\r\n"
    "hangman stop / scores     end the game / show wins\r\n"
    "  Players type *join during the window. A random player goes first; a wrong guess passes the turn on.\r\n"
    "  Guess by saying one letter or the whole word (use  guess WORD  to risk a wrong word).  Guesses from anyone who has not joined are ignored.\r\n";

const char kFormatText[] =
    "A trivia file is plain text (.txt). Each question is a Q: line followed by one or more A: lines:\r\n"
    "\r\n"
    "   Q: What is the capital of Spain?\r\n"
    "   A: madrid\r\n"
    "   H: It starts with an M.\r\n"
    "\r\n"
    "   Q: Which sea is the saltiest?\r\n"
    "   A: dead sea / the dead sea\r\n"
    "\r\n"
    "Q:  the question (do not use < or >)\r\n"
    "A:  an accepted answer. Put / between alternatives, or use several A: lines.\r\n"
    "H:  optional hint, shown halfway through the time limit.\r\n"
    "#   a comment. Blank lines are ignored.\r\n"
    "\r\n"
    "Capitals, punctuation and the words a / an / the are ignored when checking answers. An answer of four or more "
    "letters also counts inside a longer reply (\"I think it's Paris\"). A question with no A: line is skipped.\r\n"
    "\r\n"
    "Copy trivia\\example.txt from the module folder, edit it and put it in the Parlor trivia folder (the button "
    "opens it) - it then shows up in the list.";
}  // namespace

class ParlorModule;
static ParlorModule* g_mod = nullptr;

class ParlorModule final : public furn::Module {
 public:
  explicit ParlorModule(const FurnHost& h) : Module(h) { g_mod = this; }
  ~ParlorModule() override { g_mod = nullptr; }

  void on_start() override {
    for (const char* c : {"parlor", "8ball", "flip", "draw", "shuffle", "deck", "tarot", "trivia", "hangman"}) register_command(c);
    dir_ = fs::path(data_dir()) / "parlor";
    std::error_code ec;
    fs::create_directories(dir_ / "trivia", ec);
    rng_.seed(static_cast<std::uint32_t>(GetTickCount()) ^ (static_cast<std::uint32_t>(GetCurrentProcessId()) << 16));
    load_settings();
    load_words();
    deck_ = read_lines(dir_ / "deck.txt");
    if (deck_.empty()) { deck_ = fresh_deck(false); shuffle(deck_, rng_); }
    tarot_ = tarot_deck();
    trivia_all_ = parse_scores(read_file(dir_ / "trivia_scores.txt"));
    hang_wins_ = parse_scores(read_file(dir_ / "hangman_wins.txt"));
    extra_8ball_ = read_lines(dir_ / "8ball_extra.txt");
  }
  void on_stop() override { if (win_ && IsWindow(win_)) DestroyWindow(win_); }
  void on_enable(bool e) override { enabled_ = e; if (!e) stop_games(false); }
  void on_disconnected() override { stop_games(false); }
  void on_configure() override { open_window(); }

  // ---- chat in / out ------------------------------------------------------------------------------------
  void on_inbound(const FurnLine& line) override {
    if (!enabled_ || line.origin != FURN_ORIGIN_WIRE || !line.text || line.revision != FURN_REV_DRAFT) return;
    if (trivia_.state != Trivia::State::Live && hang_.phase() == Hangman::Phase::Idle) return;
    const auto chat = notifier::parse_inbound(line.text);
    if (!chat || chat->whisper) return;
    if (hang_.phase() == Hangman::Phase::Lobby) {
      const std::string m = lower(trim(chat->message));
      if (m == "*join" || m.rfind("*join ", 0) == 0) {
        if (hang_.join(chat->sender)) say(chat->sender + " joined the game (" + std::to_string(hang_.players().size()) + " player" + (hang_.players().size() == 1 ? "" : "s") + ").");
      }
    } else if (hang_.phase() == Hangman::Phase::Playing) {
      hang_result(hang_.guess(chat->sender, chat->message));
    }
    if (trivia_.state == Trivia::State::Live && answer_matches(chat->message, trivia_.q.answers)) {
      trivia_.state = Trivia::State::Gap;
      trivia_.gap_ms = kBetweenMs;
      add_point(trivia_.scores, chat->sender);
      add_point(trivia_all_, chat->sender);
      save(dir_ / "trivia_scores.txt", serialize_scores(trivia_all_));
      const auto key = norm_name(chat->sender);
      say(chat->sender + " got it! The answer: " + trivia_.q.answers[0] + ".  (" + std::to_string(trivia_.scores[key].points) + " this game)");
    }
  }

  void on_tick(unsigned ms) override {
    // spaced-out chat
    if (send_wait_ > 0) send_wait_ -= static_cast<int>(ms);
    if (send_wait_ <= 0 && !outbox_.empty()) {
      auto o = std::move(outbox_.front());
      outbox_.pop_front();
      send_to_server(o.text);
      send_wait_ = kLineGapMs;
      if (o.after) o.after();
    }
    if (!enabled_) return;
    // trivia clock
    if (trivia_.state == Trivia::State::Live) {
      trivia_.left_ms -= static_cast<int>(ms);
      if (!trivia_.hint_sent && trivia_.left_ms <= kQuestionMs / 2) {
        trivia_.hint_sent = true;
        say("Hint: " + (trivia_.q.hint.empty() ? auto_hint(trivia_.q.answers[0]) : trivia_.q.hint));
      }
      if (trivia_.left_ms <= 0) {
        trivia_.state = Trivia::State::Gap;
        trivia_.gap_ms = kBetweenMs;
        say("Time is up! The answer was: " + trivia_.q.answers[0] + ".");
      }
    } else if (trivia_.state == Trivia::State::Gap) {
      trivia_.gap_ms -= static_cast<int>(ms);
      if (trivia_.gap_ms <= 0) next_question();
    }
    // hangman join window
    if (hang_.phase() == Hangman::Phase::Lobby) {
      lobby_ms_ -= static_cast<int>(ms);
      for (const int mark : {60000, 30000, 10000})
        if (lobby_ms_ <= mark && lobby_mark_ > mark) {
          lobby_mark_ = mark;
          say("Hangman starts in " + std::to_string(mark / 1000) + " seconds - type *join to play (" + std::to_string(hang_.players().size()) + " joined so far).");
        }
      if (lobby_ms_ <= 0) begin_hangman();
    }
  }

  bool on_command(const std::vector<std::string_view>& a) override {
    if (a.empty()) return false;
    const std::string c = lower(std::string(a[0]));
    std::vector<std::string> args;
    for (std::size_t i = 1; i < a.size(); ++i) args.emplace_back(a[i]);
    if (c == "parlor") { if (!args.empty() && args[0] == "help") help(); else open_window(); return true; }
    if (c == "8ball") { eight_ball(args); return true; }
    if (c == "flip") { flip(args); return true; }
    if (c == "draw") { draw(args); return true; }
    if (c == "shuffle") { shuffle_deck(args); return true; }
    if (c == "deck") { deck_count(args); return true; }
    if (c == "tarot") { tarot(args); return true; }
    if (c == "trivia") { trivia_command(args); return true; }
    if (c == "hangman") { hangman_command(args); return true; }
    return false;
  }

  // ---- window ----------------------------------------------------------------------------------------
  void open_window() {
    if (win_ && IsWindow(win_)) { ShowWindow(win_, SW_SHOW); SetForegroundWindow(win_); refresh_files(); return; }
    HINSTANCE inst = instance();
    WNDCLASSA wc{};
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kClass;
    RegisterClassA(&wc);
    RECT want{0, 0, 640, 560};
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&want, style, FALSE);
    win_ = CreateWindowExA(WS_EX_TOOLWINDOW, kClass, "Parlor", style, CW_USEDEFAULT, CW_USEDEFAULT, want.right - want.left, want.bottom - want.top,
                           static_cast<HWND>(client_window()), nullptr, inst, nullptr);
    if (win_) furn::ui::skin(win_, data_dir());
    if (!win_) { speak("Could not open the Parlor window.", true); return; }
    inst_ = inst;
    mk("EDIT", kCommandsText, ES_MULTILINE | ES_READONLY | WS_VSCROLL | ES_AUTOVSCROLL, 12, 10, 616, 262, ID_HELP, WS_EX_CLIENTEDGE);
    mk("STATIC", "Trivia - question file:", SS_LEFT, 12, 286, 160, 16, 0);
    mk("COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 12, 304, 330, 240, ID_FILES);
    mk("BUTTON", "Browse...", BS_PUSHBUTTON | WS_TABSTOP, 350, 303, 80, 24, ID_BROWSE);
    mk("BUTTON", "Reload list", BS_PUSHBUTTON | WS_TABSTOP, 436, 303, 90, 24, ID_RELOAD);
    mk("BUTTON", "Open folder", BS_PUSHBUTTON | WS_TABSTOP, 532, 303, 96, 24, ID_TFOLDER);
    mk("STATIC", "Questions per game:", SS_LEFT, 12, 342, 120, 16, 0);
    mk("EDIT", "", ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP, 136, 338, 44, 22, ID_ROUNDS, WS_EX_CLIENTEDGE);
    mk("BUTTON", "Start trivia", BS_PUSHBUTTON | WS_TABSTOP, 196, 336, 100, 26, ID_TSTART);
    mk("BUTTON", "Stop", BS_PUSHBUTTON | WS_TABSTOP, 302, 336, 70, 26, ID_TSTOP);
    mk("BUTTON", "Scores", BS_PUSHBUTTON | WS_TABSTOP, 378, 336, 70, 26, ID_TSCORES);
    mk("BUTTON", "How to write a question file", BS_PUSHBUTTON | WS_TABSTOP, 454, 336, 174, 26, ID_TFORMAT);
    mk("STATIC", "Hangman - category:", SS_LEFT, 12, 398, 120, 16, 0);
    HWND cat = mk("COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 136, 394, 120, 160, ID_CAT);
    SendMessageA(cat, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("any"));
    for (const auto& [name, list] : words_) SendMessageA(cat, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name.c_str()));
    SendMessageA(cat, CB_SETCURSEL, 0, 0);
    mk("BUTTON", "Open join window (2 min)", BS_PUSHBUTTON | WS_TABSTOP, 270, 392, 170, 26, ID_HSTART);
    mk("BUTTON", "Start now", BS_PUSHBUTTON | WS_TABSTOP, 446, 392, 90, 26, ID_HGO);
    mk("BUTTON", "Stop", BS_PUSHBUTTON | WS_TABSTOP, 542, 392, 86, 26, ID_HSTOP);
    mk("BUTTON", "Scores", BS_PUSHBUTTON | WS_TABSTOP, 542, 424, 86, 26, ID_HSCORES);
    mk("STATIC", "Players type *join in chat during the window. Hangman and trivia talk in normal chat as you, one line every 1.6 seconds.", SS_LEFT, 12, 430, 520, 32, 0);
    mk("STATIC", "", SS_LEFT, 12, 480, 616, 60, ID_STATUS);
    SetDlgItemInt(win_, ID_ROUNDS, static_cast<UINT>(rounds_), FALSE);
    refresh_files();
    ShowWindow(win_, SW_SHOW);
    SetForegroundWindow(win_);
  }
  void on_command_id(int id, int notify) {
    switch (id) {
      case ID_FILES:
        if (notify == CBN_SELCHANGE) {
          const auto i = static_cast<std::size_t>(SendDlgItemMessageA(win_, ID_FILES, CB_GETCURSEL, 0, 0));
          if (i < files_.size()) { trivia_file_ = files_[i].second; save_settings(); set_status("Using " + files_[i].first + "."); }
        }
        break;
      case ID_BROWSE: browse(); break;
      case ID_RELOAD: refresh_files(); break;
      case ID_TFOLDER: ShellExecuteA(win_, "open", (dir_ / "trivia").string().c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
      case ID_TSTART: {
        BOOL ok = FALSE;
        const int n = static_cast<int>(GetDlgItemInt(win_, ID_ROUNDS, &ok, FALSE));
        if (ok) rounds_ = std::clamp(n, 1, 50);
        save_settings();
        trivia_start(rounds_);
        break;
      }
      case ID_TSTOP: trivia_command({"stop"}); break;
      case ID_TSCORES: trivia_command({"scores"}); break;
      case ID_TFORMAT: MessageBoxA(win_, kFormatText, "Parlor - trivia question files", MB_OK | MB_ICONINFORMATION); break;
      case ID_HSTART: {
        const LRESULT i = SendDlgItemMessageA(win_, ID_CAT, CB_GETCURSEL, 0, 0);
        char b[64] = {};
        if (i != CB_ERR) SendDlgItemMessageA(win_, ID_CAT, CB_GETLBTEXT, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(b));
        hangman_command(std::string(b) == "any" || !b[0] ? std::vector<std::string>{"start"} : std::vector<std::string>{"start", b});
        break;
      }
      case ID_HGO: hangman_command({"go"}); break;
      case ID_HSTOP: hangman_command({"stop"}); break;
      case ID_HSCORES: hangman_command({"scores"}); break;
      default: break;
    }
  }
  void window_closed() { win_ = nullptr; }

 private:
  static HINSTANCE instance() {
    HINSTANCE inst = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(&wnd_proc), &inst);
    return inst;
  }
  HWND mk(const char* cls, const char* text, DWORD style, int x, int y, int w, int h, int id, DWORD ex = 0) {
    HWND c = CreateWindowExA(ex, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, win_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), inst_, nullptr);
    HFONT f = reinterpret_cast<HFONT>(GetStockObject(id == ID_HELP ? ANSI_FIXED_FONT : DEFAULT_GUI_FONT));
    SendMessageA(c, WM_SETFONT, reinterpret_cast<WPARAM>(f), TRUE);
    return c;
  }
  void set_status(const std::string& s) { if (win_) SetDlgItemTextA(win_, ID_STATUS, s.c_str()); }

  // files ---------------------------------------------------------------------------------------------------
  static std::string read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream o;
    o << f.rdbuf();
    return o.str();
  }
  static std::vector<std::string> read_lines(const fs::path& p) {
    std::vector<std::string> v;
    std::istringstream in(read_file(p));
    for (std::string l; std::getline(in, l);) {
      while (!l.empty() && (l.back() == '\r' || l.back() == '\n')) l.pop_back();
      if (!l.empty()) v.push_back(l);
    }
    return v;
  }
  static void save(const fs::path& p, const std::string& text) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f << text;
  }
  void load_settings() {
    for (const auto& l : read_lines(dir_ / "settings.ini")) {
      const auto eq = l.find('=');
      if (eq == std::string::npos) continue;
      const auto k = l.substr(0, eq), v = l.substr(eq + 1);
      if (k == "trivia_file") trivia_file_ = v;
      else if (k == "rounds") rounds_ = std::clamp(std::atoi(v.c_str()), 1, 50);
    }
    externals_ = read_lines(dir_ / "external_files.txt");
  }
  void save_settings() {
    save(dir_ / "settings.ini", "trivia_file=" + trivia_file_ + "\nrounds=" + std::to_string(rounds_) + "\n");
    std::string e;
    for (const auto& x : externals_) e += x + "\n";
    save(dir_ / "external_files.txt", e);
  }
  void load_words() {
    words_.clear();
    for (const auto& l : read_lines(fs::path(module_root()) / "words.txt")) {
      const auto colon = l.find(':');
      if (colon == std::string::npos) continue;
      std::vector<std::string> list;
      for (auto& w : split_words(l.substr(colon + 1))) if (w.size() >= 3) list.push_back(lower(w));
      if (!list.empty()) words_[lower(trim(l.substr(0, colon)))] = list;
    }
    if (words_.empty()) words_["things"] = {"lantern", "compass", "blanket", "kettle", "trumpet", "balloon", "umbrella", "candle", "anchor", "rainbow"};
    for (const auto& w : read_lines(dir_ / "hangman_words.txt")) {  // your own words, one per line
      const std::string x = lower(trim(w));
      if (x.size() >= 3 && x.size() <= 20 && x.find_first_not_of("abcdefghijklmnopqrstuvwxyz") == std::string::npos) words_["mine"].push_back(x);
    }
  }
  /// Question files: the shipped ones, your trivia folder, and files you browsed to. Label -> path.
  void refresh_files() {
    files_.clear();
    std::error_code ec;
    const auto add_dir = [&](const fs::path& d, const char* tag) {
      for (const auto& f : fs::directory_iterator(d, ec))
        if (f.path().extension() == ".txt") files_.emplace_back(f.path().stem().string() + tag, f.path().string());
    };
    files_.emplace_back("Built-in questions", (fs::path(module_root()) / "trivia" / "builtin.txt").string());
    for (const auto& f : fs::directory_iterator(fs::path(module_root()) / "trivia", ec))
      if (f.path().extension() == ".txt" && f.path().stem() != "builtin") files_.emplace_back(f.path().stem().string() + " (example)", f.path().string());
    add_dir(dir_ / "trivia", "");
    for (const auto& x : externals_) if (fs::exists(x, ec)) files_.emplace_back(fs::path(x).filename().string() + " (browsed)", x);
    if (!win_) return;
    SendDlgItemMessageA(win_, ID_FILES, CB_RESETCONTENT, 0, 0);
    int sel = 0;
    for (std::size_t i = 0; i < files_.size(); ++i) {
      SendDlgItemMessageA(win_, ID_FILES, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(files_[i].first.c_str()));
      if (files_[i].second == trivia_file_) sel = static_cast<int>(i);
    }
    SendDlgItemMessageA(win_, ID_FILES, CB_SETCURSEL, static_cast<WPARAM>(sel), 0);
    if (!files_.empty() && files_[static_cast<std::size_t>(sel)].second != trivia_file_) trivia_file_ = files_[static_cast<std::size_t>(sel)].second;
  }
  void browse() {
    char file[MAX_PATH] = {};
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = win_;
    ofn.lpstrFilter = "Question files (*.txt)\0*.txt\0All files\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = sizeof file;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameA(&ofn)) return;
    if (std::find(externals_.begin(), externals_.end(), file) == externals_.end()) externals_.emplace_back(file);
    trivia_file_ = file;
    save_settings();
    refresh_files();
    set_status(std::string("Using ") + file + ".");
  }

  // chat out ------------------------------------------------------------------------------------------------
  struct Out { std::string text; std::function<void()> after; };
  static std::string clean(const std::string& t) {
    std::string o;
    for (char c : t) if (c != '<' && c != '>' && c != '\r' && c != '\n') o += c;
    return o.substr(0, 200);
  }
  void say(const std::string& text, std::function<void()> after = {}) { outbox_.push_back({"\"" + clean(text), std::move(after)}); }
  void announce(const std::string& emote) { send_to_server(":" + clean(emote)); }
  void help() {
    explain("<b>Parlor</b>: 8ball, flip, draw, shuffle, deck, tarot, trivia, hangman. Right-click its icon for the full list and the controls.");
    explain("Add the word public to 8ball / flip / draw / tarot to tell the room.");
  }
  static bool take_public(std::vector<std::string>& args) {
    for (auto it = args.begin(); it != args.end(); ++it) {
      const std::string w = lower(*it);
      if (w == "public" || w == "pub") { args.erase(it); return true; }
    }
    return false;
  }
  static std::string join(const std::vector<std::string>& v, const std::string& sep) {
    std::string o;
    for (const auto& s : v) o += (o.empty() ? "" : sep) + s;
    return o;
  }
  static std::string esc(const std::string& s) { return furn::text::escape_markup(s); }

  // 8-ball, coin, cards, tarot ----------------------------------------------------------------------------
  void eight_ball(std::vector<std::string> args) {
    const bool pub = take_public(args);
    const std::string q = join(args, " ").substr(0, 120);
    if (q.empty()) { speak("Ask a question: <b>@8ball will I find treasure?</b>"); return; }
    auto pool = eight_ball_answers();
    pool.insert(pool.end(), extra_8ball_.begin(), extra_8ball_.end());
    const std::string ans = pool[rng_.pick(static_cast<unsigned>(pool.size()))];
    if (pub) { announce("shakes a magic 8-ball and asks \"" + q + "\" - it says: \"" + ans + "\""); return; }
    speak("You ask: " + esc(q));
    speak("<font color='emit'><b>" + esc(ans) + "</b></font>");
  }
  void flip(std::vector<std::string> args) {
    const bool pub = take_public(args);
    const int n = std::clamp(args.empty() ? 1 : std::atoi(args[0].c_str()), 1, 20);
    std::vector<std::string> res;
    int heads = 0;
    for (int i = 0; i < n; ++i) { const bool h = rng_.pick(2) != 0; heads += h; res.push_back(h ? "Heads" : "Tails"); }
    const std::string text = n == 1 ? res[0] : join(res, ", ") + " (" + std::to_string(heads) + " heads, " + std::to_string(n - heads) + " tails)";
    if (pub) announce("flips " + (n == 1 ? std::string("a coin") : std::to_string(n) + " coins") + ": " + text);
    else speak("Coin: <b>" + text + "</b>");
  }
  void save_deck() { std::string t; for (const auto& c : deck_) t += c + "\n"; save(dir_ / "deck.txt", t); }
  void shuffle_deck(std::vector<std::string> args) {
    const bool pub = take_public(args);
    deck_ = fresh_deck(false);
    shuffle(deck_, rng_);
    save_deck();
    if (pub) announce("shuffles the deck.");
    else speak("Deck shuffled (" + std::to_string(deck_.size()) + " cards).");
  }
  void deck_count(std::vector<std::string> args) {
    const bool pub = take_public(args);
    if (pub) announce("checks the deck: " + std::to_string(deck_.size()) + " card" + (deck_.size() == 1 ? "" : "s") + " left.");
    else speak(std::to_string(deck_.size()) + " card(s) left in the deck.");
  }
  void draw(std::vector<std::string> args) {
    const bool pub = take_public(args);
    const int n = std::clamp(args.empty() ? 1 : std::atoi(args[0].c_str()), 1, 10);
    std::string note;
    std::vector<std::string> got;
    for (int i = 0; i < n; ++i) {
      if (deck_.empty()) { deck_ = fresh_deck(false); shuffle(deck_, rng_); note = " (deck reshuffled)"; }
      got.push_back(deck_.back());
      deck_.pop_back();
    }
    save_deck();
    if (pub) announce("draws " + (n == 1 ? std::string("a card") : std::to_string(n) + " cards") + ": " + join(got, ", "));
    else speak("Drew: <b>" + esc(join(got, ", ")) + "</b>" + note + " - " + std::to_string(deck_.size()) + " left.");
  }
  void tarot(std::vector<std::string> args) {
    const bool pub = take_public(args);
    const int n = args.empty() ? 1 : std::atoi(args[0].c_str());
    const auto& pos = spread(n);
    if (pos.empty()) { speak("Choose <b>@tarot</b>, <b>@tarot 3</b> or <b>@tarot 5</b>."); return; }
    std::set<unsigned> used;
    while (used.size() < static_cast<std::size_t>(n)) used.insert(rng_.pick(static_cast<unsigned>(tarot_.size())));
    // `used` is sorted; shuffle the order so positions are not tied to deck order
    std::vector<unsigned> order(used.begin(), used.end());
    for (std::size_t i = order.size(); i > 1; --i) std::swap(order[i - 1], order[rng_.pick(static_cast<unsigned>(i))]);
    std::vector<std::string> names, lines;
    for (std::size_t k = 0; k < order.size(); ++k) {
      const auto& c = tarot_[order[k]];
      const bool rev = rng_.pick(4) == 0;
      const std::string name = c.name + (rev ? " (reversed)" : "");
      names.push_back((n > 1 ? pos[k] + " - " : std::string()) + name);
      lines.push_back((n > 1 ? "<b>" + pos[k] + ":</b> " : std::string()) + esc(name) + " - <i>" + esc(rev ? c.reversed : c.upright) + "</i>");
    }
    if (pub) { announce("lays out tarot cards: " + join(names, "; ")); return; }
    for (const auto& l : lines) speak(l);
    speak("(Just for fun.)");
  }

  // trivia --------------------------------------------------------------------------------------------------
  struct Trivia {
    enum class State { Idle, Gap, Asking, Live };
    State state = State::Idle;
    std::vector<Question> pool;
    Question q;
    int total = 0, n = 0, left_ms = 0, gap_ms = 0;
    bool hint_sent = false;
    Scores scores;
  };
  void trivia_command(const std::vector<std::string>& a) {
    const std::string sub = a.empty() ? "" : lower(a[0]);
    if (sub == "start") { trivia_start(a.size() > 1 ? std::atoi(a[1].c_str()) : rounds_); return; }
    if (sub == "stop") {
      if (trivia_.state == Trivia::State::Idle) { speak("No trivia game is running."); return; }
      finish_trivia(true);
      return;
    }
    if (sub == "skip") {
      if (trivia_.state == Trivia::State::Idle) { speak("No trivia game is running."); return; }
      say("Skipping. The answer was: " + trivia_.q.answers[0] + ".");
      trivia_.state = Trivia::State::Gap;
      trivia_.gap_ms = kBetweenMs;
      return;
    }
    if (sub == "scores") {
      const bool all = a.size() > 1 && lower(a[1]) == "all";
      const Scores& s = all || trivia_.state == Trivia::State::Idle ? trivia_all_ : trivia_.scores;
      const std::string b = board(s, 10);
      speak(b.empty() ? "No scores yet." : std::string(all || trivia_.state == Trivia::State::Idle ? "All-time: " : "This game: ") + esc(b));
      return;
    }
    if (sub == "reset") { trivia_all_.clear(); save(dir_ / "trivia_scores.txt", ""); speak("All-time trivia scores cleared."); return; }
    if (sub == "file" && a.size() > 1) {
      std::string p;
      for (std::size_t i = 1; i < a.size(); ++i) p += (p.empty() ? "" : " ") + a[i];
      if (p.size() > 1 && p.front() == '"' && p.back() == '"') p = p.substr(1, p.size() - 2);
      std::error_code ec;
      if (!fs::exists(p, ec)) { speak("That file does not exist.", true); return; }
      if (std::find(externals_.begin(), externals_.end(), p) == externals_.end()) externals_.push_back(p);
      trivia_file_ = p;
      save_settings();
      refresh_files();
      speak("Trivia will use " + esc(p) + ".");
      return;
    }
    explain("trivia start [N], stop, skip, scores [all], file PATH, reset - or use the Parlor window (right-click the icon).");
  }
  void trivia_start(int total) {
    if (trivia_.state != Trivia::State::Idle) { speak("A trivia game is already running. Use <b>@trivia stop</b>."); return; }
    if (!enabled_) { speak("Parlor isn't enabled!", true); return; }
    std::string path = trivia_file_.empty() ? (fs::path(module_root()) / "trivia" / "builtin.txt").string() : trivia_file_;
    std::error_code ec;
    if (!fs::exists(path, ec)) { speak("The question file could not be found: " + esc(path), true); return; }
    auto qf = parse_questions(read_file(path));
    for (std::size_t i = 0; i < qf.problems.size() && i < 4; ++i) speak(esc(qf.problems[i]));
    if (qf.problems.size() > 4) speak("...and " + std::to_string(qf.problems.size() - 4) + " more problem(s) in the file.");
    if (qf.questions.empty()) { speak("That file has no usable questions, so no game was started.", true); return; }
    for (std::size_t i = qf.questions.size(); i > 1; --i) std::swap(qf.questions[i - 1], qf.questions[rng_.pick(static_cast<unsigned>(i))]);
    trivia_ = Trivia{};
    trivia_.pool = std::move(qf.questions);
    trivia_.total = std::min<int>(std::clamp(total, 1, 50), static_cast<int>(trivia_.pool.size()));
    trivia_.state = Trivia::State::Gap;
    trivia_.gap_ms = 2500;
    say("Trivia time! " + std::to_string(trivia_.total) + " questions. Say your answer in chat - the first correct answer scores a point.");
    speak("Trivia started (" + std::to_string(trivia_.total) + " questions). <b>@trivia stop</b> ends it.");
    set_status("Trivia running.");
  }
  void next_question() {
    if (trivia_.n >= trivia_.total || trivia_.pool.empty()) { finish_trivia(false); return; }
    ++trivia_.n;
    trivia_.q = trivia_.pool.back();
    trivia_.pool.pop_back();
    trivia_.state = Trivia::State::Asking;
    say("Question " + std::to_string(trivia_.n) + "/" + std::to_string(trivia_.total) + ": " + trivia_.q.q, [this] {
      if (trivia_.state != Trivia::State::Asking) return;
      trivia_.state = Trivia::State::Live;
      trivia_.left_ms = kQuestionMs;
      trivia_.hint_sent = false;
    });
  }
  void finish_trivia(bool stopped) {
    outbox_.clear();
    const std::string b = board(trivia_.scores, 3);
    const auto r = ranked(trivia_.scores);
    say(b.empty() ? std::string(stopped ? "Trivia stopped." : "Game over! Nobody scored this time.")
                  : std::string(stopped ? "Trivia stopped. " : "Game over! ") + b + (r.empty() ? "" : "   Congratulations, " + r[0].name + "!"));
    trivia_ = Trivia{};
    set_status("");
  }

  // hangman ---------------------------------------------------------------------------------------------------
  void hangman_command(const std::vector<std::string>& a) {
    const std::string sub = a.empty() ? "" : lower(a[0]);
    if (sub == "start" || sub == "word") {
      if (hang_.phase() != Hangman::Phase::Idle) { speak("A hangman game is already running. <b>@hangman stop</b> ends it."); return; }
      if (!enabled_) { speak("Parlor isn't enabled!", true); return; }
      std::string word;
      if (sub == "word") {
        word = a.size() > 1 ? lower(a[1]) : "";
        if (word.size() < 3 || word.size() > 20 || word.find_first_not_of("abcdefghijklmnopqrstuvwxyz") != std::string::npos) { speak("Give a word of 3 to 20 letters: <b>@hangman word lantern</b>", true); return; }
      } else {
        std::vector<std::string> pool;
        const std::string cat = a.size() > 1 ? lower(a[1]) : "";
        if (!cat.empty() && !words_.count(cat)) { std::string names; for (const auto& [k, v] : words_) names += (names.empty() ? "" : ", ") + k; speak("Categories: " + esc(names) + "."); return; }
        if (!cat.empty()) pool = words_[cat]; else for (const auto& [k, v] : words_) pool.insert(pool.end(), v.begin(), v.end());
        word = pool[rng_.pick(static_cast<unsigned>(pool.size()))];
      }
      hang_.open_lobby(word, 7);
      lobby_ms_ = kJoinMs;
      lobby_mark_ = kJoinMs + 1;
      say("Hangman! Type *join in the next 2 minutes to play - the word has " + std::to_string(word.size()) + " letters. Only players who join can guess.");
      speak("Hangman join window open for 2 minutes. <b>@hangman go</b> starts it sooner, <b>@hangman stop</b> cancels.");
      set_status("Hangman: join window open.");
      return;
    }
    if (sub == "go") {
      if (hang_.phase() != Hangman::Phase::Lobby) { speak("There is no join window open."); return; }
      begin_hangman();
      return;
    }
    if (sub == "stop") {
      if (hang_.phase() == Hangman::Phase::Idle) { speak("No hangman game is running."); return; }
      const std::string w = hang_.word();
      hang_.stop();
      outbox_.clear();
      say("Hangman cancelled. The word was " + w + ".");
      set_status("");
      return;
    }
    if (sub == "scores") {
      const std::string b = board(hang_wins_, 10);
      speak(b.empty() ? "No hangman wins recorded yet." : "Hangman wins: " + esc(b));
      return;
    }
    explain("hangman start [category], word WORD, go, stop, scores - or use the Parlor window (right-click the icon).");
  }
  void begin_hangman() {
    if (hang_.players().empty()) {
      const std::string w = hang_.word();
      hang_.stop();
      say("Nobody joined, so hangman is cancelled. The word was " + w + ".");
      set_status("");
      return;
    }
    hang_.begin(rng_.next());
    std::string names;
    for (const auto& p : hang_.players()) names += (names.empty() ? "" : ", ") + p;
    say("Hangman begins with " + std::to_string(hang_.players().size()) + " player" + (hang_.players().size() == 1 ? "" : "s") + ": " + names + ".");
    say(hang_.current() + " goes first! Say one letter, or  guess WORD.  A wrong guess passes the turn on. " + hang_.status());
    set_status("Hangman running.");
  }
  void hang_result(const Hangman::Result& r) {
    switch (r.kind) {
      case Hangman::Kind::Ignored: break;
      case Hangman::Kind::Repeat: say(std::string(1, r.letter) + " was already guessed. Still " + hang_.current() + "'s turn."); break;
      case Hangman::Kind::Hit: say("Yes! " + hang_.status() + "   " + hang_.current() + " goes again."); break;
      case Hangman::Kind::Miss:
        say((r.guess.empty() ? "No " + std::string(1, r.letter) + "." : r.guess + " is not the word.") + " " + hang_.status() + "   " + r.next + "'s turn.");
        break;
      case Hangman::Kind::Won:
        say(r.who + " solved it! The word was " + hang_.word() + ".");
        add_point(hang_wins_, r.who);
        save(dir_ / "hangman_wins.txt", serialize_scores(hang_wins_));
        set_status("");
        break;
      case Hangman::Kind::Lost: say("Out of guesses! The word was " + hang_.word() + "."); set_status(""); break;
    }
  }
  void stop_games(bool announce_it) {
    (void)announce_it;
    outbox_.clear();
    trivia_ = Trivia{};
    hang_.stop();
  }

  fs::path dir_;
  HINSTANCE inst_ = nullptr;
  HWND win_ = nullptr;
  bool enabled_ = false;
  Rng rng_;
  std::deque<Out> outbox_;
  int send_wait_ = 0;
  std::vector<std::string> deck_, extra_8ball_, externals_;
  std::vector<TarotCard> tarot_;
  std::map<std::string, std::vector<std::string>> words_;
  std::vector<std::pair<std::string, std::string>> files_;  // label, path
  std::string trivia_file_;
  int rounds_ = 10;
  Trivia trivia_;
  Scores trivia_all_, hang_wins_;
  Hangman hang_;
  int lobby_ms_ = 0, lobby_mark_ = 0;
};

namespace {
LRESULT CALLBACK wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (!g_mod) return DefWindowProcA(h, m, w, l);
  switch (m) {
    case WM_COMMAND: g_mod->on_command_id(LOWORD(w), HIWORD(w)); return 0;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: g_mod->window_closed(); return 0;
    default: return DefWindowProcA(h, m, w, l);
  }
}
}  // namespace

FURN_DEFINE_MODULE(ParlorModule, "Parlor", "1.0.0", "Furnarchy 4 (after the Magic 8-Ball, Coin Cards and Tarot, Trivia Host and Hangman plugins)",
                   "Chat games: 8-ball, coin, cards, tarot, trivia from text files, and hangman with a join window")
