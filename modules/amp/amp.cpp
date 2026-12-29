// Amp: puts the song you are listening to in your description (and can announce it).
// Sources: Winamp, Spotify through the Spicetify "Connect API" extension (Amp is the local WebSocket server it connects to; the Windows
// media controls are the silent fallback) and any other Windows media player (the Windows media controls, like the OBS "SMTC" plugin, via a PowerShell helper).
// Right-click the module icon for the window (source, now-playing widget, wording). Command: song
#include <winsock2.h>
#include <windows.h>
#include <commdlg.h>
#include <windowsx.h>

#include <atomic>
#include <tlhelp32.h>
#include <urlmon.h>
#include <cstring>
#include <thread>
#include <filesystem>
#include <algorithm>
#include <fstream>
#include <ctime>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#include "furn/ui_theme.hpp"
#include "furn/module.hpp"
#include "discord_gateway.hpp"
#include "discord_extra.hpp"
#include "../chatlog/chatlog_logic.hpp"
#include "../translate/translate_logic.hpp"
#include "furn/wire.hpp"
#include "spice_server.hpp"
#include "widget_logic.hpp"
#include "winamp_logic.hpp"

namespace fs = std::filesystem;
using amp::Session;
using amp::Source;

namespace {
enum {
  ID_SRC_WINAMP = 101, ID_SRC_SPOTIFY, ID_SRC_MEDIA, ID_SRC_SPICE, ID_NOW, ID_TAG, ID_BCAST, ID_SAVE, ID_CUSTOMIZE, ID_README, ID_STATUS, ID_SHOWCARD, ID_PIN, ID_SPOTAPI,
  ID_DISCORD, ID_DTOKEN, ID_DUSER, ID_DTAG, ID_DSAVE, ID_DSTATUS, ID_DMODE_LOCAL, ID_DMODE_BOT, ID_DDETECT, ID_DRENAME, ID_DRENSAVE, ID_DRENRESET,
  ID_DIGNORE, ID_DBCAST, ID_DMORE,
  X_RPC = 401, X_APP, X_DET, X_STA, X_IMG, X_RSTAT, X_WH, X_CH, X_WSTAT, X_SAVE, X_CLOSE,
  W_TFONT = 201, W_AFONT, W_TCOLOR, W_ACOLOR, W_BGCOLOR, W_BGIMAGE, W_NOIMAGE, W_VERTICAL, W_WIDTH, W_HEIGHT, W_APPLY, W_RESET, W_PREVIEW, W_CLOSE,
  W_ALIGN, W_TEXTX, W_TEXTY, W_ART, W_ARTRIGHT, W_ARTSIZE, W_CLOSEBTN, W_CLOSEIMG, W_CLOSEDEF, W_CLOSESIZE, W_RESETPOS,
  M_PIN = 301, M_CUSTOM, M_SETTINGS, M_CLOSE
};
const char kClass[] = "FurnarchyAmpWindow";
const char kExtraClass[] = "FurnarchyAmpDiscordExtras";
LRESULT CALLBACK extra_proc(HWND, UINT, WPARAM, LPARAM);
const char kWidgetClass[] = "FurnarchyAmpWidgetEditor";
const char kCardClass[] = "FurnarchyAmpCard";
LRESULT CALLBACK card_proc(HWND, UINT, WPARAM, LPARAM);
LRESULT CALLBACK widget_proc(HWND, UINT, WPARAM, LPARAM);
LRESULT CALLBACK wnd_proc(HWND, UINT, WPARAM, LPARAM);

std::wstring read_winamp_title() {
  if (const HWND w = FindWindowA("Winamp v1.x", nullptr)) {
    wchar_t buf[256];
    const int n = GetWindowTextW(w, buf, 256);
    return std::wstring(buf, static_cast<std::size_t>(n > 0 ? n : 0));
  }
  return {};
}
bool read_two_lines(const std::string& path, std::string& a, std::string& b) {
  std::ifstream f(path);
  if (!f.good()) return false;
  std::getline(f, a);
  std::getline(f, b);
  for (auto* s : {&a, &b})
    while (!s->empty() && (s->back() == '\r' || s->back() == '\n')) s->pop_back();
  return true;
}
std::wstring widen_utf8(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring w(static_cast<std::size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}
std::string to_ansi(const std::wstring& w) {
  if (w.empty()) return {};
  const int n = WideCharToMultiByte(CP_ACP, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
  std::string s(static_cast<std::size_t>(n), '\0');
  WideCharToMultiByte(CP_ACP, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
  return s;
}

// Reads the Windows media sessions (Spotify, Firefox playing the Spotify web player, ...) and prints one snapshot every 2 s.
// Each line also names the album-art picture it saved next to this script (and when), or nothing if there is none.
const char kReaderScript[] = R"PS(param([int]$ParentPid = 0)
[Console]::OutputEncoding = New-Object System.Text.UTF8Encoding($false)
Add-Type -AssemblyName System.Runtime.WindowsRuntime
$asTask = ([System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object { $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1' })[0]
function Await($op, $type) { $t = $asTask.MakeGenericMethod($type).Invoke($null, @($op)); $t.Wait(-1) | Out-Null; $t.Result }
$null = [Windows.Media.Control.GlobalSystemMediaTransportControlsSessionManager, Windows.Media.Control, ContentType = WindowsRuntime]
$null = [Windows.Media.Control.GlobalSystemMediaTransportControlsSessionMediaProperties, Windows.Media.Control, ContentType = WindowsRuntime]
$null = [Windows.Storage.Streams.IRandomAccessStreamWithContentType, Windows.Storage.Streams, ContentType = WindowsRuntime]
$mgr = Await ([Windows.Media.Control.GlobalSystemMediaTransportControlsSessionManager]::RequestAsync()) ([Windows.Media.Control.GlobalSystemMediaTransportControlsSessionManager])
$last = @{}
$tries = @{}
while ($true) {
  if ($ParentPid -ne 0 -and -not (Get-Process -Id $ParentPid -ErrorAction SilentlyContinue)) { exit }
  try {
    foreach ($s in $mgr.GetSessions()) {
      $p = Await ($s.TryGetMediaPropertiesAsync()) ([Windows.Media.Control.GlobalSystemMediaTransportControlsSessionMediaProperties])
      $st = [int]$s.GetPlaybackInfo().PlaybackStatus
      $key = ($s.SourceAppUserModelId -replace '[^A-Za-z0-9]', '_')
      $sig = $p.Artist + '|' + $p.Title + '|' + $p.AlbumTitle
      $file = Join-Path $PSScriptRoot ('art_' + $key + '.img')
      $fresh = ($last[$key] -ne $sig)
      if ($fresh) { $last[$key] = $sig; $tries[$key] = 0 }
      if ($fresh -or (-not (Test-Path $file) -and $tries[$key] -lt 4)) {
        $tries[$key] = $tries[$key] + 1
        try {
          if ($fresh) { Remove-Item $file -ErrorAction SilentlyContinue }
          if ($p.Thumbnail) {
            $rs = Await ($p.Thumbnail.OpenReadAsync()) ([Windows.Storage.Streams.IRandomAccessStreamWithContentType])
            $net = [System.IO.WindowsRuntimeStreamExtensions]::AsStreamForRead($rs)
            $ms = New-Object System.IO.MemoryStream
            $net.CopyTo($ms)
            if ($ms.Length -gt 0) { [System.IO.File]::WriteAllBytes($file, $ms.ToArray()) }
            $net.Dispose()
          }
        } catch {}
      }
      $art = ''
      if (Test-Path $file) { $art = $file + '|' + (Get-Item $file).LastWriteTimeUtc.Ticks }
      $line = "S`t" + $s.SourceAppUserModelId + "`t" + $st + "`t" + ($p.Artist -replace "[`t`r`n]", ' ') + "`t" + ($p.Title -replace "[`t`r`n]", ' ') + "`t" + $art
      [Console]::Out.WriteLine($line)
    }
  } catch {}
  [Console]::Out.WriteLine("E")
  [Console]::Out.Flush()
  Start-Sleep -Milliseconds 2000
}
)PS";

// ---- GDI+ (loaded on demand) for pictures: the card background and the album art ----------------------
struct GdipApi {
  HMODULE lib = nullptr;
  ULONG_PTR token = 0;
  int(WINAPI* start)(ULONG_PTR*, const void*, void*) = nullptr;
  int(WINAPI* from_file)(const wchar_t*, void**) = nullptr;
  int(WINAPI* to_hbitmap)(void*, HBITMAP*, unsigned) = nullptr;
  int(WINAPI* dispose)(void*) = nullptr;
  bool ok = false;
  GdipApi() {
    lib = LoadLibraryA("gdiplus.dll");
    if (!lib) return;
    start = reinterpret_cast<decltype(start)>(GetProcAddress(lib, "GdiplusStartup"));
    from_file = reinterpret_cast<decltype(from_file)>(GetProcAddress(lib, "GdipCreateBitmapFromFile"));
    to_hbitmap = reinterpret_cast<decltype(to_hbitmap)>(GetProcAddress(lib, "GdipCreateHBITMAPFromBitmap"));
    dispose = reinterpret_cast<decltype(dispose)>(GetProcAddress(lib, "GdipDisposeImage"));
    struct { UINT32 version; void* cb; BOOL no_thread, no_codecs; } in{1, nullptr, FALSE, FALSE};
    ok = start && from_file && to_hbitmap && dispose && start(&token, &in, nullptr) == 0;
  }
  HBITMAP load(const std::wstring& path) const {
    if (!ok || path.empty()) return nullptr;
    void* bmp = nullptr;
    HBITMAP h = nullptr;
    if (from_file(path.c_str(), &bmp) == 0 && bmp) {
      to_hbitmap(bmp, &h, 0xFF000000);
      dispose(bmp);
    }
    return h;
  }
};
const GdipApi& gdip() {
  static const GdipApi g;
  return g;
}
std::string to_utf8(const std::wstring& w) {
  if (w.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
  std::string s(static_cast<std::size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
  return s;
}
COLORREF rgb_of(unsigned c) { return RGB((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF); }
unsigned pack_of(COLORREF c) { return (static_cast<unsigned>(GetRValue(c)) << 16) | (static_cast<unsigned>(GetGValue(c)) << 8) | GetBValue(c); }
}  // namespace

// The bot token is kept in settings.ini only as Windows DPAPI data (readable by this Windows account only), as hex.
std::string protect_hex(const std::string& plain) {
  if (plain.empty()) return {};
  DATA_BLOB in{static_cast<DWORD>(plain.size()), reinterpret_cast<BYTE*>(const_cast<char*>(plain.data()))}, out{};
  if (!CryptProtectData(&in, L"Furnarchy Amp", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return {};
  static const char* hex = "0123456789abcdef";
  std::string h;
  for (DWORD i = 0; i < out.cbData; ++i) { h += hex[out.pbData[i] >> 4]; h += hex[out.pbData[i] & 15]; }
  LocalFree(out.pbData);
  return h;
}
std::string unprotect_hex(const std::string& hex) {
  if (hex.empty() || hex.size() % 2) return {};
  std::vector<BYTE> raw;
  for (std::size_t i = 0; i < hex.size(); i += 2) {
    const auto nib = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
    const int a = nib(hex[i]), b = nib(hex[i + 1]);
    if (a < 0 || b < 0) return {};
    raw.push_back(static_cast<BYTE>(a * 16 + b));
  }
  DATA_BLOB in{static_cast<DWORD>(raw.size()), raw.data()}, out{};
  if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
    // a token saved by builds 1.1.8 / 1.1.9, which added an application key
    static BYTE e[] = {'F', 'u', 'r', 'n', 'a', 'r', 'c', 'h', 'y', '4', '/', 's', 'e', 'c', 'r', 'e', 't', '/', 'v', '2'};
    DATA_BLOB ent{static_cast<DWORD>(sizeof e), e};
    if (!CryptUnprotectData(&in, nullptr, &ent, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return {};
  }
  std::string plain(reinterpret_cast<char*>(out.pbData), out.cbData);
  LocalFree(out.pbData);
  return plain;
}
const char kTokenMask[] = "********";  // shown in the token box when a token is saved (the real one is never shown)

// Downloads (or loads from the cache) Discord's list of detectable games and reduces it to an index. Runs on a worker thread.
struct DetectLoad {
  std::atomic<int> state{0};  // 2 = finished
  amp::discord::DetectIndex index;
  bool downloaded = false;
  fs::path json_file, text_file;
};
void run_detect_load(const std::shared_ptr<DetectLoad>& job) {
  const auto read_all = [](const fs::path& f) {
    std::ifstream in(f, std::ios::binary);
    std::ostringstream o;
    o << in.rdbuf();
    return o.str();
  };
  const auto cache_age_days = [&]() -> double {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (!GetFileAttributesExW(job->text_file.c_str(), GetFileExInfoStandard, &a)) return 1e9;
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    const auto u = [](const FILETIME& f) { return (static_cast<unsigned long long>(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
    return static_cast<double>(u(now) - std::min(u(now), u(a.ftLastWriteTime))) / (10000000.0 * 86400.0);
  };
  amp::discord::DetectIndex cached = amp::discord::index_from_text(read_all(job->text_file));
  if (!cached.empty() && cache_age_days() < 7.0) { job->index = std::move(cached); job->state = 2; return; }
  bool ok = false;
  if (HMODULE m = LoadLibraryA("urlmon.dll")) {
    using Fn = HRESULT(WINAPI*)(void*, const wchar_t*, const wchar_t*, DWORD, void*);
    if (auto fn = reinterpret_cast<Fn>(GetProcAddress(m, "URLDownloadToFileW"))) {
      DeleteFileW(job->json_file.c_str());
      ok = fn(nullptr, L"https://discord.com/api/applications/detectable", job->json_file.c_str(), 0, nullptr) == S_OK;
    }
  }
  if (ok) {
    if (const auto j = amp::discord::parse_json(read_all(job->json_file))) {
      amp::discord::DetectIndex fresh = amp::discord::index_from_json(*j);
      if (!fresh.empty()) {
        std::ofstream out(job->text_file, std::ios::binary | std::ios::trunc);
        out << amp::discord::index_to_text(fresh);
        job->index = std::move(fresh);
        job->downloaded = true;
      }
    }
    DeleteFileW(job->json_file.c_str());
  }
  if (job->index.empty()) job->index = std::move(cached);  // no download: an old cache is better than nothing
  job->state = 2;
}

class AmpModule;
static AmpModule* g_mod = nullptr;

class AmpModule final : public furn::Module {
 public:
  explicit AmpModule(const FurnHost& h) : Module(h) { g_mod = this; }
  ~AmpModule() override {
    g_mod = nullptr;
    rpc_.stop();
    rest_.stop();
    stop_art_thread();
    stop_detect_thread();
    if (bg_bitmap_) DeleteObject(bg_bitmap_);
    if (art_bitmap_) DeleteObject(art_bitmap_);
  }

  void on_start() override {
    register_command("song");
    register_command("game");
    register_command("rpc");
    tag_id_ = desctag_register();
    dtag_id_ = desctag_register();
    dir_ = fs::path(data_dir()) / "amp";
    std::error_code ec;
    fs::create_directories(dir_, ec);
    // Settings used to live straight in the shared data folder (when the module was called Winampeeny).
    for (const char* f : {"strings.txt", "settings.ini", "widget.ini"})
      if (!fs::exists(dir_ / f, ec) && fs::exists(fs::path(data_dir()) / f, ec)) fs::copy_file(fs::path(data_dir()) / f, dir_ / f, ec);
    if (!read_two_lines((dir_ / "strings.txt").string(), tag_fmt_, bcast_fmt_))
      read_two_lines(module_root() + "/strings.txt", tag_fmt_, bcast_fmt_);
    std::ifstream s(dir_ / "settings.ini");
    for (std::string l; std::getline(s, l);) {
      while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
      if (l == "source=spotify") source_ = Source::Spicetify;  // the old Spotify choices are now Spotify (Connect API)
      else if (l == "source=media") source_ = Source::AnyMedia;
      else if (l == "source=spicetify") source_ = Source::Spicetify;
      else if (l == "source=winamp") source_ = Source::Winamp;
      else if (l == "connect_art=0") connect_art_ = false;
      else if (l == "discord=1") discord_on_ = true;
      else if (l == "discord_mode=bot") discord_mode_ = 1;
      else if (l == "rpc=1") rpc_on_ = true;
      else if (l == "wh=1") wh_on_ = true;
      else if (l.rfind("rpc_app=", 0) == 0) rpc_app_ = l.substr(8);
      else if (l.rfind("rpc_details=", 0) == 0) rpc_details_ = l.substr(12);
      else if (l.rfind("rpc_state=", 0) == 0) rpc_state_ = l.substr(10);
      else if (l.rfind("rpc_image=", 0) == 0) rpc_image_ = l.substr(10);
      else if (l.rfind("wh_channel=", 0) == 0) wh_channel_ = l.substr(11);
      else if (l.rfind("discord_bcast=", 0) == 0) discord_bcast_ = l.substr(14);
      else if (l.rfind("discord_user=", 0) == 0) discord_user_ = l.substr(13);
      else if (l.rfind("discord_fmt=", 0) == 0) discord_fmt_ = l.substr(12);
      else if (l.rfind("discord_token=", 0) == 0) discord_token_ = unprotect_hex(l.substr(14));
      else if (l.rfind("spice_port=", 0) == 0) {
        const long v = std::strtol(l.c_str() + 11, nullptr, 10);
        if (v > 0 && v < 65536) spice_port_ = static_cast<unsigned short>(v);
      }
    }
    std::ifstream wf(dir_ / "widget.ini");
    std::ostringstream ws;
    ws << wf.rdbuf();
    widget_ = amp::parse(ws.str());
    const std::string before = amp::serialize(widget_);
    adopt_stored_pictures();
    if (amp::serialize(widget_) != before) save_widget();
    reload_background();
    reload_close_image();
    apply_strip();
    apply_dstrip();
    {
      std::ifstream nf(dir_ / "game_names.txt", std::ios::binary);
      std::ostringstream ns;
      ns << nf.rdbuf();
      names_ = amp::discord::NameMemory::parse(ns.str());
    }
  }
  void on_stop() override {
    gw_.stop();
    rpc_.stop();
    rest_.stop();
    if (extra_ && IsWindow(extra_)) DestroyWindow(extra_);
    stop_detect_thread();
    desctag_set(dtag_id_, "");
    desctag_unregister(dtag_id_);
    stop_reader();
    spice_.stop();
    stop_art_thread();
    if (close_bitmap_) DeleteObject(close_bitmap_);
    for (HWND w : {editor_, card_, win_}) if (w && IsWindow(w)) DestroyWindow(w);
    desctag_set(tag_id_, "");
    desctag_unregister(tag_id_);
  }
  void on_enable(bool e) override {
    enabled_ = e;
    if (e) {
      cooldown_ = 0;
      sync_reader();
      restart_discord();
      restart_rpc();
      tag();
      if (widget_.shown) open_card();
    } else {
      stop_reader();
      spice_.stop();
      gw_.stop();
      rpc_.stop();
      rest_.stop();
      game_ = {};
      local_key_.clear();
      desctag_set(dtag_id_, "");
      desctag_set(tag_id_, "");
      if (card_ && IsWindow(card_)) DestroyWindow(card_);  // the "shown" choice is kept for next time
    }
  }
  void on_disconnected() override { song_.clear(); song_url_.clear(); dtag_dirty_ = true; tracker_.reset(); dream_.clear(); session_start_ = 0; presence_dirty_ = true; }
  bool on_chatbox(std::string_view line) override {
    if (!enabled_ || !rpc_on_) return false;
    if (line.find("dream") != std::string_view::npos) {  // kept for @rpc, so a name that is not picked up can be diagnosed
      std::lock_guard<std::mutex> l(br_m_);
      chat_dream_.push_back(std::string(line.substr(0, 140)));
      if (chat_dream_.size() > 4) chat_dream_.erase(chat_dream_.begin());
    }
    if (const auto owner = chatlog::parse_dream_owner(line)) { tracker_.on_owner(*owner, GetTickCount64()); dream_ = tracker_.current(); presence_dirty_ = true; }
    return false;
  }
  void on_logged_in() override { session_start_ = static_cast<std::int64_t>(std::time(nullptr)); presence_dirty_ = true; }
  void on_player_info() override { presence_dirty_ = true; }

  void on_inbound(const FurnLine& line) override {
    if (!enabled_ || line.origin != FURN_ORIGIN_WIRE || !line.text) return;
    const std::string_view t = line.text;
    ++inbound_seen_;
    if (t.size() > 3 && t.compare(0, 3, "]q ") == 0) {
      ++q_seen_;
      q_last_ = std::string(t.substr(0, 120));
      // "]q td2824599586 2824599586 modern": the first word is the folder the dream's temporary files are in, not its name.
      // Only a name that is not such a folder is taken as the dream's name.
      const auto sp1 = t.find(' ', 3);
      const std::string first = std::string(t.substr(3, sp1 == std::string_view::npos ? std::string_view::npos : sp1 - 3));
      const bool temp_folder = first.size() > 2 && first[0] == 't' && first[1] == 'd' && std::all_of(first.begin() + 2, first.end(), [](char c) { return c >= '0' && c <= '9'; });
      (void)temp_folder;
      tracker_.on_q(first, GetTickCount64());
      dream_ = tracker_.current();
      q_time_ = GetTickCount();
      presence_dirty_ = true;
      return;
    }
    if (!t.empty() && t[0] == '(') {
      if (const auto owner = chatlog::parse_dream_owner(t)) { tracker_.on_owner(*owner, GetTickCount64()); dream_ = tracker_.current(); presence_dirty_ = true; return; }
    }
    if (line.revision != FURN_REV_DRAFT || !wh_on_ || t.empty() || t[0] != '(') return;
    if (const auto e = chatlog::classify(t, player_name()); e && e->kind == chatlog::Kind::Whisper && e->who.rfind("You ->", 0) != 0 && !e->text.empty()) relay_whisper(e->who, e->text);
  }
  void on_configure() override { open_window(); }

  void on_tick(unsigned dt) override {
    if (!enabled_) return;
    drain_reader();
    drain_discord();
    update_presence(dt);
    scan_local(dt);
    if (cooldown_ > dt) { cooldown_ -= dt; return; }
    cooldown_ = 1000;
    Session now;
    if (source_ == Source::Winamp) now.title = amp::clean_title(read_winamp_title());
    else now = amp::pick_session(snapshot_, source_);
    const std::wstring smtc_art = now.art;
    if (source_ == Source::Spicetify) read_spicetify(now);
    const std::wstring song = amp::song_text(now);
    bool repaint = false;
    if (now.art != session_.art) {
      session_.art = now.art;
      art_tries_ = 0;
      if (!load_art(session_.art) && smtc_art != session_.art) load_art(smtc_art);
      repaint = true;
    }
    if (!art_bitmap_ && !session_.art.empty() && art_tries_ < 6) {  // also retries a picture that was still being written
      ++art_tries_;
      if (!load_art(session_.art) && smtc_art != session_.art) load_art(smtc_art);
      repaint = true;
    }
    if (session_.art.empty() && art_bitmap_) { load_art(L""); repaint = true; }
    if (song != song_ || now.title != session_.title || now.artist != session_.artist) {
      session_.title = now.title;
      session_.artist = now.artist;
      if (song != song_) { song_ = song; song_url_ = now.url; tag(); }
      repaint = true;
    }
    if (repaint) { update_now_label(); redraw_cards(); }
  }

  bool on_command(const std::vector<std::string_view>& argv) override {
    if (!argv.empty() && argv[0] == "game") return on_game_command(argv);
    if (!argv.empty() && argv[0] == "rpc") { rpc_report(); return true; }
    if (argv.empty() || argv[0] != "song") return false;
    if (argv.size() > 1 && argv[1] == "help") {
      explain("<b>Amp</b> puts the song you are playing in your description. Right-click its icon for the window.");
      explain("Sources: Winamp, Spotify (Connect API extension) or any Windows media player.");
      explain("song - announce the current song in chat (the wording is set in the window)");
      explain("song widget - show or hide the now-playing widget window");
      explain("game - announce the game you are playing (see game help)");
      return true;
    }
    if (!enabled_) { speak("Amp isn't enabled!", true); return true; }
    if (argv.size() > 1 && argv[1] == "widget") { set_card_shown(!(card_ && IsWindow(card_))); return true; }
    const auto line = amp::broadcast_line(bcast_fmt_, song_, song_url_);
    if (line.empty()) speak("No song is playing.");
    else send_to_server(line);
    return true;
  }

  bool on_game_command(const std::vector<std::string_view>& argv) {
    if (argv.size() > 1 && argv[1] == "help") {
      explain("<b>game</b> - announce the game you are playing in chat. The wording is set in Amp's window (Discord section).");
      explain("It uses the game found by Amp's Discord game detection (programs running on this PC, or your Discord bot).");
      explain("If no game is running you are told privately; nothing is sent to the room.");
      return true;
    }
    // Everything below that is not an announcement is a private message to you, never chat.
    if (!enabled_) { speak("Amp isn't enabled!", true); return true; }
    if (!discord_on_) { speak("Game detection is off. Turn on \"Show the game I'm playing\" in Amp's window (right-click its icon)."); return true; }
    const auto line = amp::discord::broadcast_line(discord_bcast_, game_);
    if (line.empty()) speak(game_.playing() ? "The game announcement wording is empty (set it in Amp's window)." : "No game is running.");
    else send_to_server(line);
    return true;
  }

  // ---- settings window ----------------------------------------------------------------------------
  void open_window() {
    if (win_ && IsWindow(win_)) { ShowWindow(win_, SW_SHOW); SetForegroundWindow(win_); update_now_label(); return; }
    HINSTANCE inst = instance();
    register_class(kClass, wnd_proc, inst);
    RECT want{0, 0, 460, 552};
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&want, style, FALSE);
    win_ = CreateWindowExA(WS_EX_TOOLWINDOW, kClass, "Amp", style, CW_USEDEFAULT, CW_USEDEFAULT, want.right - want.left, want.bottom - want.top,
                           static_cast<HWND>(client_window()), nullptr, inst, nullptr);
    if (win_) furn::ui::skin(win_, data_dir());
    if (!win_) { speak("Could not open the Amp window.", true); return; }
    const auto mk = [&](const char* cls, const char* t, DWORD st, int x, int y, int w, int h, int id, DWORD ex = 0) {
      HWND c = CreateWindowExA(ex, cls, t, WS_CHILD | WS_VISIBLE | st, x, y, w, h, win_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), inst, nullptr);
      SendMessageA(c, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
      return c;
    };
    mk("STATIC", "Music source", 0, 12, 10, 200, 16, 0);
    mk("BUTTON", "Winamp", BS_AUTORADIOBUTTON | WS_GROUP | WS_TABSTOP, 12, 30, 200, 20, ID_SRC_WINAMP);
    mk("BUTTON", "Spotify (Connect API)", BS_AUTORADIOBUTTON, 12, 52, 200, 20, ID_SRC_SPICE);
    mk("BUTTON", "Use Connect API for Album Art", BS_AUTOCHECKBOX | WS_TABSTOP, 28, 72, 200, 18, ID_SPOTAPI);
    mk("BUTTON", "Any media player", BS_AUTORADIOBUTTON, 12, 94, 200, 20, ID_SRC_MEDIA);
    mk("STATIC", "Now-playing widget", 0, 232, 10, 216, 16, 0);
    mk("BUTTON", "Show the widget window", BS_AUTOCHECKBOX | WS_TABSTOP, 232, 30, 216, 20, ID_SHOWCARD);
    mk("BUTTON", "Keep it on top of other windows", BS_AUTOCHECKBOX | WS_TABSTOP, 232, 52, 216, 20, ID_PIN);
    mk("BUTTON", "Customize...", BS_PUSHBUTTON | WS_TABSTOP, 232, 76, 104, 26, ID_CUSTOMIZE);
    mk("BUTTON", "Read Me", BS_PUSHBUTTON | WS_TABSTOP, 344, 76, 104, 26, ID_README);
    mk("STATIC", "", SS_LEFT | SS_ENDELLIPSIS, 12, 126, 436, 18, ID_NOW);
    mk("STATIC", "Description tag (%song, or %songlink for the title as a clickable Spotify link; Connect API only):", 0, 12, 154, 420, 16, 0);
    mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, 12, 172, 340, 22, ID_TAG, WS_EX_CLIENTEDGE);
    mk("STATIC", "Announcement (start with : to emote; %song/%songlink/%link work here too):", 0, 12, 200, 420, 16, 0);
    mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, 12, 218, 340, 22, ID_BCAST, WS_EX_CLIENTEDGE);
    mk("BUTTON", "Save wording", BS_PUSHBUTTON | WS_TABSTOP, 360, 216, 88, 26, ID_SAVE);
    status_ = mk("STATIC", "", SS_LEFT, 12, 248, 436, 16, ID_STATUS);
    mk("STATIC", "Discord game", 0, 12, 276, 320, 16, 0);
    mk("BUTTON", "Presence + whispers...", BS_PUSHBUTTON | WS_TABSTOP, 332, 271, 116, 24, ID_DMORE);
    mk("BUTTON", "Show the game I'm playing", BS_AUTOCHECKBOX | WS_TABSTOP, 12, 296, 436, 20, ID_DISCORD);
    mk("BUTTON", "Detect it from the programs running on this PC (no bot)", BS_AUTORADIOBUTTON | WS_GROUP | WS_TABSTOP, 12, 318, 436, 20, ID_DMODE_LOCAL);
    mk("BUTTON", "Ask Discord through a bot (exact status; needs setup, see Read Me)", BS_AUTORADIOBUTTON, 12, 338, 436, 20, ID_DMODE_BOT);
    const auto mkw = [&](const wchar_t* cls, const wchar_t* t, DWORD st, int x, int y, int w, int h, int id, DWORD ex = 0) {
      HWND c = CreateWindowExW(ex, cls, t, WS_CHILD | WS_VISIBLE | st, x, y, w, h, win_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), inst, nullptr);
      SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
      return c;
    };
    local_ctls_.clear();
    bot_ctls_.clear();
    local_ctls_.push_back(mkw(L"STATIC", L"", SS_LEFT | SS_ENDELLIPSIS, 12, 366, 436, 16, ID_DDETECT));
    local_ctls_.push_back(mk("STATIC", "Show as", 0, 12, 394, 54, 16, 0));
    local_ctls_.push_back(mkw(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, 70, 390, 190, 22, ID_DRENAME, WS_EX_CLIENTEDGE));
    local_ctls_.push_back(mk("BUTTON", "Set name", BS_PUSHBUTTON | WS_TABSTOP, 266, 389, 60, 24, ID_DRENSAVE));
    local_ctls_.push_back(mk("BUTTON", "Reset", BS_PUSHBUTTON | WS_TABSTOP, 330, 389, 54, 24, ID_DRENRESET));
    local_ctls_.push_back(mk("BUTTON", "Ignore", BS_PUSHBUTTON | WS_TABSTOP, 388, 389, 60, 24, ID_DIGNORE));
    bot_ctls_.push_back(mk("STATIC", "Bot token", 0, 12, 368, 66, 16, 0));
    bot_ctls_.push_back(mk("EDIT", "", ES_AUTOHSCROLL | ES_PASSWORD | WS_TABSTOP, 84, 364, 364, 22, ID_DTOKEN, WS_EX_CLIENTEDGE));
    bot_ctls_.push_back(mk("STATIC", "Your user ID", 0, 12, 396, 70, 16, 0));
    bot_ctls_.push_back(mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, 84, 392, 200, 22, ID_DUSER, WS_EX_CLIENTEDGE));
    mk("STATIC", "Description tag (%game, %details, %state):", 0, 12, 424, 300, 16, 0);
    mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, 12, 442, 340, 22, ID_DTAG, WS_EX_CLIENTEDGE);
    mk("BUTTON", "Save Discord", BS_PUSHBUTTON | WS_TABSTOP, 360, 440, 88, 26, ID_DSAVE);
    mk("STATIC", "Announcement for @game (start with : to emote):", 0, 12, 472, 330, 16, 0);
    mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, 12, 490, 436, 22, ID_DBCAST, WS_EX_CLIENTEDGE);
    mkw(L"STATIC", L"", SS_LEFT, 12, 518, 436, 32, ID_DSTATUS);
    SetDlgItemTextA(win_, ID_DTOKEN, discord_token_.empty() ? "" : kTokenMask);
    SetDlgItemTextA(win_, ID_DUSER, discord_user_.c_str());
    SetDlgItemTextA(win_, ID_DTAG, discord_fmt_.c_str());
    SetDlgItemTextA(win_, ID_DBCAST, discord_bcast_.c_str());
    SendDlgItemMessageA(win_, ID_DISCORD, BM_SETCHECK, discord_on_ ? BST_CHECKED : BST_UNCHECKED, 0);
    SendDlgItemMessageA(win_, discord_mode_ == 0 ? ID_DMODE_LOCAL : ID_DMODE_BOT, BM_SETCHECK, BST_CHECKED, 0);
    show_mode_controls();
    update_discord_label();
    SetDlgItemTextA(win_, ID_TAG, tag_fmt_.c_str());
    SetDlgItemTextA(win_, ID_BCAST, bcast_fmt_.c_str());
    const int mine = source_ == Source::Winamp ? ID_SRC_WINAMP : source_ == Source::Spicetify || source_ == Source::Spotify ? ID_SRC_SPICE : ID_SRC_MEDIA;
    for (int b : {ID_SRC_WINAMP, ID_SRC_SPICE, ID_SRC_MEDIA}) SendDlgItemMessageA(win_, b, BM_SETCHECK, b == mine ? BST_CHECKED : BST_UNCHECKED, 0);
    SendDlgItemMessageA(win_, ID_SPOTAPI, BM_SETCHECK, connect_art_ ? BST_CHECKED : BST_UNCHECKED, 0);
    sync_card_checks();
    update_now_label();
    ShowWindow(win_, SW_SHOW);
    SetForegroundWindow(win_);
  }
  void command(int id) {
    switch (id) {
      case ID_SRC_WINAMP: set_source(Source::Winamp); break;
      case ID_SRC_SPICE: set_source(Source::Spicetify); break;
      case ID_SRC_MEDIA: set_source(Source::AnyMedia); break;
      case ID_SPOTAPI: set_connect_art(SendDlgItemMessageA(win_, ID_SPOTAPI, BM_GETCHECK, 0, 0) == BST_CHECKED); break;
      case ID_SAVE: save_wording(); break;
      case ID_DISCORD: discord_on_ = SendDlgItemMessageA(win_, ID_DISCORD, BM_GETCHECK, 0, 0) == BST_CHECKED; save_settings(); restart_discord(); break;
      case ID_DSAVE: save_discord(); break;
      case ID_DMORE: open_extra(); break;
      case ID_DMODE_LOCAL: case ID_DMODE_BOT:
        discord_mode_ = id == ID_DMODE_BOT ? 1 : 0;
        save_settings();
        show_mode_controls();
        restart_discord();
        break;
      case ID_DRENSAVE: case ID_DRENRESET: case ID_DIGNORE: rename_detected(id); break;
      case ID_CUSTOMIZE: open_editor(); break;
      case ID_SHOWCARD: set_card_shown(SendDlgItemMessageA(win_, ID_SHOWCARD, BM_GETCHECK, 0, 0) == BST_CHECKED); break;
      case ID_PIN: set_pinned(SendDlgItemMessageA(win_, ID_PIN, BM_GETCHECK, 0, 0) == BST_CHECKED); break;
      case ID_README:
        MessageBoxA(win_,
                    "Spotify\n"
                    "In Spotify, make sure you have enabled the \"Show desktop overlay when using media keys\" option. There seems to be a bug in Spotify "
                    "that when this is disabled, spotify stops sending data to windows SMTC, which is what we scrape from.\n\n"
                    "Spotify (Connect API)\n"
                    "Needs Spicetify and the \"Connect API\" extension (github.com/tobfd/spicetify-connect-api): download spicetify-connect-api.js "
                    "into %appdata%\\spicetify\\Extensions, run  spicetify config extensions spicetify-connect-api.js  then  spicetify apply . "
                    "Amp listens on ws://127.0.0.1:9090 (this computer only), which is the extension's default address. It sends the title, artist, "
                    "album cover and play/pause state. To use another port, set spice_port= in data\\amp\\settings.ini and the same address in the "
                    "extension's settings (click your profile picture in Spotify). \"Use Connect API for Album Art\" takes the cover from Spotify; untick it to use "
                    "the picture from the Windows media controls instead. If the extension is not connected, Amp quietly reads Spotify from the "
                    "Windows media controls.\n\n"
                    "Discord game\n"
                    "Shows the game you are playing in your description, separately from the song. Two ways to find it. \"Detect it from the programs "
                    "running on this PC\" needs no setup: Amp downloads Discord's public list of game programs once (and again after a week), then "
                    "watches what is running, so it works even with Discord closed. If a game is named wrongly, type the right name under \"Show as\" "
                    "and press Set name; Reset puts the original back and Ignore hides that program. Your changes are remembered by the program's file "
                    "name (a process id changes every launch) in data\\amp\\game_names.txt. This way only %game is available. "
                    "The other way, \"Ask Discord through a bot\", reads your real Discord status including %details and %state. Discord does not let "
                    "a program read your own status directly, so Amp uses a bot that watches it: (1) at discord.com/developers/applications make a New Application, open Bot, "
                    "press Reset Token and copy the token; (2) on the same Bot page turn on \"Presence Intent\"; (3) under OAuth2 > URL Generator tick "
                    "\"bot\" (no permissions), open the link and add the bot to a server you are in (a private one with just you and the bot is fine); "
                    "(4) in Discord turn on Settings > Advanced > Developer Mode, right-click your name and Copy User ID; (5) in User Settings > Activity "
                    "Privacy keep \"Share your detected activities\" on. Paste the token and your user ID here, tick the box and press Save Discord. "
                    "The token is stored encrypted for your Windows account and is never logged. With the box ticked but no game running, nothing is shown. "
                    "%game is the game's name; %details and %state are the extra lines some games provide.\n\n"
                    "Careful what you broadcast\n"
                    "The module now reads many types of audio output, so take care not to broadcast anything sensitive. It will read from YouTube, "
                    "Reddit, and even Pornhub, along with many other things.",
                    "Amp - Read Me", MB_OK | MB_ICONINFORMATION);
        break;
      default: break;
    }
  }
  void extra_command(int id) {
    if (id == X_CLOSE) { DestroyWindow(extra_); return; }
    if (id != X_SAVE) return;
    const auto get = [&](int ctl) {
      char b[512] = {};
      GetDlgItemTextA(extra_, ctl, b, sizeof b);
      std::string v = b;
      while (!v.empty() && (v.back() == ' ' || v.back() == '\t')) v.pop_back();
      std::size_t a = 0;
      while (a < v.size() && (v[a] == ' ' || v[a] == '\t')) ++a;
      return v.substr(a);
    };
    rpc_on_ = SendDlgItemMessageA(extra_, X_RPC, BM_GETCHECK, 0, 0) == BST_CHECKED;
    wh_on_ = SendDlgItemMessageA(extra_, X_WH, BM_GETCHECK, 0, 0) == BST_CHECKED;
    rpc_app_ = get(X_APP);
    rpc_details_ = get(X_DET);
    rpc_state_ = get(X_STA);
    rpc_image_ = get(X_IMG);
    wh_channel_ = get(X_CH);
    save_settings();
    restart_rpc();
    restart_discord();
    update_extra_status();
  }
  void extra_closed() { extra_ = nullptr; }
  void window_closed() { win_ = nullptr; status_ = nullptr; local_ctls_.clear(); bot_ctls_.clear(); }

  // ---- the widget window: its own top-level window, independent of the settings box ---------------------
  void open_card() {
    if (card_ && IsWindow(card_)) return;
    HINSTANCE inst = instance();
    register_class(kCardClass, card_proc, inst);
    card_ = CreateWindowExA(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | (widget_.pinned ? WS_EX_TOPMOST : 0), kCardClass, "Amp widget", WS_POPUP,
                            widget_.win_x, widget_.win_y, widget_.width, widget_.height, nullptr, nullptr, inst, nullptr);
    if (!card_) { speak("Could not open the Amp widget window.", true); return; }
    keep_card_on_screen();
    ShowWindow(card_, SW_SHOWNOACTIVATE);
    apply_pin();
  }
  void set_card_shown(bool on) {
    widget_.shown = on;
    if (on && enabled_) open_card();
    if (!on && card_ && IsWindow(card_)) DestroyWindow(card_);
    save_widget();
    sync_card_checks();
  }
  void set_pinned(bool on) {
    widget_.pinned = on;
    apply_pin();
    save_widget();
    sync_card_checks();
  }
  void apply_pin() {
    if (card_ && IsWindow(card_))
      SetWindowPos(card_, widget_.pinned ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
  }
  void sync_card_checks() {
    if (!win_ || !IsWindow(win_)) return;
    SendDlgItemMessageA(win_, ID_SHOWCARD, BM_SETCHECK, widget_.shown ? BST_CHECKED : BST_UNCHECKED, 0);
    SendDlgItemMessageA(win_, ID_PIN, BM_SETCHECK, widget_.pinned ? BST_CHECKED : BST_UNCHECKED, 0);
  }
  void keep_card_on_screen() {  // a saved position can be off-screen after a monitor change
    RECT r{widget_.win_x, widget_.win_y, widget_.win_x + widget_.width, widget_.win_y + widget_.height};
    if (!MonitorFromRect(&r, MONITOR_DEFAULTTONULL)) SetWindowPos(card_, nullptr, 120, 120, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
  }
  void card_moved() {
    RECT r{};
    if (!card_ || !GetWindowRect(card_, &r)) return;
    widget_.win_x = r.left;
    widget_.win_y = r.top;
    save_widget();
  }
  void card_menu(int x, int y) {
    HMENU m = CreatePopupMenu();
    AppendMenuA(m, MF_STRING | (widget_.pinned ? MF_CHECKED : 0), M_PIN, "Keep on top");
    AppendMenuA(m, MF_STRING, M_CUSTOM, "Customize widget...");
    AppendMenuA(m, MF_STRING, M_SETTINGS, "Amp settings...");
    AppendMenuA(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuA(m, MF_STRING, M_CLOSE, "Close widget");
    SetForegroundWindow(card_);
    const int pick = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, x, y, 0, card_, nullptr);
    DestroyMenu(m);
    switch (pick) {
      case M_PIN: set_pinned(!widget_.pinned); break;
      case M_CUSTOM: open_editor(); break;
      case M_SETTINGS: open_window(); break;
      case M_CLOSE: set_card_shown(false); break;
      default: break;
    }
  }
  void card_closed() { card_ = nullptr; }
  bool card_over_close(int sx, int sy) {  // screen coordinates
    if (!card_) return false;
    const auto lay = amp::layout(widget_, true);
    if (!lay.has_close) return false;
    POINT p{sx, sy};
    ScreenToClient(card_, &p);
    return in_box(lay.close, p.x, p.y);
  }
  static bool in_box(const amp::Box& b, int x, int y) { return x >= b.x && y >= b.y && x < b.x + b.w && y < b.y + b.h; }
  void card_click(int cx, int cy) {
    const auto lay = amp::layout(widget_, true);
    if (lay.has_close && in_box(lay.close, cx, cy)) set_card_shown(false);
  }
  void paint_card_window(HWND h) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, widget_.width, widget_.height);
    HGDIOBJ old = SelectObject(mem, bmp);
    paint_card(mem);
    BitBlt(dc, 0, 0, widget_.width, widget_.height, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(h, &ps);
  }

  // ---- drawing the card ------------------------------------------------------------------------------
  /// Draws the card at its real size into `dc` at (0,0).
  void paint_card(HDC dc, bool edit = false) {
    const auto& w = widget_;
    RECT all{0, 0, w.width, w.height};
    HBRUSH bg = CreateSolidBrush(rgb_of(w.bg_color));
    FillRect(dc, &all, bg);
    DeleteObject(bg);
    if (bg_bitmap_) {  // cropped to the card, from the picture's top-left corner
      HDC src = CreateCompatibleDC(dc);
      HGDIOBJ old = SelectObject(src, bg_bitmap_);
      BitBlt(dc, 0, 0, w.width, w.height, src, 0, 0, SRCCOPY);
      SelectObject(src, old);
      DeleteDC(src);
    }
    const auto lay = amp::layout(w, true)  /* art space is kept even before a picture arrives, so the text never jumps */;
    if (lay.has_art && art_bitmap_) draw_art(dc, lay.art);
    else if (lay.has_art) {  // editor only: stand-in so the art can be placed before anything is playing
      HBRUSH ph = CreateSolidBrush(RGB(90, 90, 90));
      const RECT pr{lay.art.x, lay.art.y, lay.art.x + lay.art.w, lay.art.y + lay.art.h};
      FillRect(dc, &pr, ph);
      DeleteObject(ph);
    }
    const auto font = [&](const std::string& face, int px, bool bold) {
      return CreateFontA(-px, 0, 0, 0, bold ? FW_BOLD : FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                         CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, face.c_str());
    };
    const std::string title = session_.title.empty() ? "Nothing playing" : to_ansi(session_.title);
    const std::string artist = to_ansi(session_.artist);
    SetBkMode(dc, TRANSPARENT);
    const UINT flags = DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX | (lay.align == 1 ? DT_CENTER : lay.align == 2 ? DT_RIGHT : DT_LEFT);
    HFONT tf = font(w.title_font, w.title_size, w.title_bold), af = font(w.artist_font, w.artist_size, w.artist_bold);
    HGDIOBJ old = SelectObject(dc, tf);
    RECT tr{lay.title.x, lay.title.y, lay.title.x + lay.title.w, lay.title.y + lay.title.h};
    SetTextColor(dc, rgb_of(w.title_color));
    DrawTextA(dc, title.c_str(), -1, &tr, flags);
    if (!artist.empty()) {
      SelectObject(dc, af);
      RECT ar{lay.artist.x, lay.artist.y, lay.artist.x + lay.artist.w, lay.artist.y + lay.artist.h};
      SetTextColor(dc, rgb_of(w.artist_color));
      DrawTextA(dc, artist.c_str(), -1, &ar, flags);
    }
    SelectObject(dc, old);
    DeleteObject(tf);
    DeleteObject(af);
    if (lay.has_close) draw_close(dc, lay.close);
    if (edit) {  // outlines show what can be dragged; the small square on the art resizes it
      HPEN pen = CreatePen(PS_DOT, 1, RGB(0, 160, 255));
      HGDIOBJ op = SelectObject(dc, pen), ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
      for (const amp::Box* b : {&lay.title, &lay.artist}) Rectangle(dc, b->x, b->y, b->x + b->w, b->y + b->h);
      if (lay.has_art) {
        Rectangle(dc, lay.art.x, lay.art.y, lay.art.x + lay.art.w, lay.art.y + lay.art.h);
        const amp::Box hd = art_handle(lay);
        HBRUSH hb = CreateSolidBrush(RGB(0, 160, 255));
        const RECT hr{hd.x, hd.y, hd.x + hd.w, hd.y + hd.h};
        FillRect(dc, &hr, hb);
        DeleteObject(hb);
      }
      if (lay.has_close) Rectangle(dc, lay.close.x - 1, lay.close.y - 1, lay.close.x + lay.close.w + 1, lay.close.y + lay.close.h + 1);
      SelectObject(dc, ob);
      SelectObject(dc, op);
      DeleteObject(pen);
    }
  }
  static amp::Box art_handle(const amp::Layout& l) { return {l.art.x + l.art.w - 10, l.art.y + l.art.h - 10, 10, 10}; }
  void draw_close(HDC dc, const amp::Box& b) {
    if (close_bitmap_) {
      BITMAP bm{};
      if (GetObject(close_bitmap_, sizeof bm, &bm) && bm.bmWidth > 0 && bm.bmHeight > 0) {
        HDC src = CreateCompatibleDC(dc);
        HGDIOBJ old = SelectObject(src, close_bitmap_);
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, nullptr);
        StretchBlt(dc, b.x, b.y, b.w, b.h, src, 0, 0, bm.bmWidth, bm.bmHeight, SRCCOPY);
        SelectObject(src, old);
        DeleteDC(src);
        return;
      }
    }
    HBRUSH br = CreateSolidBrush(RGB(48, 48, 48));
    const RECT r{b.x, b.y, b.x + b.w, b.y + b.h};
    FillRect(dc, &r, br);
    DeleteObject(br);
    HPEN pen = CreatePen(PS_SOLID, 2, RGB(235, 235, 235));
    HGDIOBJ op = SelectObject(dc, pen);
    const int m = std::max(3, b.w / 4);
    MoveToEx(dc, b.x + m, b.y + m, nullptr); LineTo(dc, b.x + b.w - m, b.y + b.h - m);
    MoveToEx(dc, b.x + b.w - m, b.y + m, nullptr); LineTo(dc, b.x + m, b.y + b.h - m);
    SelectObject(dc, op);
    DeleteObject(pen);
  }
  void draw_art(HDC dc, const amp::Box& box) {
    BITMAP bm{};
    if (!GetObject(art_bitmap_, sizeof bm, &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0) return;
    const int side = std::min(bm.bmWidth, bm.bmHeight);  // centre-crop to a square
    HDC src = CreateCompatibleDC(dc);
    HGDIOBJ old = SelectObject(src, art_bitmap_);
    SetStretchBltMode(dc, HALFTONE);
    SetBrushOrgEx(dc, 0, 0, nullptr);
    StretchBlt(dc, box.x, box.y, box.w, box.h, src, (bm.bmWidth - side) / 2, (bm.bmHeight - side) / 2, side, side, SRCCOPY);
    SelectObject(src, old);
    DeleteDC(src);
  }
  /// Draws the card scaled to fit `box` (never enlarged).
  void paint_card_into(HDC dc, const RECT& box) {
    const int bw = box.right - box.left, bh = box.bottom - box.top;
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, widget_.width, widget_.height);
    HGDIOBJ old = SelectObject(mem, bmp);
    paint_card(mem, true);
    const double s = std::min(1.0, std::min(static_cast<double>(bw) / widget_.width, static_cast<double>(bh) / widget_.height));
    const int dw = static_cast<int>(widget_.width * s), dh = static_cast<int>(widget_.height * s);
    FillRect(dc, &box, reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1));
    SetStretchBltMode(dc, HALFTONE);
    pv_scale_ = s;
    pv_ox_ = box.left + (bw - dw) / 2;
    pv_oy_ = box.top + (bh - dh) / 2;
    StretchBlt(dc, box.left + (bw - dw) / 2, box.top + (bh - dh) / 2, dw, dh, mem, 0, 0, widget_.width, widget_.height, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
  }
  void redraw_cards() {
    if (card_ && IsWindow(card_)) InvalidateRect(card_, nullptr, FALSE);
    if (editor_ && IsWindow(editor_)) InvalidateRect(GetDlgItem(editor_, W_PREVIEW), nullptr, FALSE);
  }
  void paint_preview(const DRAWITEMSTRUCT* d) { paint_card_into(d->hDC, d->rcItem); }
  void update_now_label() {
    if (!win_ || !IsWindow(win_)) return;
    const std::string t = song_.empty() ? "Now playing: nothing" : "Now playing: " + to_ansi(song_);
    SetDlgItemTextA(win_, ID_NOW, t.c_str());
  }

  // ---- the pop-out editor for the widget graphics -------------------------------------------------------
  void open_editor() {
    if (editor_ && IsWindow(editor_)) { ShowWindow(editor_, SW_SHOW); SetForegroundWindow(editor_); return; }
    HINSTANCE inst = instance();
    register_class(kWidgetClass, widget_proc, inst);
    RECT want{0, 0, 520, 508};
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRect(&want, style, FALSE);
    editor_ = CreateWindowExA(WS_EX_TOOLWINDOW, kWidgetClass, "Amp - widget graphics", style, CW_USEDEFAULT, CW_USEDEFAULT,
                              want.right - want.left, want.bottom - want.top, nullptr, nullptr, inst, nullptr);
    if (editor_) furn::ui::skin(editor_, data_dir());
    if (!editor_) return;
    const auto mk = [&](const char* cls, const char* t, DWORD st, int x, int y, int w, int h, int id, DWORD ex = 0) {
      HWND c = CreateWindowExA(ex, cls, t, WS_CHILD | WS_VISIBLE | st, x, y, w, h, editor_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), inst, nullptr);
      SendMessageA(c, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
      return c;
    };
    mk("STATIC", "Preview - drag the text, album art (corner square resizes it) and close button into place. Ctrl+drag moves the artist line alone.", 0, 12, 8, 496, 16, 0);
    mk("STATIC", "", SS_OWNERDRAW, 12, 28, 496, 150, W_PREVIEW);
    mk("BUTTON", "Title font...", BS_PUSHBUTTON, 12, 190, 120, 26, W_TFONT);
    mk("BUTTON", "Artist font...", BS_PUSHBUTTON, 12, 222, 120, 26, W_AFONT);
    mk("BUTTON", "Title colour...", BS_PUSHBUTTON, 140, 190, 120, 26, W_TCOLOR);
    mk("BUTTON", "Artist colour...", BS_PUSHBUTTON, 140, 222, 120, 26, W_ACOLOR);
    mk("BUTTON", "Background colour...", BS_PUSHBUTTON, 268, 190, 140, 26, W_BGCOLOR);
    mk("BUTTON", "Background picture...", BS_PUSHBUTTON, 268, 222, 140, 26, W_BGIMAGE);
    mk("BUTTON", "No picture", BS_PUSHBUTTON, 416, 222, 92, 26, W_NOIMAGE);
    mk("BUTTON", "Vertical layout (art on top, text under it)", BS_AUTOCHECKBOX, 12, 260, 270, 20, W_VERTICAL);
    mk("STATIC", "Card width", 0, 290, 262, 64, 16, 0);
    mk("EDIT", "", ES_NUMBER | ES_AUTOHSCROLL, 356, 258, 52, 22, W_WIDTH, WS_EX_CLIENTEDGE);
    mk("STATIC", "height", 0, 414, 262, 40, 16, 0);
    mk("EDIT", "", ES_NUMBER | ES_AUTOHSCROLL, 456, 258, 52, 22, W_HEIGHT, WS_EX_CLIENTEDGE);
    mk("STATIC", "Text align", 0, 12, 296, 60, 16, 0);
    HWND combo = mk("COMBOBOX", "", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, 76, 292, 90, 100, W_ALIGN);
    for (const char* a : {"Left", "Centre", "Right"}) SendMessageA(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(a));
    mk("STATIC", "Text X", 0, 190, 296, 40, 16, 0);
    mk("EDIT", "", ES_AUTOHSCROLL, 232, 292, 52, 22, W_TEXTX, WS_EX_CLIENTEDGE);
    mk("STATIC", "Text Y", 0, 300, 296, 40, 16, 0);
    mk("EDIT", "", ES_AUTOHSCROLL, 342, 292, 52, 22, W_TEXTY, WS_EX_CLIENTEDGE);
    mk("STATIC", "(moves the text; negative = left / up)", 0, 400, 290, 112, 30, 0);
    mk("BUTTON", "Show album art", BS_AUTOCHECKBOX, 12, 330, 130, 20, W_ART);
    mk("BUTTON", "Art on the right", BS_AUTOCHECKBOX, 150, 330, 130, 20, W_ARTRIGHT);
    mk("STATIC", "Art size (0 = fit)", 0, 290, 334, 100, 16, 0);
    mk("EDIT", "", ES_NUMBER | ES_AUTOHSCROLL, 392, 330, 52, 22, W_ARTSIZE, WS_EX_CLIENTEDGE);
    mk("BUTTON", "Show close button", BS_AUTOCHECKBOX, 12, 366, 130, 20, W_CLOSEBTN);
    mk("BUTTON", "Button picture...", BS_PUSHBUTTON, 150, 362, 112, 26, W_CLOSEIMG);
    mk("BUTTON", "Default X", BS_PUSHBUTTON, 268, 362, 80, 26, W_CLOSEDEF);
    mk("STATIC", "Size", 0, 360, 367, 30, 16, 0);
    mk("EDIT", "", ES_NUMBER | ES_AUTOHSCROLL, 392, 363, 52, 22, W_CLOSESIZE, WS_EX_CLIENTEDGE);
    mk("BUTTON", "Apply sizes and offsets", BS_PUSHBUTTON, 12, 404, 160, 28, W_APPLY);
    mk("BUTTON", "Reset positions", BS_PUSHBUTTON, 180, 404, 120, 28, W_RESETPOS);
    mk("BUTTON", "Reset to defaults", BS_PUSHBUTTON, 308, 404, 100, 28, W_RESET);
    mk("BUTTON", "Close", BS_DEFPUSHBUTTON, 416, 404, 92, 28, W_CLOSE);
    mk("STATIC", "Title, artist and album art come from the song that is playing now. The widget window itself is dragged with the mouse; right-click it for more.", 0, 12, 442, 496, 28, 0);
    fill_editor();
    ShowWindow(editor_, SW_SHOW);
  }
  void fill_editor() {
    if (!editor_) return;
    SendDlgItemMessageA(editor_, W_VERTICAL, BM_SETCHECK, widget_.vertical ? BST_CHECKED : BST_UNCHECKED, 0);
    SendDlgItemMessageA(editor_, W_ART, BM_SETCHECK, widget_.show_art ? BST_CHECKED : BST_UNCHECKED, 0);
    SendDlgItemMessageA(editor_, W_ARTRIGHT, BM_SETCHECK, widget_.art_right ? BST_CHECKED : BST_UNCHECKED, 0);
    SendDlgItemMessageA(editor_, W_ALIGN, CB_SETCURSEL, static_cast<WPARAM>(widget_.align), 0);
    SetDlgItemInt(editor_, W_WIDTH, static_cast<UINT>(widget_.width), FALSE);
    SetDlgItemInt(editor_, W_HEIGHT, static_cast<UINT>(widget_.height), FALSE);
    SetDlgItemInt(editor_, W_TEXTX, static_cast<UINT>(widget_.text_x), TRUE);
    SetDlgItemInt(editor_, W_TEXTY, static_cast<UINT>(widget_.text_y), TRUE);
    SetDlgItemInt(editor_, W_ARTSIZE, static_cast<UINT>(widget_.art_size), FALSE);
    SendDlgItemMessageA(editor_, W_CLOSEBTN, BM_SETCHECK, widget_.close_show ? BST_CHECKED : BST_UNCHECKED, 0);
    SetDlgItemInt(editor_, W_CLOSESIZE, static_cast<UINT>(widget_.close_size), FALSE);
  }
  void editor_command(int id, int notify) {
    auto& w = widget_;
    const auto pick_font = [&](std::string& face, int& size, bool& bold) {
      LOGFONTA lf{};
      std::snprintf(lf.lfFaceName, sizeof lf.lfFaceName, "%s", face.c_str());
      lf.lfHeight = -size;
      lf.lfWeight = bold ? FW_BOLD : FW_NORMAL;
      CHOOSEFONTA cf{};
      cf.lStructSize = sizeof cf;
      cf.hwndOwner = editor_;
      cf.lpLogFont = &lf;
      cf.Flags = CF_SCREENFONTS | CF_INITTOLOGFONTSTRUCT | CF_NOSCRIPTSEL;
      if (!ChooseFontA(&cf)) return false;
      face = lf.lfFaceName;
      size = std::abs(lf.lfHeight);
      bold = lf.lfWeight >= FW_BOLD;
      return true;
    };
    const auto pick_color = [&](unsigned& c) {
      static COLORREF custom[16];
      CHOOSECOLORA cc{};
      cc.lStructSize = sizeof cc;
      cc.hwndOwner = editor_;
      cc.rgbResult = rgb_of(c);
      cc.lpCustColors = custom;
      cc.Flags = CC_RGBINIT | CC_FULLOPEN;
      if (!ChooseColorA(&cc)) return false;
      c = pack_of(cc.rgbResult);
      return true;
    };
    const auto checked = [&](int ctl) { return SendDlgItemMessageA(editor_, ctl, BM_GETCHECK, 0, 0) == BST_CHECKED; };
    bool changed = true;
    if (id == W_ALIGN) {
      if (notify != CBN_SELCHANGE) return;
      w.align = static_cast<int>(SendDlgItemMessageA(editor_, W_ALIGN, CB_GETCURSEL, 0, 0));
    } else {
      if (notify != BN_CLICKED) return;
      switch (id) {
        case W_TFONT: changed = pick_font(w.title_font, w.title_size, w.title_bold); break;
        case W_AFONT: changed = pick_font(w.artist_font, w.artist_size, w.artist_bold); break;
        case W_TCOLOR: changed = pick_color(w.title_color); break;
        case W_ACOLOR: changed = pick_color(w.artist_color); break;
        case W_BGCOLOR: changed = pick_color(w.bg_color); break;
        case W_BGIMAGE: {
          char file[MAX_PATH] = {};
          OPENFILENAMEA ofn{};
          ofn.lStructSize = sizeof ofn;
          ofn.hwndOwner = editor_;
          ofn.lpstrFilter = "Pictures (png, jpg, bmp, gif)\0*.png;*.jpg;*.jpeg;*.bmp;*.gif\0All files\0*.*\0";
          ofn.lpstrFile = file;
          ofn.nMaxFile = sizeof file;
          ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
          if (GetOpenFileNameA(&ofn)) {
            const int n = MultiByteToWideChar(CP_ACP, 0, file, -1, nullptr, 0);
            std::wstring wide(static_cast<std::size_t>(n > 0 ? n - 1 : 0), L'\0');
            MultiByteToWideChar(CP_ACP, 0, file, -1, wide.data(), n);
            w.bg_image = adopt_picture(wide);
          } else {
            changed = false;
          }
          break;
        }
        case W_NOIMAGE: w.bg_image.clear(); break;
        case W_VERTICAL:
          w.vertical = checked(W_VERTICAL);
          w.align = w.vertical ? 1 : 0;  // stacked layouts read best centred; the Text align box can change it
          break;
        case W_ART: w.show_art = checked(W_ART); break;
        case W_ARTRIGHT: w.art_right = checked(W_ARTRIGHT); break;
        case W_CLOSEBTN: w.close_show = checked(W_CLOSEBTN); break;
        case W_CLOSEDEF: w.close_image.clear(); break;
        case W_CLOSEIMG: {
          char file[MAX_PATH] = {};
          OPENFILENAMEA ofn{};
          ofn.lStructSize = sizeof ofn;
          ofn.hwndOwner = editor_;
          ofn.lpstrFilter = "Pictures (png, jpg, bmp, gif)\0*.png;*.jpg;*.jpeg;*.bmp;*.gif\0All files\0*.*\0";
          ofn.lpstrFile = file;
          ofn.nMaxFile = sizeof file;
          ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
          if (GetOpenFileNameA(&ofn)) {
            const int n = MultiByteToWideChar(CP_ACP, 0, file, -1, nullptr, 0);
            std::wstring wide(static_cast<std::size_t>(n > 0 ? n - 1 : 0), L'\0');
            MultiByteToWideChar(CP_ACP, 0, file, -1, wide.data(), n);
            w.close_image = adopt_picture(wide);
          } else {
            changed = false;
          }
          break;
        }
        case W_RESETPOS:
          w.text_x = w.text_y = w.artist_x = w.artist_y = w.art_x = w.art_y = 0;
          w.art_size = 0;
          w.close_x = w.close_y = -1;
          break;
        case W_APPLY: {
          BOOL ok = FALSE;
          const auto num = [&](int ctl, bool sign, int keep) {
            const int v = static_cast<int>(GetDlgItemInt(editor_, ctl, &ok, sign ? TRUE : FALSE));
            return ok ? v : keep;
          };
          w.width = num(W_WIDTH, false, w.width);
          w.height = num(W_HEIGHT, false, w.height);
          w.text_x = num(W_TEXTX, true, w.text_x);
          w.text_y = num(W_TEXTY, true, w.text_y);
          w.art_size = num(W_ARTSIZE, false, w.art_size);
          w.close_size = num(W_CLOSESIZE, false, w.close_size);
          break;
        }
        case W_RESET: {
          const bool pinned = w.pinned, shown = w.shown;
          const int x = w.win_x, y = w.win_y;
          w = amp::Widget{};
          w.pinned = pinned; w.shown = shown; w.win_x = x; w.win_y = y;
          break;
        }
        case W_CLOSE: DestroyWindow(editor_); return;
        default: changed = false; break;
      }
    }
    if (!changed) return;
    amp::normalize(w);
    reload_background();
    reload_close_image();
    if (card_ && IsWindow(card_)) SetWindowPos(card_, nullptr, 0, 0, w.width, w.height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    save_widget();
    fill_editor();
    redraw_cards();
  }
  // Dragging in the preview. `kind`: 0 down, 1 move, 2 up; x,y are editor-window client coordinates.
  void editor_mouse(int kind, int x, int y, bool ctrl) {
    if (!editor_) return;
    HWND pv = GetDlgItem(editor_, W_PREVIEW);
    POINT p{x, y};
    ClientToScreen(editor_, &p);
    ScreenToClient(pv, &p);
    const double s = pv_scale_ > 0 ? pv_scale_ : 1.0;
    const int cx = static_cast<int>((p.x - pv_ox_) / s), cy = static_cast<int>((p.y - pv_oy_) / s);
    if (kind == 0) {
      const auto lay = amp::layout(widget_, true);
      int what = 0;
      if (lay.has_close && in_box(lay.close, cx, cy)) what = 5;
      else if (lay.has_art && in_box(art_handle(lay), cx, cy)) what = 4;
      else if (lay.has_art && in_box(lay.art, cx, cy)) what = 1;
      else if (ctrl && in_box(lay.artist, cx, cy)) what = 3;
      else if (in_box(lay.title, cx, cy) || in_box(lay.artist, cx, cy)) what = 2;
      if (!what) return;
      drag_ = what;
      drag_cx_ = cx;
      drag_cy_ = cy;
      drag_w_ = widget_;
      drag_l_ = lay;
      SetCapture(editor_);
    } else if (kind == 1 && drag_) {
      const int dx = cx - drag_cx_, dy = cy - drag_cy_;
      auto& w = widget_;
      switch (drag_) {
        case 1: w.art_x = drag_w_.art_x + dx; w.art_y = drag_w_.art_y + dy; break;
        case 2: w.text_x = drag_w_.text_x + dx; w.text_y = drag_w_.text_y + dy; break;
        case 3: w.artist_x = drag_w_.artist_x + dx; w.artist_y = drag_w_.artist_y + dy; break;
        case 4: w.art_size = std::max(16, drag_l_.art.w + (dx + dy) / 2); break;
        case 5: w.close_x = std::max(0, drag_l_.close.x + dx); w.close_y = std::max(0, drag_l_.close.y + dy); break;
        default: break;
      }
      amp::normalize(w);
      redraw_cards();
    } else if (kind == 2 && drag_) {
      drag_ = 0;
      ReleaseCapture();
      save_widget();
      fill_editor();
      redraw_cards();
    }
  }
  void editor_closed() { editor_ = nullptr; drag_ = 0; }

 private:
  static const char* src_name(Source s) {
    return s == Source::Winamp ? "winamp" : s == Source::Spotify ? "spotify" : s == Source::Spicetify ? "spicetify" : "media";
  }
  static HINSTANCE instance() {
    HINSTANCE inst = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(&wnd_proc), &inst);
    return inst;
  }
  static void register_class(const char* cls, WNDPROC proc, HINSTANCE inst) {
    WNDCLASSA wc{};
    wc.lpfnWndProc = proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = cls == kCardClass ? nullptr : reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = cls;
    RegisterClassA(&wc);  // fails harmlessly when it already exists
  }
  // Widget pictures live in <Furnarchy>\skin\widget\: a picture the user chooses is copied there and the settings keep the
  // short relative path, so the widget keeps working if the original is moved or deleted (or Furnarchy's folder is moved).
  fs::path widget_pictures_dir() const { return fs::path(data_dir()).parent_path() / "skin" / "widget"; }
  fs::path resolve_picture(const std::string& stored) const {
    fs::path p = fs::path(widen_utf8(stored));
    return p.is_relative() ? fs::path(data_dir()).parent_path() / p : p;
  }
  std::string adopt_picture(const std::wstring& source) {
    std::error_code ec;
    const fs::path src(source), dir = widget_pictures_dir();
    fs::create_directories(dir, ec);
    fs::path target = dir / src.filename();
    const bool same = fs::equivalent(src, target, ec);
    if (!same) {
      // Same name but a different picture: keep both ("name (2).png").
      for (int n = 2; fs::exists(target, ec) && fs::file_size(target, ec) != fs::file_size(src, ec); ++n)
        target = dir / (src.stem().wstring() + L" (" + std::to_wstring(n) + L")" + src.extension().wstring());
      if (!fs::exists(target, ec)) fs::copy_file(src, target, ec);
      if (ec) return to_utf8(source);  // could not copy: fall back to the original location
    }
    return to_utf8((fs::path("skin") / "widget" / target.filename()).wstring());
  }
  /// Older settings point at pictures elsewhere on disk; bring them into skin\widget too.
  void adopt_stored_pictures() {
    std::error_code ec;
    for (std::string* f : {&widget_.bg_image, &widget_.close_image}) {
      if (f->empty()) continue;
      const fs::path p(widen_utf8(*f));
      if (p.is_absolute() && fs::exists(p, ec)) *f = adopt_picture(p.wstring());
    }
  }
  void reload_close_image() {
    if (close_bitmap_) { DeleteObject(close_bitmap_); close_bitmap_ = nullptr; }
    if (widget_.close_image.empty()) return;
    close_bitmap_ = gdip().load(resolve_picture(widget_.close_image).wstring());
  }
  void reload_background() {
    if (bg_bitmap_) { DeleteObject(bg_bitmap_); bg_bitmap_ = nullptr; }
    if (widget_.bg_image.empty()) return;
    bg_bitmap_ = gdip().load(resolve_picture(widget_.bg_image).wstring());
  }
  /// `field` is "path|stamp" as printed by the reader script (the stamp only tells us the picture changed).
  bool load_art(const std::wstring& field) {
    if (art_bitmap_) { DeleteObject(art_bitmap_); art_bitmap_ = nullptr; }
    if (field.empty() || source_ == Source::Winamp) return false;
    art_bitmap_ = gdip().load(field.substr(0, field.find(L'|')));
    return art_bitmap_ != nullptr;
  }
  void save_widget() {
    std::error_code ec;
    fs::create_directories(dir_, ec);
    std::ofstream f(dir_ / "widget.ini", std::ios::binary | std::ios::trunc);
    f << amp::serialize(widget_);
  }
  void set_status(const std::string& s) { if (status_) SetWindowTextA(status_, s.c_str()); }
  void set_source(Source s) {
    source_ = s;
    save_settings();
    song_.clear();
    song_url_.clear();
    session_ = {};
    load_art(L"");
    cooldown_ = 0;
    sync_reader();
    tag();
    set_status(s == Source::Winamp ? "Reading the Winamp window title." : s == Source::Spicetify ? "Spicetify source: see the Read Me for setup." : "Reading the Windows media controls.");
    update_now_label();
    redraw_cards();
  }
  void save_wording() {
    char a[512] = {}, b[512] = {};
    GetDlgItemTextA(win_, ID_TAG, a, sizeof a);
    GetDlgItemTextA(win_, ID_BCAST, b, sizeof b);
    tag_fmt_ = a;
    bcast_fmt_ = b;
    std::error_code ec;
    fs::create_directories(dir_, ec);
    std::ofstream f(dir_ / "strings.txt", std::ios::trunc);
    f << tag_fmt_ << "\n" << bcast_fmt_ << "\n";
    apply_strip();
    tag();
    set_status("Wording saved.");
  }
  void apply_strip() {
    const auto [pre, post] = amp::split_format(tag_fmt_);
    desctag_strip(tag_id_, pre, post);
  }
  // ---- Discord game ------------------------------------------------------------------------------------------
  void save_settings() {
    std::error_code ec;
    fs::create_directories(dir_, ec);
    std::ofstream f(dir_ / "settings.ini", std::ios::trunc);
    f << "source=" << src_name(source_) << "\nconnect_art=" << (connect_art_ ? 1 : 0) << "\nspice_port=" << spice_port_ << "\n";
    f << "discord=" << (discord_on_ ? 1 : 0) << "\ndiscord_mode=" << (discord_mode_ == 1 ? "bot" : "local") << "\ndiscord_user=" << discord_user_ << "\ndiscord_fmt=" << discord_fmt_ << "\ndiscord_bcast=" << discord_bcast_ << "\n";
    if (!discord_token_.empty()) f << "discord_token=" << protect_hex(discord_token_) << "\n";
    f << "rpc=" << (rpc_on_ ? 1 : 0) << "\nrpc_app=" << rpc_app_ << "\nrpc_details=" << rpc_details_ << "\nrpc_state=" << rpc_state_ << "\nrpc_image=" << rpc_image_
      << "\nwh=" << (wh_on_ ? 1 : 0) << "\nwh_channel=" << wh_channel_ << "\n";
  }
  void apply_dstrip() {
    const auto [pre, post] = amp::discord::split_format(discord_fmt_);
    if (!pre.empty() || !post.empty()) desctag_strip(dtag_id_, pre, post);
  }
  void discord_tag() {
    const std::string text = amp::discord::tag_text(discord_fmt_, discord_on_ ? game_ : amp::discord::Game{});
    desctag_set(dtag_id_, text.c_str());
  }
  void update_discord_label() {
    if (!win_ || !IsWindow(win_)) return;
    std::wstring t = dstatus_;
    if (discord_on_ && game_.playing()) t += (t.empty() ? L"" : L"\n") + std::wstring(L"Playing: ") + game_.name;
    SetDlgItemTextW(win_, ID_DSTATUS, t.c_str());
  }
  void restart_discord() {
    gw_.stop();
    game_ = {};
    local_key_.clear();
    dstatus_.clear();
    scan_cd_ = 0;
    rest_.stop();
    const bool presence = enabled_ && discord_on_ && discord_mode_ == 1;
    const bool relay = enabled_ && wh_on_;
    if (presence || relay) {
      if (amp::discord::Gateway::credentials_ok(discord_token_, discord_user_)) {
        amp::discord::Options o;
        o.presence = presence;
        o.messages = relay;
        o.channel = wh_channel_;
        gw_.start(discord_token_, discord_user_, o);
        if (relay) rest_.start(discord_token_, discord_user_, wh_channel_);
      } else {
        dstatus_ = L"Enter the bot token and your numeric user ID, then press Save Discord.";
      }
    }
    if (enabled_ && discord_on_ && discord_mode_ == 0) ensure_detect_list();
    discord_tag();
    update_discord_label();
    update_detect_label();
  }
  void show_mode_controls() {
    for (HWND h : local_ctls_) if (h && IsWindow(h)) ShowWindow(h, discord_mode_ == 0 ? SW_SHOW : SW_HIDE);
    for (HWND h : bot_ctls_) if (h && IsWindow(h)) ShowWindow(h, discord_mode_ == 1 ? SW_SHOW : SW_HIDE);
  }
  // ---- local detection: the list of games, the process scan, and the name memory --------------------------------
  void ensure_detect_list() {
    if (!detect_.empty() || detect_job_) { if (!detect_.empty()) dstatus_ = detect_ready_text(); return; }
    std::error_code ec;
    fs::create_directories(dir_, ec);
    auto job = std::make_shared<DetectLoad>();
    job->json_file = dir_ / "detectable.json";
    job->text_file = dir_ / "detectable_index.txt";
    detect_job_ = job;
    dstatus_ = L"Loading the list of games...";
    detect_th_ = std::thread([job] { run_detect_load(job); });
  }
  std::wstring detect_ready_text() const { return L"Watching running programs (" + std::to_wstring(detect_.count) + L" known game programs)."; }
  void stop_detect_thread() {
    if (!detect_th_.joinable()) { detect_job_.reset(); return; }
    for (int i = 0; i < 20 && detect_job_ && detect_job_->state != 2; ++i) Sleep(50);
    if (detect_job_ && detect_job_->state != 2) {
      HMODULE self = nullptr;
      GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCSTR>(&kReaderScript), &self);
      detect_th_.detach();
    } else {
      detect_th_.join();
    }
    detect_job_.reset();
  }
  void scan_local(unsigned dt) {
    if (detect_job_ && detect_job_->state == 2) {
      detect_th_.join();
      detect_ = std::move(detect_job_->index);
      detect_job_.reset();
      dstatus_ = detect_.empty() ? L"Could not download Discord's list of games. Check your connection; Amp will try again when you toggle this setting."
                                 : detect_ready_text();
      scan_cd_ = 0;
      update_discord_label();
    }
    if (!(discord_on_ && discord_mode_ == 0) || detect_.empty()) return;
    if (scan_cd_ > dt) { scan_cd_ -= dt; return; }
    scan_cd_ = 4000;
    struct Cand { std::string name, key; bool ignored = false, fg = false; unsigned long long start = 0; };
    std::vector<Cand> cands;
    DWORD fg_pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &fg_pid);
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof pe;
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
      const std::string base = amp::discord::norm_path(to_utf8(pe.szExeFile));
      if (!detect_.by_base.count(base)) continue;
      HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
      if (!h) continue;
      wchar_t path[MAX_PATH * 2];
      DWORD len = static_cast<DWORD>(std::size(path));
      std::optional<amp::discord::Match> m;
      if (QueryFullProcessImageNameW(h, 0, path, &len)) m = amp::discord::match_process(detect_, to_utf8(std::wstring(path, len)));
      FILETIME created{}, x1{}, x2{}, x3{};
      GetProcessTimes(h, &created, &x1, &x2, &x3);
      CloseHandle(h);
      if (!m) continue;
      Cand c;
      c.name = m->name;
      c.key = m->key;
      c.ignored = names_.has(c.key) && names_.names.at(c.key).empty();
      c.fg = pe.th32ProcessID == fg_pid;
      c.start = (static_cast<unsigned long long>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
      cands.push_back(std::move(c));
    }
    CloseHandle(snap);
    // Prefer a program that is not ignored, then the one in front, then the one started last.
    const Cand* best = nullptr;
    for (const Cand& c : cands) {
      if (!best || (best->ignored && !c.ignored) || (best->ignored == c.ignored && ((c.fg && !best->fg) || (c.fg == best->fg && c.start > best->start)))) best = &c;
    }
    amp::discord::Game g;
    std::string key;
    std::wstring detected, shown;
    bool ignored = false;
    if (best) {
      key = best->key;
      ignored = best->ignored;
      detected = widen_utf8(best->name);
      shown = detected;
      if (names_.has(key) && !names_.names.at(key).empty()) shown = widen_utf8(names_.names.at(key));
      if (!ignored) g.name = shown;
    }
    if (key != local_key_ || detected != local_detected_ || shown != local_shown_ || ignored != local_ignored_) {
      const bool new_program = key != local_key_;
      local_key_ = key;
      local_detected_ = detected;
      local_shown_ = shown;
      local_ignored_ = ignored;
      if (new_program && win_ && IsWindow(win_)) SetDlgItemTextW(win_, ID_DRENAME, shown.c_str());
      update_detect_label();
    }
    if (!(g == game_)) { game_ = g; discord_tag(); update_discord_label(); }
  }
  void update_detect_label() {
    if (!win_ || !IsWindow(win_)) return;
    std::wstring t;
    if (local_key_.empty()) t = L"Detected: no game running";
    else if (local_ignored_) t = L"Ignoring " + widen_utf8(local_key_) + L" (press Reset to show it again)";
    else {
      t = L"Detected: " + local_shown_ + L"  (" + widen_utf8(local_key_) + L")";
      if (local_shown_ != local_detected_) t += L"  - renamed from " + local_detected_;
    }
    SetDlgItemTextW(win_, ID_DDETECT, t.c_str());
  }
  void save_names() {
    std::error_code ec;
    fs::create_directories(dir_, ec);
    std::ofstream f(dir_ / "game_names.txt", std::ios::binary | std::ios::trunc);
    f << names_.text();
  }
  /// Set name / Reset / Ignore for the program that is currently detected. Remembered by its file name (a process id changes with
  /// every launch, the file name does not).
  void rename_detected(int id) {
    if (local_key_.empty()) { set_status("No game detected right now."); return; }
    if (id == ID_DRENSAVE) {
      wchar_t buf[256] = {};
      GetDlgItemTextW(win_, ID_DRENAME, buf, 256);
      std::string name = to_utf8(buf);
      while (!name.empty() && (name.back() == ' ' || name.back() == '\t')) name.pop_back();
      std::size_t a = 0;
      while (a < name.size() && (name[a] == ' ' || name[a] == '\t')) ++a;
      name = name.substr(a);
      if (name.empty()) { set_status("Type the name to show, or use Ignore to hide this program."); return; }
      names_.names[local_key_] = name;
    } else if (id == ID_DRENRESET) {
      names_.names.erase(local_key_);
    } else {
      names_.names[local_key_] = "";
    }
    save_names();
    const std::string key = local_key_;
    scan_cd_ = 0;
    local_key_.clear();  // forces the label and the edit box to refresh on the next scan
    scan_local(0);
    set_status(id == ID_DRENSAVE ? "Name saved for " + key + "." : id == ID_DRENRESET ? "Name reset for " + key + "." : key + " is ignored.");
  }
  // True once the game has finished logging in. Asked of the host directly: the login event is missed when Amp is switched on after it.
  bool online() {
    if (connection_level() < FURN_CONN_MOTD_END && player_name().empty()) return false;
    if (session_start_ == 0) session_start_ = static_cast<std::int64_t>(std::time(nullptr));
    return true;
  }
  // ---- Rich Presence ---------------------------------------------------------------------------------------------
  static std::string utf8_of(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string o(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), o.data(), n, nullptr, nullptr);
    return o;
  }
  void rpc_report() {
    const std::string st = utf8_of(rpc_.status());
    explain(std::string("Rich Presence: ") + (rpc_on_ ? "on" : "off") + ", Amp " + (enabled_ ? "enabled" : "<b>not enabled</b>") + ", application ID " +
            (amp::discord::app_id_ok(rpc_app_) ? "looks valid" : "<b>missing or not valid</b>") + ", worker " + (rpc_.running() ? "running" : "stopped") + ".");
    explain("Game state: connection level " + std::to_string(connection_level()) + " (needs 64 or more), so presence is " + (online() ? "shown" : "<b>cleared</b>") + ".");
    explain("Status: " + furn::text::escape_markup(st.empty() ? "(none)" : st));
    explain("Window title: \"" + furn::text::escape_markup(client_title()) + "\"");
    {
      std::lock_guard<std::mutex> l(br_m_);
      for (const auto& c : chat_dream_) explain("Chat line: " + furn::text::escape_markup(c));
      if (chat_dream_.empty()) explain("Chat line: (no chat line mentioning a dream has been seen since Amp started)");
    }
    explain("Dream: \"" + furn::text::escape_markup(dream_) + "\" - lines seen " + std::to_string(inbound_seen_) + ", ]q lines " + std::to_string(q_seen_) +
            ", last ]q: " + furn::text::escape_markup(q_last_.empty() ? "(none)" : q_last_));
    explain(furn::text::escape_markup(rpc_.diag()));
    explain("Line 1: " + furn::text::escape_markup(amp::discord::expand_presence(rpc_details_, {chatlog::to_utf8(dream_), chatlog::to_utf8(player_name()), utf8_of(song_), {}, {}})) +
            " | line 2: " + furn::text::escape_markup(amp::discord::expand_presence(rpc_state_, {chatlog::to_utf8(dream_), chatlog::to_utf8(player_name()), utf8_of(song_), {}, {}})));
    explain("If Discord is running but nothing shows: Discord Settings > Activity Privacy must have \"Share my activity\" on, and a status shown for this app.");
  }
  // The caption of Furcadia's top-level window, as UTF-8.
  std::string client_title() const {
    HWND top = nullptr;
    if (HWND w = static_cast<HWND>(client_window())) top = GetAncestor(w, GA_ROOT);
    if (!top) return {};
    wchar_t b[256] = {};
    const int n = GetWindowTextW(top, b, 255);
    return utf8_of(std::wstring(b, static_cast<std::size_t>(n > 0 ? n : 0)));
  }
  void restart_rpc() {
    rpc_.stop();
    last_presence_.clear();
    last_rpc_status_.clear();
    if (enabled_ && rpc_on_ && !amp::discord::app_id_ok(rpc_app_)) speak("Rich Presence: enter your Discord Application ID in Amp > Presence + whispers.", true);
    if (enabled_ && rpc_on_) { rpc_.start(rpc_app_); presence_dirty_ = true; presence_cd_ = 0; }
    update_extra_status();
  }
  void update_presence(unsigned dt) {
    if (extra_ && IsWindow(extra_)) { status_cd_ = status_cd_ > dt ? status_cd_ - dt : 0; if (!status_cd_) { status_cd_ = 1000; update_extra_status(); } }
    if (!enabled_ || !rpc_on_) return;
    if (rpc_.running()) {  // tell the player (once per change) what Rich Presence is doing, so a problem is never silent
      const std::string st = utf8_of(rpc_.status());
      if (st != last_rpc_status_) {
        last_rpc_status_ = st;
        if (!st.empty()) speak("Rich Presence: " + furn::text::escape_markup(st));
      }
    }
    if (!rpc_.running()) return;
    if (presence_cd_ > dt) { presence_cd_ -= dt; return; }
    presence_cd_ = 1000;
    const bool active = online();
    if (!active) session_start_ = 0;
    amp::discord::PresenceInfo p;
    p.dream = dream_.empty() ? std::string("a dream") : chatlog::to_utf8(dream_);  // the name is not always known
    p.character = chatlog::to_utf8(player_name());
    p.song = utf8_of(song_);
    p.game = game_.playing() ? utf8_of(game_.name) : std::string();
    p.title = client_title();
    amp::discord::Activity a;
    a.details = amp::discord::expand_presence(rpc_details_, p);
    a.state = amp::discord::expand_presence(rpc_state_, p);
    a.large_image = rpc_image_;
    a.large_text = "Furcadia";
    a.start = session_start_;
    const std::string key = (active ? "1|" : "0|") + a.details + "|" + a.state + "|" + a.large_image + "|" + std::to_string(a.start);
    if (key == last_presence_ && !presence_dirty_) return;
    presence_dirty_ = false;
    last_presence_ = key;
    rpc_.set(a, active);
  }

  // ---- two-way whispers ------------------------------------------------------------------------------------------
  void relay_whisper(const std::string& who, const std::string& text) {
    amp::discord::remember_contact(contacts_, who);
    rest_.post(amp::discord::relay_text(who, text), [this, who](const std::string& id) {
      if (id.empty()) return;
      std::lock_guard<std::mutex> l(br_m_);
      sender_by_msg_[id] = who;
      msg_order_.push_back(id);
      while (msg_order_.size() > 200) { sender_by_msg_.erase(msg_order_.front()); msg_order_.erase(msg_order_.begin()); }
    });
  }
  void handle_discord_message(const amp::discord::Message& m) {
    if (m.dm) rest_.learn_channel(m.channel);
    std::string reply_to;
    if (!m.reply_to.empty()) {
      std::lock_guard<std::mutex> l(br_m_);
      const auto it = sender_by_msg_.find(m.reply_to);
      if (it != sender_by_msg_.end()) reply_to = it->second;
    }
    const auto req = amp::discord::parse_discord_message(m.content, reply_to, contacts_);
    if (!req.ok) { rest_.post(amp::discord::escape_discord(req.error)); return; }
    if (!online()) { rest_.post("Furcadia isn't logged in right now, so that whisper wasn't sent."); return; }
    std::string msg = translate::to_latin1(req.text);
    if (msg.size() > 240) msg.resize(240);
    send_to_server(furn::wire::encode_whisper("%" + furn::protocol::make_shortname(req.target), msg));
    amp::discord::remember_contact(contacts_, req.target);
    rest_.react(m.id, "%E2%9C%85");  // a check mark on your message: it was handed to Furcadia
  }

  // ---- the "Presence + whispers" window ----------------------------------------------------------------------------
  void open_extra() {
    if (extra_ && IsWindow(extra_)) { ShowWindow(extra_, SW_SHOW); SetForegroundWindow(extra_); update_extra_status(); return; }
    HINSTANCE inst = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(&extra_proc), &inst);
    register_class(kExtraClass, extra_proc, inst);
    RECT want{0, 0, 440, 514};
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&want, style, FALSE);
    extra_ = CreateWindowExA(WS_EX_TOOLWINDOW, kExtraClass, "Amp - Discord presence and whispers", style, CW_USEDEFAULT, CW_USEDEFAULT, want.right - want.left,
                             want.bottom - want.top, static_cast<HWND>(client_window()), nullptr, inst, nullptr);
    if (extra_) furn::ui::skin(extra_, data_dir());
    if (!extra_) { speak("Could not open the window.", true); return; }
    const auto mk = [&](const char* cls, const char* t, DWORD st, int x, int y, int w, int h, int id, DWORD ex = 0) {
      HWND c = CreateWindowExA(ex, cls, t, WS_CHILD | WS_VISIBLE | st, x, y, w, h, extra_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), inst, nullptr);
      SendMessageA(c, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
      return c;
    };
    mk("STATIC", "Discord Rich Presence (shows on your Discord profile)", 0, 12, 10, 416, 16, 0);
    mk("BUTTON", "Show Furcadia on my Discord profile", BS_AUTOCHECKBOX | WS_TABSTOP, 12, 30, 416, 20, X_RPC);
    mk("STATIC", "Application ID", 0, 12, 60, 92, 16, 0);
    mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, 108, 56, 320, 22, X_APP, WS_EX_CLIENTEDGE);
    mk("STATIC", "First line", 0, 12, 90, 92, 16, 0);
    mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, 108, 86, 320, 22, X_DET, WS_EX_CLIENTEDGE);
    mk("STATIC", "Second line", 0, 12, 118, 92, 16, 0);
    mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, 108, 114, 320, 22, X_STA, WS_EX_CLIENTEDGE);
    mk("STATIC", "Image name", 0, 12, 146, 92, 16, 0);
    mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, 108, 142, 320, 22, X_IMG, WS_EX_CLIENTEDGE);
    mk("STATIC", "In the lines you can use %dream, %character, %song, %game and %title. Create an application named Furcadia at discord.com/developers, "
                 "copy its Application ID here, and (optionally) upload a picture under Rich Presence > Art Assets; put that picture's name in Image name.", 0, 12, 172, 416, 68, 0);
    mk("STATIC", "", SS_LEFT, 12, 242, 416, 18, X_RSTAT);
    mk("STATIC", "Whispers (needs the bot token and your user ID from the Amp window)", 0, 12, 272, 416, 16, 0);
    mk("BUTTON", "Send my whispers to Discord, and let me answer from there", BS_AUTOCHECKBOX | WS_TABSTOP, 12, 292, 416, 20, X_WH);
    mk("STATIC", "Channel ID", 0, 12, 324, 92, 16, 0);
    mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, 108, 320, 320, 22, X_CH, WS_EX_CLIENTEDGE);
    mk("STATIC", "Leave the channel blank and the bot sends you direct messages. In Discord, answer by replying to a whisper, by typing Name: message, "
                 "by typing /w Name: message for someone new, or just type to answer the last person. A check mark shows it was passed on. Turn on "
                 "\"Message Content Intent\" for the bot in the Developer Portal.", 0, 12, 350, 416, 92, 0);
    mk("STATIC", "", SS_LEFT, 12, 446, 416, 18, X_WSTAT);
    mk("BUTTON", "Save", BS_PUSHBUTTON | WS_TABSTOP, 252, 472, 84, 26, X_SAVE);
    mk("BUTTON", "Close", BS_PUSHBUTTON | WS_TABSTOP, 344, 472, 84, 26, X_CLOSE);
    SendDlgItemMessageA(extra_, X_RPC, BM_SETCHECK, rpc_on_ ? BST_CHECKED : BST_UNCHECKED, 0);
    SendDlgItemMessageA(extra_, X_WH, BM_SETCHECK, wh_on_ ? BST_CHECKED : BST_UNCHECKED, 0);
    SetDlgItemTextA(extra_, X_APP, rpc_app_.c_str());
    SetDlgItemTextA(extra_, X_DET, rpc_details_.c_str());
    SetDlgItemTextA(extra_, X_STA, rpc_state_.c_str());
    SetDlgItemTextA(extra_, X_IMG, rpc_image_.c_str());
    SetDlgItemTextA(extra_, X_CH, wh_channel_.c_str());
    update_extra_status();
    ShowWindow(extra_, SW_SHOW);
    SetForegroundWindow(extra_);
  }
  void update_extra_status() {
    if (!extra_ || !IsWindow(extra_)) return;
    std::wstring r = rpc_on_ ? (rpc_.running() ? rpc_.status() : L"Enter a valid application ID and press Save.") : L"Off.";
    SetDlgItemTextW(extra_, X_RSTAT, r.c_str());
    std::wstring w = !wh_on_ ? L"Off." : dstatus_;
    const std::string err = rest_.last_error();
    if (wh_on_ && !err.empty()) w += (w.empty() ? L"" : L"\n") + std::wstring(err.begin(), err.end());
    SetDlgItemTextW(extra_, X_WSTAT, w.c_str());
  }

  void drain_discord() {
    bool changed = false;
    for (auto& e : gw_.take()) {
      if (e.is_msg) {
        handle_discord_message(e.msg);
      } else if (e.is_game) {
        if (!(e.game == game_)) { game_ = e.game; discord_tag(); changed = true; }
      } else if (e.text != dstatus_) {
        dstatus_ = e.text;
        changed = true;
      }
    }
    if (dtag_dirty_) { dtag_dirty_ = false; discord_tag(); }
    if (changed) update_discord_label();
  }
  void save_discord() {
    char tok[512] = {}, user[64] = {}, fmt[512] = {}, bc[512] = {};
    GetDlgItemTextA(win_, ID_DBCAST, bc, sizeof bc);
    GetDlgItemTextA(win_, ID_DTOKEN, tok, sizeof tok);
    GetDlgItemTextA(win_, ID_DUSER, user, sizeof user);
    GetDlgItemTextA(win_, ID_DTAG, fmt, sizeof fmt);
    const auto trim = [](std::string s) {
      while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.pop_back();
      std::size_t a = 0;
      while (a < s.size() && (s[a] == ' ' || s[a] == '\t')) ++a;
      return s.substr(a);
    };
    const std::string t = trim(tok);
    if (t != kTokenMask) discord_token_ = t;  // the mask means "keep the saved token"
    discord_user_ = trim(user);
    discord_fmt_ = fmt;
    discord_bcast_ = bc;
    save_settings();
    apply_dstrip();
    restart_discord();
    set_status("Discord settings saved.");
  }
  void tag() {
    if (song_.empty() || tag_fmt_.empty()) desctag_set(tag_id_, "");
    else desctag_set(tag_id_, amp::replace_tags(tag_fmt_, song_, song_url_));
  }
  // ---- cover art downloader ---------------------------------------------------------------------------------
  static bool art_host_ok(const std::string& u) {
    if (u.rfind("https://", 0) != 0) return false;
    const auto end = u.find('/', 8);
    const std::string host = u.substr(8, end == std::string::npos ? std::string::npos : end - 8);
    return host == "scdn.co" || (host.size() > 8 && host.compare(host.size() - 8, 8, ".scdn.co") == 0);
  }
  /// The "path|stamp" field for the picture at `url` once it is downloaded ("" while it is still coming). Starts the download if needed.
  std::wstring art_for_url(const std::string& url) {
    if (url.empty()) { if (art_logged_ != "empty") { art_logged_ = "empty"; debug_log("Album art: the extension sent no art URL for this song"); } return {}; }
    if (!art_host_ok(url)) { if (art_logged_ != url) { art_logged_ = url; debug_log("Album art: URL refused (host not allowed): " + url.substr(0, 200)); } return {}; }
    if (art_job_ && art_job_->state == 2) {
      debug_log(std::string("Album art: download ") + (art_job_->ok ? "finished" : "FAILED, hr=0x" + hex32(art_job_->hr)) + " for " + art_job_->url.substr(0, 200));
      if (art_job_->ok) { art_ready_url_ = art_job_->url; art_ready_field_ = art_job_->file + L"|" + std::to_wstring(art_counter_); art_fail_n_ = 0; }
      else { art_failed_url_ = art_job_->url; ++art_fail_n_; }
      art_th_.join();  // the worker has finished (state 2 is its last action)
      art_job_.reset();
    }
    if (art_ready_url_ == url) return art_ready_field_;
    if (!art_job_ && !(art_failed_url_ == url && art_fail_n_ >= 3)) {
      std::error_code ec;
      fs::create_directories(dir_, ec);
      ++art_counter_;
      auto job = std::make_shared<ArtJob>();
      job->url = url;
      job->file = (dir_ / ("art_dl_" + std::to_string(art_counter_ % 4) + ".img")).wstring();
      art_job_ = job;
      art_th_ = std::thread([job] {
        if (HMODULE m = LoadLibraryA("urlmon.dll")) {
          using Fn = HRESULT(WINAPI*)(void*, const wchar_t*, const wchar_t*, DWORD, void*);
          if (auto fn = reinterpret_cast<Fn>(GetProcAddress(m, "URLDownloadToFileW"))) {
            DeleteFileW(job->file.c_str());
            const HRESULT hr = fn(nullptr, widen_utf8(job->url).c_str(), job->file.c_str(), 0, nullptr);
            job->hr = static_cast<unsigned>(hr);
            job->ok = hr == S_OK;
          }
        }
        job->state = 2;
      });
    }
    return {};
  }
  /// Never blocks the client for long: a download that is still stuck after a moment is left to finish by itself (the DLL is pinned so
  /// the thread's code stays valid even if the module is unloaded meanwhile).
  void stop_art_thread() {
    if (!art_th_.joinable()) { art_job_.reset(); return; }
    for (int i = 0; i < 20 && art_job_ && art_job_->state != 2; ++i) Sleep(50);
    if (art_job_ && art_job_->state != 2) {
      HMODULE self = nullptr;
      GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCSTR>(&kReaderScript), &self);
      art_th_.detach();
    } else {
      art_th_.join();
    }
    art_job_.reset();
  }
  // ---- Spicetify extension (we are the WebSocket server it connects to) ------------------------------------
  void set_connect_art(bool on) {
    connect_art_ = on;
    save_settings();
    cooldown_ = 0;
    set_status(on ? "Album art from the Connect API." : "Album art from the Windows media controls.");
  }
  static std::string hex32(unsigned v) { char b[16]; snprintf(b, sizeof b, "%08X", v); return b; }
  std::string art_logged_, spice_why_;
  void flush_spice_log() {
    for (const auto& e : spice_.take_events()) debug_log("Connect API: " + e);
  }
  void debug_log(const std::string& line) {
    std::error_code ec;
    fs::create_directories(dir_, ec);
    const fs::path p = dir_ / "amp_debug.log";
    if (fs::exists(p, ec) && fs::file_size(p, ec) > 200000) fs::remove(p, ec);
    std::ofstream f(p, std::ios::binary | std::ios::app);
    SYSTEMTIME st; GetLocalTime(&st);
    char ts[32];
    snprintf(ts, sizeof ts, "%02d:%02d:%02d ", st.wHour, st.wMinute, st.wSecond);
    f << ts << line << "\r\n";
  }
  void sync_spice() {
    if (enabled_ && source_ == Source::Spicetify) {
      if (!spice_.running()) {
        debug_log("Starting the Connect API listener (source: Spotify (Connect API), port " + std::to_string(spice_port_) + ")");
        const std::string err = spice_.start(spice_port_);
        if (!err.empty()) debug_log("Connect API: could not start: " + err);
        flush_spice_log();
        set_status(err.empty() ? "Spicetify: waiting for the extension to connect (ws://127.0.0.1:" + std::to_string(spice_port_) + ")." : "Spicetify: " + err);
        spice_msg_ = err.empty() ? 0 : -1;
      }
    } else if (spice_.running()) {
      debug_log("Stopping the Connect API listener");
      spice_.stop();
    } else {
      const std::string why = std::string("Connect API listener not running: Amp ") + (enabled_ ? "enabled" : "disabled") + ", source=" + src_name(source_);
      if (why != spice_why_) { spice_why_ = why; debug_log(why); }
    }
    flush_spice_log();
  }
  void read_spicetify(Session& now) {
    flush_spice_log();
    const auto snap = spice_.snapshot();
    const int msg = !spice_.running() ? -1 : snap.have ? 2 : snap.clients > 0 ? 1 : 0;
    if (msg != spice_msg_) {
      spice_msg_ = msg;
      set_status(msg == 2 ? "Spotify (Connect API): connected."
                 : msg == 1 ? "Spotify (Connect API): extension connected, waiting for a song."
                 : msg == 0 ? "Waiting for the Connect API extension (ws://127.0.0.1:" + std::to_string(spice_port_) + "); reading the Windows media controls meanwhile."
                            : "The Connect API server is not running; reading the Windows media controls.");
    }
    const Session smtc = amp::pick_session(snapshot_, Source::Spotify);
    if (!snap.have) { now = smtc; return; }  // silent fallback: the Windows media controls
    now = Session{};
    if (!snap.track.playing) return;
    now.status = 4;
    now.title = widen_utf8(snap.track.title);
    now.artist = widen_utf8(snap.track.artist);
    now.url = widen_utf8(snap.track.url);
    const bool same = amp::lower(smtc.title) == amp::lower(now.title);
    if (connect_art_) now.art = art_for_url(snap.track.art_url);
    if (same) {  // the Windows media controls know the same song: fill any gaps
      if (now.artist.empty()) now.artist = smtc.artist;
      if (now.art.empty()) now.art = smtc.art;
    }
  }
  // ---- Windows media session reader (PowerShell helper) ------------------------------------------
  void sync_reader() {
    if (enabled_ && source_ != Source::Winamp) start_reader(); else stop_reader();
    sync_spice();
  }
  static HANDLE reader_job() {
    static HANDLE job = [] {
      HANDLE j = CreateJobObjectA(nullptr, nullptr);
      if (j) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(j, JobObjectExtendedLimitInformation, &info, sizeof info);
      }
      return j;
    }();
    return job;
  }
  /// True when the helper script on disk is byte for byte the one built into Amp.
  static bool script_intact(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    const std::string got((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return got == kReaderScript;
  }
  void start_reader() {
    if (reader_) return;
    std::error_code ec;
    fs::create_directories(dir_, ec);
    const fs::path script = dir_ / "media_reader.ps1";
    {
      std::ofstream f(script, std::ios::binary | std::ios::trunc);
      f << kReaderScript;
    }
    if (!script_intact(script)) {  // somebody changed the file between writing and starting it: write it once more, and refuse if it still differs
      { std::ofstream f(script, std::ios::binary | std::ios::trunc); f << kReaderScript; }
      if (!script_intact(script)) { speak("Amp did not start the Windows media reader: its script file changed unexpectedly.", true); return; }
    }
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOA si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = nul;
    std::string cmd = "powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -WindowStyle Hidden -File \"" + script.string() + "\" -ParentPid " + std::to_string(GetCurrentProcessId());
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &si, &pi);
    CloseHandle(wr);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) { CloseHandle(rd); speak("Amp could not start PowerShell to read the Windows media controls.", true); return; }
    // The helper belongs to the client: when Furcadia exits (or crashes) Windows kills it, so it can never outlive the client and
    // keep the module folder locked.
    if (HANDLE job = reader_job()) AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    reader_ = pi.hProcess;
    pipe_ = rd;
    pending_.clear();
    building_.clear();
  }
  void stop_reader() {
    if (reader_) { TerminateProcess(reader_, 0); CloseHandle(reader_); reader_ = nullptr; }
    if (pipe_) { CloseHandle(pipe_); pipe_ = nullptr; }
    snapshot_.clear();
  }
  void drain_reader() {
    if (!pipe_) return;
    for (;;) {
      DWORD avail = 0;
      if (!PeekNamedPipe(pipe_, nullptr, 0, nullptr, &avail, nullptr) || avail == 0) break;
      char buf[4096];
      DWORD got = 0;
      if (!ReadFile(pipe_, buf, std::min<DWORD>(avail, sizeof buf), &got, nullptr) || got == 0) break;
      pending_.append(buf, got);
    }
    for (std::size_t nl; (nl = pending_.find('\n')) != std::string::npos;) {
      std::string line = pending_.substr(0, nl);
      pending_.erase(0, nl + 1);
      while (!line.empty() && line.back() == '\r') line.pop_back();
      if (line == "E") { snapshot_ = std::move(building_); building_.clear(); continue; }
      Session s;
      if (amp::parse_session(widen_utf8(line), s)) building_.push_back(std::move(s));
    }
  }

  fs::path dir_;
  int tag_id_ = -1, dtag_id_ = -1;
  // Discord game detection (independent of the song source)
  bool discord_on_ = false, dtag_dirty_ = false;
  std::string discord_token_, discord_user_, discord_fmt_ = amp::discord::kDefaultTag;
  amp::discord::Game game_;
  std::string discord_bcast_ = amp::discord::kDefaultAnnounce;
  std::wstring dstatus_;
  amp::discord::Gateway gw_;
  // Rich Presence and the two-way whisper relay
  amp::discord::RichPresence rpc_;
  amp::discord::DiscordRest rest_;
  bool rpc_on_ = false, wh_on_ = false, presence_dirty_ = true;
  std::string rpc_app_, rpc_details_ = "In %dream", rpc_state_ = "As %character", rpc_image_ = "furcadia", wh_channel_, dream_, last_presence_;
  std::int64_t session_start_ = 0;
  std::vector<std::string> contacts_;                // recent whisperers (Furcadia thread only)
  std::mutex br_m_;
  std::map<std::string, std::string> sender_by_msg_;  // Discord message id -> who whispered (worker thread fills it)
  std::vector<std::string> msg_order_;
  unsigned presence_cd_ = 0;
  HWND extra_ = nullptr;
  unsigned status_cd_ = 0;
  std::string last_rpc_status_, q_last_;
  std::vector<std::string> chat_dream_;
  chatlog::DreamTracker tracker_;
  DWORD q_time_ = 0;
  int inbound_seen_ = 0, q_seen_ = 0;
  int discord_mode_ = 0;  // 0 = detect from running programs, 1 = bot
  amp::discord::DetectIndex detect_;
  std::shared_ptr<DetectLoad> detect_job_;
  std::thread detect_th_;
  unsigned scan_cd_ = 0;
  amp::discord::NameMemory names_;
  std::string local_key_;
  std::wstring local_detected_, local_shown_;
  bool local_ignored_ = false;
  std::vector<HWND> local_ctls_, bot_ctls_;
  bool enabled_ = false;
  unsigned cooldown_ = 0;
  std::wstring song_;
  std::wstring song_url_;  ///< the current song's open.spotify.com link ('' = not known)
  Session session_;
  Source source_ = Source::Winamp;
  std::string tag_fmt_ = amp::kDefaultTag, bcast_fmt_ = amp::kDefaultBroadcast;
  amp::Widget widget_;
  HBITMAP bg_bitmap_ = nullptr, art_bitmap_ = nullptr, close_bitmap_ = nullptr;
  int art_tries_ = 0, spice_msg_ = 0;
  bool connect_art_ = true;  // album art from the Connect API (otherwise the Windows media controls)
  unsigned short spice_port_ = amp::spice::kDefaultPort;
  // cover-art downloader (a worker thread; urlmon does the https)
  std::thread art_th_;
  struct ArtJob {
    std::string url;
    std::wstring file;
    std::atomic<int> state{1};  // 1 running, 2 finished
    std::atomic<bool> ok{false};
    std::atomic<unsigned> hr{0};
  };
  std::shared_ptr<ArtJob> art_job_;
  std::string art_ready_url_, art_failed_url_;
  std::wstring art_ready_field_;
  int art_counter_ = 0, art_fail_n_ = 0;
  amp::SpiceServer spice_;
  // preview dragging
  double pv_scale_ = 1.0;
  int pv_ox_ = 0, pv_oy_ = 0, drag_ = 0, drag_cx_ = 0, drag_cy_ = 0;
  amp::Widget drag_w_;
  amp::Layout drag_l_;
  // media reader
  HANDLE reader_ = nullptr, pipe_ = nullptr;
  std::string pending_;
  std::vector<Session> building_, snapshot_;
  // windows
  HWND win_ = nullptr, status_ = nullptr, editor_ = nullptr, card_ = nullptr;
};

