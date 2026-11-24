#pragma once
// A minimal Discord gateway client (WinHTTP WebSocket) that watches one user's presence through a bot. Runs on its own thread;
// the module polls take() for results. Windows only (Windows 8 or later).
#include <winsock2.h>
#include <windows.h>
#include <winhttp.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "discord_logic.hpp"

#ifndef WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET
#define WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET 114
#endif
#ifndef WINHTTP_OPTION_WEB_SOCKET_RECEIVE_TIMEOUT
#define WINHTTP_OPTION_WEB_SOCKET_RECEIVE_TIMEOUT 122
#endif

namespace amp::discord {

/// A message the owner wrote in the whisper channel (or in a DM to the bot).
struct Message {
  std::string channel, id, content, reply_to;  // reply_to = id of the message it answers ("" if none)
  bool dm = false;
};

struct Options {
  bool presence = true;   ///< watch the user's game activity (needs the Presence Intent)
  bool messages = false;  ///< receive the owner's messages (needs the Message Content Intent) for the whisper relay
  std::string channel;    ///< "" = direct messages with the bot
};

struct Event {
  bool is_msg = false;
  Message msg;
  bool is_game = false;
  Game game;          // is_game: the user's current game (empty name = not playing)
  std::wstring text;  // otherwise: a status message for the settings window
};

class Gateway {
 public:
  Gateway() = default;
  Gateway(const Gateway&) = delete;
  Gateway& operator=(const Gateway&) = delete;
  ~Gateway() { stop(); }

  /// True once a bot token and a numeric user id look usable.
  static bool credentials_ok(const std::string& token, const std::string& user_id) {
    if (token.size() < 20 || token.size() > 200 || user_id.size() < 5 || user_id.size() > 25) return false;
    for (const char c : token)
      if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) return false;
    for (const char c : user_id)
      if (c < '0' || c > '9') return false;
    return true;
  }

  void start(const std::string& token, const std::string& user_id, const Options& opts = {}) {
    stop();
    if (!credentials_ok(token, user_id)) return;
    sh_ = std::make_shared<Shared>();
    th_ = std::thread([sh = sh_, token, user_id, opts] { run(sh, token, user_id, opts); });
  }

