// Chatty: Markdown Chat + Notifier + player colouring in one module.
//  - Markdown: *italic*, **bold**, _underline_, [text](link) in what you type is turned into chat markup.
//  - Triggers: a word you choose can play a sound and/or show in colour when it appears in chat.
//  - Player colours: everything a chosen player says is shown in the colour you pick (only you see it).
// Right-click the module icon for the window. The "Format text" boxes put formatted text into the game's chat
// input box (they never send it). Commands: chatty, notify ..., mdtest
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "chatty_logic.hpp"
#include "furn/ui_theme.hpp"
#include "furn/module.hpp"
#include "md_logic.hpp"
#include "notify_logic.hpp"

namespace fs = std::filesystem;
using notifier::Entry;

namespace {
enum {
  ID_TAB = 100,
  F_BOLD = 110, F_BOLD_BTN, F_ITAL, F_ITAL_BTN, F_UNDER, F_UNDER_BTN, F_LINKTXT, F_LINKURL, F_LINK_BTN, C_MD,
  T_LIST = 130, T_WORD, T_COLOR, T_SOUND, T_ADD, T_REMOVE, T_PLAY, T_FOLDER, T_DEFSOUND, T_HILITE, T_PREVIEW, T_FLASH, T_FLASHW,
  P_LIST = 150, P_NAME, P_COLOR, P_NEARBY, P_ADD, P_REMOVE, P_PREVIEW, P_ON
};
const char kClass[] = "FurnarchyChattyWindow";
LRESULT CALLBACK wnd_proc(HWND, UINT, WPARAM, LPARAM);
const char* const kSystemSounds[] = {"Asterisk", "Beep", "Exclamation", "Hand", "Question"};
}  // namespace

class ChattyModule;
static ChattyModule* g_mod = nullptr;

class ChattyModule final : public furn::Module {
 public:
  explicit ChattyModule(const FurnHost& h) : Module(h) { g_mod = this; }
  ~ChattyModule() override { g_mod = nullptr; }

  void on_start() override {
    register_command("chatty");
    register_command("notify");
    register_command("mdtest");
    register_command("markdown");
    dir_ = fs::path(data_dir()) / "chatty";
    std::error_code ec;
    fs::create_directories(dir_ / "sounds", ec);
    // From the separate Notifier / Markdown Chat modules (they kept their files in the shared data folder).
    const fs::path old = fs::path(data_dir());
    if (!fs::exists(dir_ / "triggers.txt", ec) && fs::exists(old / "patterns.txt", ec)) fs::copy_file(old / "patterns.txt", dir_ / "triggers.txt", ec);
    if (!fs::exists(dir_ / "settings.ini", ec) && fs::exists(old / "settings.ini", ec)) fs::copy_file(old / "settings.ini", dir_ / "settings.ini", ec);
    if (fs::exists(old / "sounds", ec))
      for (const auto& f : fs::directory_iterator(old / "sounds", ec))
        if (!fs::exists(dir_ / "sounds" / f.path().filename(), ec)) fs::copy_file(f.path(), dir_ / "sounds" / f.path().filename(), ec);
    load();
  }
  void on_stop() override { if (win_ && IsWindow(win_)) DestroyWindow(win_); }
  void on_enable(bool e) override { enabled_ = e; }
  void on_configure() override { open_window(); }

  void on_outbound(const FurnLine& line) override {
    if (!enabled_ || !md_on_ || line.origin != FURN_ORIGIN_WIRE || !line.text) return;
    const std::string out = mdchat::process_line(line.text, false);  // the server blocks colours in speech
    if (!out.empty() && out != line.text) revise_line(out);
  }

  void on_inbound(const FurnLine& line) override {
    if (!enabled_ || line.origin != FURN_ORIGIN_WIRE || !line.text || line.revision != FURN_REV_DRAFT) return;
    const std::string raw = line.text;
    const auto chat = notifier::parse_inbound(raw);
    if (!chat) return;
    const Entry* first = nullptr;
    for (const auto& e : entries_)
      if (notifier::matches(chat->message, e.pattern)) { first = &e; break; }
    std::string colored;
    if (first) colored = notifier::colorize(raw, *chat, entries_);
    if (colored.empty() && players_on_) colored = chatty::colorize_player(raw, players_);  // a trigger's colour wins
    if (!colored.empty()) revise_line(colored);
    const bool flash = first ? (first->flash == "on" || (first->flash.empty() && flash_)) : false;
    if (first) notify(chat->sender + ": " + chat->message, first->sound, /*show=*/colored.empty(), flash);
    if (chat->whisper && flash_whisper_ && !flash) flash_taskbar();
  }