namespace {
LRESULT CALLBACK extra_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (!g_mod) return DefWindowProcA(h, m, w, l);
  switch (m) {
    case WM_COMMAND: if (HIWORD(w) == BN_CLICKED) g_mod->extra_command(LOWORD(w)); return 0;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: g_mod->extra_closed(); return 0;
    default: return DefWindowProcA(h, m, w, l);
  }
}
LRESULT CALLBACK wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (!g_mod) return DefWindowProcA(h, m, w, l);
  switch (m) {
    case WM_COMMAND: g_mod->command(LOWORD(w)); return 0;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: g_mod->window_closed(); return 0;
    default: return DefWindowProcA(h, m, w, l);
  }
}
LRESULT CALLBACK widget_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (!g_mod) return DefWindowProcA(h, m, w, l);
  switch (m) {
    case WM_COMMAND: g_mod->editor_command(LOWORD(w), HIWORD(w)); return 0;
    case WM_DRAWITEM:
      if (w == W_PREVIEW) { g_mod->paint_preview(reinterpret_cast<const DRAWITEMSTRUCT*>(l)); return TRUE; }
      return DefWindowProcA(h, m, w, l);
    case WM_LBUTTONDOWN: g_mod->editor_mouse(0, GET_X_LPARAM(l), GET_Y_LPARAM(l), (w & MK_CONTROL) != 0); return 0;
    case WM_MOUSEMOVE: g_mod->editor_mouse(1, GET_X_LPARAM(l), GET_Y_LPARAM(l), (w & MK_CONTROL) != 0); return 0;
    case WM_LBUTTONUP: g_mod->editor_mouse(2, GET_X_LPARAM(l), GET_Y_LPARAM(l), false); return 0;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: g_mod->editor_closed(); return 0;
    default: return DefWindowProcA(h, m, w, l);
  }
}
LRESULT CALLBACK card_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (!g_mod) return DefWindowProcA(h, m, w, l);
  switch (m) {
    case WM_PAINT: g_mod->paint_card_window(h); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_NCHITTEST: return g_mod->card_over_close(GET_X_LPARAM(l), GET_Y_LPARAM(l)) ? HTCLIENT : HTCAPTION;  // drag it anywhere
    case WM_SETCURSOR:
      if (LOWORD(l) == HTCLIENT) { SetCursor(LoadCursor(nullptr, IDC_HAND)); return TRUE; }
      return DefWindowProcA(h, m, w, l);
    case WM_LBUTTONUP: g_mod->card_click(GET_X_LPARAM(l), GET_Y_LPARAM(l)); return 0;
    case WM_NCRBUTTONUP: g_mod->card_menu(GET_X_LPARAM(l), GET_Y_LPARAM(l)); return 0;
    case WM_EXITSIZEMOVE: g_mod->card_moved(); return 0;
    case WM_DESTROY: g_mod->card_closed(); return 0;
    default: return DefWindowProcA(h, m, w, l);
  }
}
}  // namespace

FURN_DEFINE_MODULE(AmpModule, "Amp", "5.2", "Furnarchy 4 (after Winampeeny 2.1)",
                   "Shows the song you are playing (Winamp, Spotify or any media player) in your description and in a widget")