  /// Never blocks the client for long: closing the connection wakes the thread; if it is still busy after a moment it is left to
  /// finish by itself (the DLL is pinned so its code stays valid).
  void stop() {
    if (!th_.joinable()) { sh_.reset(); return; }
    sh_->stop = true;
    sh_->close_ws();
    for (int i = 0; i < 40 && !sh_->done; ++i) Sleep(50);
    if (!sh_->done) {
      HMODULE self = nullptr;
      GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCSTR>(&Gateway::run), &self);
      th_.detach();
    } else {
      th_.join();
    }
    sh_.reset();
  }

  [[nodiscard]] bool running() const { return sh_ && !sh_->done; }

  std::vector<Event> take() {
    std::vector<Event> out;
    if (!sh_) return out;
    std::lock_guard<std::mutex> lock(sh_->m);
    out.swap(sh_->events);
    return out;
  }

 private:
  struct Shared {
    std::mutex m;
    std::vector<Event> events;
    std::atomic<bool> stop{false}, done{false};
    std::atomic<HINTERNET> ws{nullptr};
    void push_status(const std::wstring& t) {
      std::lock_guard<std::mutex> lock(m);
      Event e;
      e.text = t;
      events.push_back(std::move(e));
    }
    void push_message(Message msg) {
      std::lock_guard<std::mutex> lock(m);
      Event e;
      e.is_msg = true;
      e.msg = std::move(msg);
      events.push_back(std::move(e));
    }
    void push_game(const Game& g) {
      std::lock_guard<std::mutex> lock(m);
      Event e;
      e.is_game = true;
      e.game = g;
      events.push_back(std::move(e));
    }
    void close_ws() {
      if (HINTERNET h = ws.exchange(nullptr)) WinHttpCloseHandle(h);
    }
  };

  struct Conn {
    Shared& sh;
    HINTERNET h = nullptr;  // the web socket (owned through sh.ws)
    std::mutex send_m;
    std::atomic<long long> seq{-1};
    std::atomic<bool> acked{true}, over{false};
    explicit Conn(Shared& s) : sh(s) {}
    bool send(const std::string& text) {
      std::lock_guard<std::mutex> lock(send_m);
      return WinHttpWebSocketSend(h, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE, const_cast<char*>(text.data()), static_cast<DWORD>(text.size())) == NO_ERROR;
    }
    void heartbeat() {
      const long long s = seq.load();
      send(std::string("{\"op\":1,\"d\":") + (s < 0 ? "null" : std::to_string(s)) + "}");
    }
  };

  struct Result {
    bool fatal = false, ready = false;
  };

  static int quick_op(const std::string& m) {
    const auto p = m.find("\"op\":");
    return p == std::string::npos || p > 256 ? -1 : std::atoi(m.c_str() + p + 5);
  }
  static long long quick_seq(const std::string& m) {
    const auto p = m.find("\"s\":");
    if (p == std::string::npos || p > 256 || !(m[p + 4] >= '0' && m[p + 4] <= '9')) return -1;
    return std::atoll(m.c_str() + p + 4);
  }
  static bool is_type(const std::string& m, const char* name) {
    const auto p = m.find(std::string("\"t\":\"") + name + "\"");
    return p != std::string::npos && p < 128;
  }
  static void sleep_ms(const Shared& sh, int ms) {
    for (int waited = 0; waited < ms && !sh.stop; waited += 100) Sleep(100);
  }

  static Result session(const std::shared_ptr<Shared>& shp, const std::string& token, const std::string& uid, const Options& opts) {
    Shared& sh = *shp;
    Result res;
    HINTERNET ses = WinHttpOpen(L"Furnarchy-Amp/4", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) return res;
    DWORD recv_ms = 120000;  // longer than Discord's heartbeat interval; a silent connection is dropped and re-made
    WinHttpSetOption(ses, WINHTTP_OPTION_WEB_SOCKET_RECEIVE_TIMEOUT, &recv_ms, sizeof recv_ms);
    HINTERNET con = WinHttpConnect(ses, L"gateway.discord.gg", INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET req = con ? WinHttpOpenRequest(con, L"GET", L"/?v=10&encoding=json", nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    HINTERNET ws = nullptr;
    if (req && WinHttpSetOption(req, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0) &&
        WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(req, nullptr))
      ws = WinHttpWebSocketCompleteUpgrade(req, 0);
    if (req) WinHttpCloseHandle(req);
    if (ws) {
      Conn conn(sh);
      conn.h = ws;
      sh.ws = ws;
      if (sh.stop) sh.close_ws();
      std::thread hb;
      int pending_guilds = -1;
      bool found = false;
      std::string msg;
      char buf[16384];
      while (!sh.stop) {
        DWORD got = 0;
        WINHTTP_WEB_SOCKET_BUFFER_TYPE type{};
        if (WinHttpWebSocketReceive(ws, buf, sizeof buf, &got, &type) != NO_ERROR) break;
        if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) {
          USHORT code = 0;
          char reason[123];
          DWORD len = 0;
          WinHttpWebSocketQueryCloseStatus(ws, &code, reason, sizeof reason, &len);
          if (code == 4004) { sh.push_status(L"Discord rejected the bot token. Check it in the settings."); res.fatal = true; }
          else if (code == 4013 || code == 4014) {
            sh.push_status(std::wstring(L"Discord refused the bot's intents: turn on ") + (opts.presence ? L"\"Presence Intent\"" : L"") + (opts.presence && opts.messages ? L" and " : L"") +
                         (opts.messages ? L"\"Message Content Intent\"" : L"") + L" for the bot (Developer Portal > Bot).");
            res.fatal = true;
          } else if (code == 4010 || code == 4011 || code == 4012) {
            sh.push_status(L"Discord refused the connection (code " + std::to_wstring(code) + L").");
            res.fatal = true;
          }
          break;
        }
        msg.append(buf, got);
        if (msg.size() > (16u << 20)) break;
        if (type != WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE) continue;  // a fragment: keep collecting
        const std::string text = std::move(msg);
        msg.clear();
        const int op = quick_op(text);
        if (op == 10) {  // Hello: identify, then keep the connection alive
          const auto j = parse_json(text);
          const Json* d = j ? j->get("d") : nullptr;
          const Json* iv = d ? d->get("heartbeat_interval") : nullptr;
          const int interval = iv && iv->type == Json::Type::Num ? std::clamp(static_cast<int>(iv->num), 5000, 120000) : 41250;
          conn.send("{\"op\":2,\"d\":{\"token\":\"" + token + "\",\"intents\":" + std::to_string(1 + (opts.presence ? 256 : 0) + (opts.messages ? 512 + 4096 + 32768 : 0)) + ",\"properties\":{\"os\":\"windows\",\"browser\":\"furnarchy\",\"device\":\"furnarchy\"}}}");
          hb = std::thread([&conn, interval] {
            int wait = interval / 2;  // the first beat is at a random point of the interval; half is fine
            for (;;) {
              for (int w = 0; w < wait && !conn.over && !conn.sh.stop; w += 100) Sleep(100);
              if (conn.over || conn.sh.stop) return;
              if (!conn.acked) { conn.sh.close_ws(); return; }  // the last beat was never answered: the link is dead
              conn.acked = false;
              conn.heartbeat();
              wait = interval;
            }
          });
        } else if (op == 11) {
          conn.acked = true;
        } else if (op == 1) {
          conn.heartbeat();
        } else if (op == 7 || op == 9) {
          break;  // Discord asks for a fresh connection
        } else if (op == 0 || op == -1) {
          if (const long long s = quick_seq(text); s >= 0) conn.seq = s;
          const bool is_ready = is_type(text, "READY");
          const bool is_create = opts.presence && is_type(text, "GUILD_CREATE");
          const bool is_update = opts.presence && is_type(text, "PRESENCE_UPDATE");
          if (opts.messages && is_type(text, "MESSAGE_CREATE") && text.find(uid) != std::string::npos) {
            if (const auto j = parse_json(text)) {
              const Json* d = j->get("d");
              const Json* au = d ? d->get("author") : nullptr;
              const Json* bot = au ? au->get("bot") : nullptr;
              if (d && au && au->str_or("id") == uid && !(bot && bot->type == Json::Type::Bool && bot->b)) {
                Message m;
                m.channel = d->str_or("channel_id");
                m.id = d->str_or("id");
                m.content = d->str_or("content");
                m.dm = d->get("guild_id") == nullptr;
                if (const Json* ref = d->get("message_reference")) m.reply_to = ref->str_or("message_id");
                if (!m.id.empty() && ((!opts.channel.empty() && m.channel == opts.channel) || (opts.channel.empty() && m.dm))) sh.push_message(std::move(m));
              }
            }
          }
          if (is_ready && !opts.presence) {
            res.ready = true;
            sh.push_status(L"Connected to Discord; relaying whispers.");
          } else if (is_ready) {
            res.ready = true;
            const auto j = parse_json(text);
            const Json* d = j ? j->get("d") : nullptr;
            const Json* guilds = d ? d->get("guilds") : nullptr;
            pending_guilds = guilds && guilds->type == Json::Type::Arr ? static_cast<int>(guilds->arr.size()) : 0;
            if (pending_guilds == 0) {
              sh.push_status(L"Connected, but the bot is not in any server. Add it to a server you are in.");
              sh.push_game(Game{});
            } else {
              sh.push_status(L"Connected to Discord; looking for your presence...");
            }
          } else if ((is_create || is_update) && text.find(uid) != std::string::npos) {
            const auto j = parse_json(text);
            if (j) {
              if (const auto g = game_from_event(*j, uid)) {
                sh.push_game(*g);
                found = true;
                sh.push_status(g->playing() ? L"Watching your presence on Discord." : L"Watching your presence on Discord (no game right now).");
              }
            }
          }
          if (is_create && pending_guilds > 0 && --pending_guilds == 0 && !found) {
            sh.push_game(Game{});  // not seen online in any of the bot's servers
            sh.push_status(L"The bot can't see you online in any of its servers (add it to a server you share, and allow activity sharing).");
          }
        }
      }
      conn.over = true;
      sh.close_ws();
      if (hb.joinable()) hb.join();
    }
    if (con) WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
    return res;
  }

  static void run(std::shared_ptr<Shared> sh, std::string token, std::string uid, Options opts) {
    int backoff = 5;
    while (!sh->stop) {
      sh->push_status(L"Connecting to Discord...");
      const Result r = session(sh, token, uid, opts);
      if (sh->stop || r.fatal) break;
      sh->push_status(L"Disconnected from Discord; retrying in " + std::to_wstring(backoff) + L" s.");
      sleep_ms(*sh, backoff * 1000);
      backoff = r.ready ? 5 : std::min(backoff * 2, 60);
    }
    sh->done = true;
  }

  std::shared_ptr<Shared> sh_;
  std::thread th_;
};

}  // namespace amp::discord