  bool on_command(const std::vector<std::string_view>& a) override {
    if (a.empty()) return false;
    if (a[0] == "chatty") {
      if (a.size() > 1 && a[1] == "help") help(); else open_window();
      return true;
    }
    if (a[0] == "mdtest") {
      speak("Styles: <b>bold</b> <i>italic</i> <u>underline</u> <b><i>bold italic</i></b>");
      return true;
    }
    if (a[0] == "markdown") {
      if (a.size() >= 3 && a[1] == "on") md_on_ = true;
      speak(std::string("Markdown formatting is <b>") + (md_on_ ? "on" : "off") + "</b>. Change it in the Chatty window.");
      return true;
    }
    if (a[0] != "notify") return false;
    return notify_command(a);
  }

  // ---- the window ------------------------------------------------------------------------------------
  void open_window() {
    if (win_ && IsWindow(win_)) { ShowWindow(win_, SW_SHOW); SetForegroundWindow(win_); refresh_lists(); return; }
    INITCOMMONCONTROLSEX icc{sizeof icc, ICC_TAB_CLASSES};
    InitCommonControlsEx(&icc);
    HINSTANCE inst = instance();
    WNDCLASSA wc{};
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kClass;
    RegisterClassA(&wc);
    RECT want{0, 0, 568, 400};
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&want, style, FALSE);
    win_ = CreateWindowExA(WS_EX_TOOLWINDOW, kClass, "Chatty", style, CW_USEDEFAULT, CW_USEDEFAULT, want.right - want.left, want.bottom - want.top,
                           static_cast<HWND>(client_window()), nullptr, inst, nullptr);
    if (win_) furn::ui::skin(win_, data_dir());
    if (!win_) { speak("Could not open the Chatty window.", true); return; }
    inst_ = inst;
    tab_ = CreateWindowExA(0, WC_TABCONTROLA, "", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | TCS_TABS, 0, 0, 568, 28, win_,
                           reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_TAB)), inst, nullptr);
    SendMessageA(tab_, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    const char* names[] = {"Format text", "Triggers", "Player colours"};
    for (int i = 0; i < 3; ++i) {
      TCITEMA ti{};
      ti.mask = TCIF_TEXT;
      ti.pszText = const_cast<char*>(names[i]);
      SendMessageA(tab_, TCM_INSERTITEMA, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(&ti));
    }
    build_format_page();
    build_trigger_page();
    build_player_page();
    refresh_lists();
    show_page(0);
    ShowWindow(win_, SW_SHOW);
    SetForegroundWindow(win_);
  }

  void show_page(int p) {
    for (int i = 0; i < 3; ++i)
      for (HWND h : pages_[i]) ShowWindow(h, i == p ? SW_SHOW : SW_HIDE);
    page_ = p;
    if (p == 2) fill_nearby();
  }

  void on_command_id(int id, int notify_code) {
    switch (id) {
      case F_BOLD_BTN: insert(chatty::wrap('b', text_of(F_BOLD))); break;
      case F_ITAL_BTN: insert(chatty::wrap('i', text_of(F_ITAL))); break;
      case F_UNDER_BTN: insert(chatty::wrap('u', text_of(F_UNDER))); break;
      case F_LINK_BTN: insert(chatty::link(text_of(F_LINKTXT), text_of(F_LINKURL))); break;
      case C_MD: md_on_ = checked(C_MD); save_settings(); break;
      case T_ADD: trigger_add(); break;
      case T_REMOVE: trigger_remove(); break;
      case T_PLAY: notify_sound(text_of(T_SOUND), true); break;
      case T_PREVIEW: preview(text_of(T_WORD), text_of(T_COLOR)); break;
      case T_FOLDER: ShellExecuteA(win_, "open", (dir_ / "sounds").string().c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
      case T_HILITE: highlight_ = checked(T_HILITE); save_settings(); break;
      case T_FLASH: flash_ = checked(T_FLASH); save_settings(); break;
      case T_FLASHW: flash_whisper_ = checked(T_FLASHW); save_settings(); break;
      case T_DEFSOUND:
        if (notify_code == CBN_SELCHANGE || notify_code == CBN_KILLFOCUS || notify_code == CBN_EDITCHANGE) {
          std::string s = notify_code == CBN_SELCHANGE ? combo_sel_text(T_DEFSOUND) : text_of(T_DEFSOUND);
          if (valid_sound(s) || s.empty()) { sound_ = s.empty() ? "none" : s; save_settings(); }
        }
        break;
      case T_LIST:
        if (notify_code == LBN_SELCHANGE) trigger_pick();
        break;
      case P_LIST:
        if (notify_code == LBN_SELCHANGE) player_pick();
        break;
      case P_NEARBY:
        if (notify_code == CBN_SELCHANGE) SetDlgItemTextA(win_, P_NAME, combo_sel_text(P_NEARBY).c_str());
        break;
      case P_ADD: player_add(); break;
      case P_REMOVE: player_remove(); break;
      case P_PREVIEW: preview(text_of(P_NAME), text_of(P_COLOR)); break;
      case P_ON: players_on_ = checked(P_ON); save_settings(); break;
      default: break;
    }
  }
  void on_notify(NMHDR* h) {
    if (h->idFrom == ID_TAB && h->code == TCN_SELCHANGE) show_page(static_cast<int>(SendMessageA(tab_, TCM_GETCURSEL, 0, 0)));
  }
  void window_closed() { win_ = tab_ = nullptr; for (auto& p : pages_) p.clear(); }

 private:
  static HINSTANCE instance() {
    HINSTANCE inst = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(&wnd_proc), &inst);
    return inst;
  }
  HWND mk(int page, const char* cls, const char* text, DWORD style, int x, int y, int w, int h, int id, DWORD ex = 0) {
    HWND c = CreateWindowExA(ex, cls, text, WS_CHILD | style, x, y, w, h, win_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), inst_, nullptr);
    SendMessageA(c, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    pages_[page].push_back(c);
    return c;
  }
  HWND label(int page, const char* t, int x, int y, int w, int h = 16) { return mk(page, "STATIC", t, SS_LEFT, x, y, w, h, 0); }
  HWND edit(int page, int x, int y, int w, int id) { return mk(page, "EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, x, y, w, 22, id, WS_EX_CLIENTEDGE); }
  HWND button(int page, const char* t, int x, int y, int w, int id, int h = 24) { return mk(page, "BUTTON", t, BS_PUSHBUTTON | WS_TABSTOP, x, y, w, h, id); }
  HWND combo(int page, int x, int y, int w, int id, bool editable) {
    return mk(page, "COMBOBOX", "", (editable ? CBS_DROPDOWN : CBS_DROPDOWNLIST) | CBS_AUTOHSCROLL | WS_VSCROLL | WS_TABSTOP, x, y, w, 240, id);
  }
  static void add_items(HWND c, const std::vector<std::string>& v) {
    for (const auto& s : v) SendMessageA(c, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s.c_str()));
  }
  std::string text_of(int id) const {
    char b[512] = {};
    GetDlgItemTextA(win_, id, b, sizeof b);
    std::string s = b;
    while (!s.empty() && s.back() == ' ') s.pop_back();
    s.erase(0, s.find_first_not_of(' ') == std::string::npos ? s.size() : s.find_first_not_of(' '));
    return s;
  }
  std::string combo_sel_text(int id) const {
    const LRESULT i = SendDlgItemMessageA(win_, id, CB_GETCURSEL, 0, 0);
    if (i == CB_ERR) return {};
    char b[256] = {};
    SendDlgItemMessageA(win_, id, CB_GETLBTEXT, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(b));
    return b;
  }
  bool checked(int id) const { return SendDlgItemMessageA(win_, id, BM_GETCHECK, 0, 0) == BST_CHECKED; }
  void check(int id, bool on) const { SendDlgItemMessageA(win_, id, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0); }

  // page 0: format text -----------------------------------------------------------------------------------
  void build_format_page() {
    label(0, "Type some words, press Insert, and the formatted text appears in the game's chat box. Nothing is sent - press Enter in the game when you are ready.", 12, 40, 544, 32);
    struct Row { const char* name; const char* example; int edit_id, btn_id; };
    const Row rows[] = {{"Bold", "**word**", F_BOLD, F_BOLD_BTN}, {"Italic", "*word*", F_ITAL, F_ITAL_BTN}, {"Underline", "_word_", F_UNDER, F_UNDER_BTN}};
    int y = 84;
    for (const auto& r : rows) {
      label(0, r.name, 12, y + 4, 70);
      edit(0, 86, y, 330, r.edit_id);
      button(0, "Insert", 426, y - 1, 80, r.btn_id);
      label(0, r.example, 512, y + 4, 56);
      y += 36;
    }
    label(0, "Link text", 12, y + 4, 70);
    edit(0, 86, y, 330, F_LINKTXT);
    label(0, "Address", 12, y + 40, 70);
    edit(0, 86, y + 36, 330, F_LINKURL);
    button(0, "Insert", 426, y + 17, 80, F_LINK_BTN);
    label(0, "[text](address)", 512, y + 21, 56);
    mk(0, "BUTTON", "Turn *stars*, _underscores_ and [links](address) into formatting as I send my chat", BS_AUTOCHECKBOX | WS_TABSTOP, 12, 280, 544, 20, C_MD);
    label(0, "Colours in speech are removed by the game's server for other players, so there is no colour box here: use the Triggers and Player colours tabs to colour what you receive.", 12, 312, 544, 32);
  }

  // page 1: triggers --------------------------------------------------------------------------------------
  void build_trigger_page() {
    label(1, "Words to watch for in chat. A match can play a sound and/or show the message in colour.", 12, 36, 544);
    mk(1, "LISTBOX", "", LBS_NOTIFY | WS_VSCROLL | WS_TABSTOP, 12, 56, 544, 130, T_LIST, WS_EX_CLIENTEDGE);
    label(1, "Word or phrase  (also *glob* and /regex/)", 12, 194, 250);
    edit(1, 12, 212, 250, T_WORD);
    label(1, "Colour or style", 272, 194, 140);
    HWND c = combo(1, 272, 212, 130, T_COLOR, true);
    add_items(c, {""});
    add_items(c, chatty::colour_names());
    add_items(c, chatty::style_names());
    label(1, "Sound", 412, 194, 100);
    HWND s = combo(1, 412, 212, 144, T_SOUND, true);
    fill_sounds(s);
    button(1, "Add / update", 12, 244, 110, T_ADD);
    button(1, "Remove", 128, 244, 80, T_REMOVE);
    button(1, "Preview colour", 214, 244, 110, T_PREVIEW);
    button(1, "Play sound", 330, 244, 90, T_PLAY);
    button(1, "Sounds folder", 426, 244, 130, T_FOLDER);
    label(1, "Sound for triggers that have none:", 12, 288, 220);
    HWND d = combo(1, 236, 284, 144, T_DEFSOUND, true);
    fill_sounds(d);
    mk(1, "BUTTON", "Show a [notify] line when there is no colour", BS_AUTOCHECKBOX | WS_TABSTOP, 12, 316, 340, 20, T_HILITE);
    mk(1, "BUTTON", "Flash taskbar for triggers", BS_AUTOCHECKBOX | WS_TABSTOP, 360, 316, 196, 20, T_FLASH);
    mk(1, "BUTTON", "Flash taskbar for whispers", BS_AUTOCHECKBOX | WS_TABSTOP, 360, 288, 196, 20, T_FLASHW);
    label(1, "Triggers are silent until you set a sound. Put your own .wav files in the Sounds folder and pick them from the Sound box. A colour can also be typed as #rrggbb.", 12, 342, 544, 32);
  }
  void fill_sounds(HWND c) {
    add_items(c, {"none"});
    for (const char* n : kSystemSounds) SendMessageA(c, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(n));
    std::error_code ec;
    for (const auto& f : fs::directory_iterator(dir_ / "sounds", ec))
      if (f.path().extension() == ".wav") { const std::string n = f.path().stem().string(); SendMessageA(c, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(n.c_str())); }
  }

  // page 2: player colours -------------------------------------------------------------------------------
  void build_player_page() {
    label(2, "Everything these players say, whisper or emote is shown to you in the colour you pick.", 12, 36, 544);
    mk(2, "LISTBOX", "", LBS_NOTIFY | WS_VSCROLL | WS_TABSTOP, 12, 56, 544, 130, P_LIST, WS_EX_CLIENTEDGE);
    label(2, "Player name", 12, 194, 200);
    edit(2, 12, 212, 200, P_NAME);
    label(2, "Players in this dream", 222, 194, 170);
    combo(2, 222, 212, 170, P_NEARBY, false);
    label(2, "Colour", 402, 194, 100);
    HWND c = combo(2, 402, 212, 154, P_COLOR, true);
    add_items(c, chatty::colour_names());
    button(2, "Add / update", 12, 244, 110, P_ADD);
    button(2, "Remove", 128, 244, 80, P_REMOVE);
    button(2, "Preview colour", 214, 244, 110, P_PREVIEW);
    mk(2, "BUTTON", "Colour these players' chat", BS_AUTOCHECKBOX | WS_TABSTOP, 12, 284, 300, 20, P_ON);
    label(2, "Pick a name from the dream list or type one. Only you see the colours. A colour can also be typed as #rrggbb. A trigger's colour wins when both apply.", 12, 316, 544, 32);
  }
  void fill_nearby() {
    SendDlgItemMessageA(win_, P_NEARBY, CB_RESETCONTENT, 0, 0);
    std::vector<std::string> names;
    for (const auto& a : world_avatars()) if (a.name[0]) names.emplace_back(a.name);
    std::sort(names.begin(), names.end());
    add_items(GetDlgItem(win_, P_NEARBY), names);
  }

  // lists ----------------------------------------------------------------------------------------------
  void refresh_lists() {
    if (!win_) return;
    check(C_MD, md_on_);
    check(T_HILITE, highlight_);
    check(T_FLASH, flash_);
    check(T_FLASHW, flash_whisper_);
    check(P_ON, players_on_);
    SetDlgItemTextA(win_, T_DEFSOUND, sound_.c_str());
    SendDlgItemMessageA(win_, T_LIST, LB_RESETCONTENT, 0, 0);
    for (const auto& e : entries_) {
      std::string l = e.pattern;
      if (!e.color.empty()) l += "     colour: " + e.color;
      if (!e.sound.empty()) l += "     sound: " + e.sound;
      SendDlgItemMessageA(win_, T_LIST, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(l.c_str()));
    }
    SendDlgItemMessageA(win_, P_LIST, LB_RESETCONTENT, 0, 0);
    for (const auto& p : players_) {
      const std::string l = p.name + "     colour: " + p.color;
      SendDlgItemMessageA(win_, P_LIST, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(l.c_str()));
    }
  }
  void trigger_pick() {
    const auto i = static_cast<std::size_t>(SendDlgItemMessageA(win_, T_LIST, LB_GETCURSEL, 0, 0));
    if (i >= entries_.size()) return;
    SetDlgItemTextA(win_, T_WORD, entries_[i].pattern.c_str());
    SetDlgItemTextA(win_, T_COLOR, entries_[i].color.c_str());
    SetDlgItemTextA(win_, T_SOUND, entries_[i].sound.c_str());
  }
  void player_pick() {
    const auto i = static_cast<std::size_t>(SendDlgItemMessageA(win_, P_LIST, LB_GETCURSEL, 0, 0));
    if (i >= players_.size()) return;
    SetDlgItemTextA(win_, P_NAME, players_[i].name.c_str());
    SetDlgItemTextA(win_, P_COLOR, players_[i].color.c_str());
  }
  void trigger_add() {
    Entry e;
    e.pattern = text_of(T_WORD);
    e.color = text_of(T_COLOR);
    e.sound = text_of(T_SOUND);
    if (e.pattern.empty()) { speak("Chatty: type a word or phrase first.", true); return; }
    if (!e.color.empty() && notifier::resolve_color(e.color).empty()) { speak("Chatty: unknown colour. Pick one from the list or type #rrggbb.", true); return; }
    if (!e.sound.empty() && !valid_sound(e.sound)) { speak("Chatty: unknown sound. Pick one from the list.", true); return; }
    if (furn::text::iequals(e.sound, "none")) e.sound = "none";
    auto it = std::find_if(entries_.begin(), entries_.end(), [&](const Entry& x) { return x.pattern == e.pattern; });
    if (it == entries_.end()) entries_.push_back(e); else { e.flash = it->flash; *it = e; }
    save_entries();
    refresh_lists();
  }
  void trigger_remove() {
    const std::string w = text_of(T_WORD);
    const auto n = entries_.size();
    entries_.erase(std::remove_if(entries_.begin(), entries_.end(), [&](const Entry& x) { return x.pattern == w; }), entries_.end());
    if (entries_.size() < n) { save_entries(); refresh_lists(); SetDlgItemTextA(win_, T_WORD, ""); }
  }
  void player_add() {
    const std::string n = text_of(P_NAME), c = text_of(P_COLOR);
    if (n.empty()) { speak("Chatty: type or pick a player name first.", true); return; }
    const std::string r = notifier::resolve_color(c);
    if (r.empty() || r[0] == '!') { speak("Chatty: pick a colour from the list, or type #rrggbb.", true); return; }
    chatty::set_player(players_, n, c);
    save_players();
    refresh_lists();
  }
  void player_remove() {
    if (chatty::remove_player(players_, text_of(P_NAME))) { save_players(); refresh_lists(); SetDlgItemTextA(win_, P_NAME, ""); }
  }
  void preview(const std::string& who, const std::string& colour) {
    const std::string c = notifier::resolve_color(colour);
    const std::string name = esc(who.empty() ? "Someone" : who);
    if (c.empty()) { speak("Chatty: pick a colour first.", true); return; }
    if (c[0] == '!') speak(std::string("<") + c[1] + ">" + name + ": this is how the message looks</" + c[1] + ">");
    else speak("<font color='" + c + "'>" + name + ": this is how the message looks</font>");
  }
  void insert(const std::string& text) {
    const int r = insert_input(text);
    if (r == 0) speak("Chatty: could not find the chat box, so the text was copied. Click the chat box and press Ctrl+V.");
    else if (r < 0) speak("Chatty: could not put text in the chat box.", true);
  }

  // settings --------------------------------------------------------------------------------------------
  void load() {
    entries_.clear();
    std::ifstream p(dir_ / "triggers.txt");
    for (std::string l; std::getline(p, l);) {
      while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
      if (l.empty()) continue;
      Entry e;
      const auto t1 = l.find('\t');
      e.pattern = l.substr(0, t1);
      if (t1 != std::string::npos) {
        const auto t2 = l.find('\t', t1 + 1);
        e.color = l.substr(t1 + 1, t2 == std::string::npos ? std::string::npos : t2 - t1 - 1);
        if (t2 != std::string::npos) {
          const auto t3 = l.find('\t', t2 + 1);
          e.sound = l.substr(t2 + 1, t3 == std::string::npos ? std::string::npos : t3 - t2 - 1);
          if (t3 != std::string::npos) e.flash = l.substr(t3 + 1);
        }
      }
      entries_.push_back(std::move(e));
    }
    std::ifstream s(dir_ / "settings.ini");
    for (std::string l; std::getline(s, l);) {
      while (!l.empty() && l.back() == '\r') l.pop_back();
      const auto eq = l.find('=');
      if (eq == std::string::npos) continue;
      const auto k = l.substr(0, eq), v = l.substr(eq + 1);
      if (k == "sound") sound_ = v;
      else if (k == "soundFile") sound_file_ = v;
      else if (k == "highlight") highlight_ = v != "0";
      else if (k == "markdown") md_on_ = v != "0";
      else if (k == "flash") flash_ = v == "1";
      else if (k == "flashwhisper") flash_whisper_ = v == "1";
      else if (k == "playercolors") players_on_ = v != "0";
    }
    std::ifstream pf(dir_ / "players.txt");
    std::ostringstream ss;
    ss << pf.rdbuf();
    players_ = chatty::parse_players(ss.str());
  }
  void save_entries() {
    std::ofstream f(dir_ / "triggers.txt", std::ios::trunc);
    for (const auto& e : entries_) f << e.pattern << '\t' << e.color << '\t' << e.sound << '\t' << e.flash << "\n";
  }
  void save_players() {
    std::ofstream f(dir_ / "players.txt", std::ios::trunc | std::ios::binary);
    f << chatty::serialize_players(players_);
  }
  void save_settings() {
    std::ofstream f(dir_ / "settings.ini", std::ios::trunc);
    f << "sound=" << sound_ << "\nsoundFile=" << sound_file_ << "\nhighlight=" << (highlight_ ? 1 : 0) << "\nmarkdown=" << (md_on_ ? 1 : 0)
      << "\nplayercolors=" << (players_on_ ? 1 : 0) << "\nflash=" << (flash_ ? 1 : 0)
      << "\nflashwhisper=" << (flash_whisper_ ? 1 : 0) << "\n";
  }

  // sounds + commands (from Notifier) --------------------------------------------------------------------
  static std::string esc(const std::string& s) { return furn::text::escape_markup(s); }
  bool valid_sound(const std::string& s) const {
    if (furn::text::iequals(s, "none")) return true;
    for (const char* n : kSystemSounds) if (furn::text::iequals(s, n)) return true;
    return !resolve_wav(s).empty();
  }
  std::string resolve_wav(const std::string& s) const {
    std::error_code ec;
    for (const auto& name : {s, s + ".wav"}) {
      const fs::path inside = dir_ / "sounds" / name;
      if (fs::is_regular_file(inside, ec)) return inside.string();
      const fs::path direct(name);
      if (direct.is_absolute() && fs::is_regular_file(direct, ec)) return direct.string();
    }
    return {};
  }
  void notify_sound(const std::string& sound, bool force) {
    std::string s = sound.empty() ? (sound_ == "file" ? sound_file_ : sound_) : sound;
    if (s.empty() || furn::text::iequals(s, "none")) {
      if (force) speak("Chatty: pick a sound first.");
      return;
    }
    bool system = false;
    for (const char* n : kSystemSounds) if (furn::text::iequals(s, n)) system = true;
    if (!system) {
      const std::string wav = resolve_wav(s);
      if (wav.empty()) { speak("Chatty could not find the sound \"" + esc(s) + "\".", true); return; }
      s = wav;
    }
    if (play_sound(s) != 0) speak("Chatty could not play the sound.", true);
  }
  void notify(const std::string& body, const std::string& sound, bool show, bool flash = false) {
    if (highlight_ && show) speak("<b>[notify]</b> " + esc(body));
    notify_sound(sound, false);
    if (flash) flash_taskbar();
  }
  // Blinks the client's taskbar button until it is brought to the front (nothing happens while it already is).
  static BOOL CALLBACK find_top(HWND h, LPARAM lp) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
    *reinterpret_cast<HWND*>(lp) = h;
    return FALSE;
  }
  void flash_taskbar() const {
    HWND top = nullptr;
    if (HWND w = static_cast<HWND>(client_window())) top = GetAncestor(w, GA_ROOT);
    if (!top) EnumWindows(&find_top, reinterpret_cast<LPARAM>(&top));
    if (!top || GetForegroundWindow() == top) return;
    FLASHWINFO fi{};
    fi.cbSize = sizeof fi;
    fi.hwnd = top;
    fi.dwFlags = FLASHW_ALL | FLASHW_TIMERNOFG;
    FlashWindowEx(&fi);
  }

  void help() {
    explain("<b>Chatty</b> formats your chat, watches for trigger words and colours chosen players. Right-click its icon for the window.");
    explain("chatty - open the window (tabs: Format text, Triggers, Player colours)");
    explain("notify add WORD [color=red] [sound=Beep] [flash=on], notify flash on|off, notify flash whisper on|off, notify set, notify remove WORD, notify list, notify test [WORD], notify sound NAME");
    explain("mdtest - show what bold / italic / underline look like");
  }
  bool notify_command(const std::vector<std::string_view>& a) {
    const std::string sub = a.size() > 1 ? furn::text::to_lower(std::string(a[1])) : "";
    std::vector<std::string> args;
    for (std::size_t i = 2; i < a.size(); ++i) args.emplace_back(a[i]);
    if ((sub == "add" || sub == "set") && !args.empty()) {
      Entry e;
      bool has_color = false, has_sound = false, has_flash = false;
      std::string pat;
      for (std::string t : args) {
        if (t.size() > 2 && t.front() == '[' && t.back() == ']') {  // [color=blue] / [sound=Beep] are accepted too
          const std::string inner = t.substr(1, t.size() - 2);
          if (furn::text::istarts_with(inner, "color=") || furn::text::istarts_with(inner, "sound=") || furn::text::istarts_with(inner, "flash=")) t = inner;
        }
        if (furn::text::istarts_with(t, "color=")) { e.color = t.substr(6); has_color = true; }
        else if (furn::text::istarts_with(t, "sound=")) { e.sound = t.substr(6); has_sound = true; }
        else if (furn::text::istarts_with(t, "flash=")) {
          const std::string v = t.substr(6);
          e.flash = furn::text::iequals(v, "on") ? "on" : furn::text::iequals(v, "off") ? "off" : "";
          has_flash = true;
        }
        else pat += (pat.empty() ? "" : " ") + t;
      }
      if (pat.empty()) { speak("Usage: notify add WORD [color=red] [sound=Beep]", true); return true; }
      if (has_color && e.color != "none" && notifier::resolve_color(e.color).empty()) { speak("Unknown colour. Open the Chatty window for the list, or use #rrggbb.", true); return true; }
      if (has_color && e.color == "none") e.color.clear();
      if (has_sound && !valid_sound(e.sound)) { speak("Unknown sound. Use Asterisk, Beep, Exclamation, Hand, Question, none, or a .wav in the sounds folder.", true); return true; }
      auto it = std::find_if(entries_.begin(), entries_.end(), [&](const Entry& x) { return x.pattern == pat; });
      if (it == entries_.end()) { e.pattern = pat; entries_.push_back(e); }
      else { if (has_color) it->color = e.color; if (has_sound) it->sound = e.sound; if (has_flash) it->flash = e.flash; }
      save_entries();
      refresh_lists();
      speak("Watching for \"" + esc(pat) + "\".");
    } else if (sub == "remove" && !args.empty()) {
      std::string pat;
      for (const auto& t : args) pat += (pat.empty() ? "" : " ") + t;
      const auto n = entries_.size();
      entries_.erase(std::remove_if(entries_.begin(), entries_.end(), [&](const Entry& x) { return x.pattern == pat; }), entries_.end());
      save_entries();
      refresh_lists();
      speak(entries_.size() < n ? "Removed \"" + esc(pat) + "\"." : "\"" + esc(pat) + "\" was not in the list.");
    } else if (sub == "flash") {
      const std::string w = args.empty() ? "" : args[0], v = args.size() > 1 ? args[1] : "";
      const auto on = [&](const std::string& s) { return furn::text::iequals(s, "on") || s == "1"; };
      if (furn::text::iequals(w, "whisper") && !v.empty()) flash_whisper_ = on(v);
      else if (!w.empty() && v.empty() && (on(w) || furn::text::iequals(w, "off"))) flash_ = on(w);
      else if (w.empty()) { /* just report */ }
      else { speak("Usage: notify flash on|off, notify flash whisper on|off", true); return true; }
      save_settings();
      refresh_lists();
      speak(std::string("Taskbar flashing: triggers <b>") + (flash_ ? "on" : "off") + "</b>, whispers <b>" + (flash_whisper_ ? "on" : "off") +
            "</b>. It blinks the Furcadia taskbar button until you click it. Per trigger: notify set WORD flash=on|off|default");
    } else if (sub == "sound" && !args.empty()) {
      if (!valid_sound(args[0])) { speak("Unknown sound.", true); return true; }
      sound_ = args[0];
      save_settings();
      speak("Default sound set to " + esc(args[0]) + ".");
    } else if (sub == "test") {
      std::string pat;
      for (const auto& t : args) pat += (pat.empty() ? "" : " ") + t;
      const Entry* e = nullptr;
      for (const auto& x : entries_) if (x.pattern == pat) e = &x;
      if (e && !e->color.empty()) preview(pat, e->color);
      notify("This is a test.", e ? e->sound : "", true, e ? (e->flash == "on" || (e->flash.empty() && flash_)) : flash_);
    } else if (sub == "list") {
      if (entries_.empty()) explain("Nothing is being watched yet.");
      for (const auto& e : entries_) explain(esc(e.pattern) + (e.color.empty() ? "" : " - colour " + e.color) + (e.sound.empty() ? "" : " - sound " + esc(e.sound)) + (e.flash.empty() ? "" : " - flash " + e.flash));
    } else {
      help();
    }
    return true;
  }

  fs::path dir_;
  HINSTANCE inst_ = nullptr;
  HWND win_ = nullptr, tab_ = nullptr;
  std::vector<HWND> pages_[3];
  int page_ = 0;
  bool enabled_ = false, md_on_ = true, highlight_ = true, players_on_ = true, flash_ = false, flash_whisper_ = false;
  std::string sound_ = "none", sound_file_;  // silent unless you set a sound
  std::vector<Entry> entries_;
  std::vector<chatty::PlayerColor> players_;
};

namespace {
LRESULT CALLBACK wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (!g_mod) return DefWindowProcA(h, m, w, l);
  switch (m) {
    case WM_COMMAND: g_mod->on_command_id(LOWORD(w), HIWORD(w)); return 0;
    case WM_NOTIFY: g_mod->on_notify(reinterpret_cast<NMHDR*>(l)); return 0;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: g_mod->window_closed(); return 0;
    default: return DefWindowProcA(h, m, w, l);
  }
}
}  // namespace

FURN_DEFINE_MODULE(ChattyModule, "Chatty", "1.0.0", "Furnarchy 4 (after Markdown Chat and Notifier by me@merklejerk.com)",
                   "Markdown formatting, trigger words with colours and sounds, and colours for chosen players")
