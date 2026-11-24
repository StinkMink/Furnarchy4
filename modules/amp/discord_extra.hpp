#pragma once
// Windows side of the extra Discord features: Rich Presence over the local Discord IPC pipe, and a small REST sender for the
// whisper relay (bot token). Each runs on its own worker thread; nothing here blocks the client.
#include <windows.h>

#include <atomic>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "../common/net.hpp"
#include "discord_extra_logic.hpp"
#include "discord_logic.hpp"

namespace amp::discord {

// ---- Rich Presence -------------------------------------------------------------------------------------------------------------
class RichPresence {
 public:
  RichPresence() = default;
  RichPresence(const RichPresence&) = delete;
  RichPresence& operator=(const RichPresence&) = delete;
  ~RichPresence() { stop(); }

  void start(const std::string& app_id) {
    stop();
    if (!app_id_ok(app_id)) { set_status(L"Enter the application ID from the Discord Developer Portal."); return; }
    app_id_ = app_id;
    stop_ = false;
    th_ = std::thread([this] { run(); });
  }
  void stop() {
    if (!th_.joinable()) return;
    stop_ = true;
    th_.join();
    set_status(L"");
  }
  [[nodiscard]] bool running() const { return th_.joinable(); }

  /// Thread-safe. active=false removes the activity from the profile.
  void set(const Activity& a, bool active) {
    std::lock_guard<std::mutex> l(m_);
    act_ = a;
    active_ = active;
    dirty_ = true;
  }
  [[nodiscard]] std::wstring status() {
    std::lock_guard<std::mutex> l(m_);
    return status_;
  }
  /// For @rpc: how many updates went out and what Discord said last.
  [[nodiscard]] std::string diag() {
    std::lock_guard<std::mutex> l(m_);
    return "updates sent: " + std::to_string(sent_) + "; Discord's last reply: " + (reply_.empty() ? std::string("(none yet)") : reply_);
  }

 private:
  void set_status(const std::wstring& s) {
    std::lock_guard<std::mutex> l(m_);
    status_ = s;
  }
  void nap(int ms) const { for (int w = 0; w < ms && !stop_; w += 50) Sleep(50); }

  static HANDLE open_pipe() {
    for (int i = 0; i < 10; ++i) {
      const std::wstring name = L"\\\\.\\pipe\\discord-ipc-" + std::to_wstring(i);
      HANDLE h = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
      if (h != INVALID_HANDLE_VALUE) return h;
    }
    return nullptr;
  }
  static bool write_frame(HANDLE h, std::uint32_t op, const std::string& json) {
    const std::string f = rpc_frame(op, json);
    DWORD wrote = 0;
    return WriteFile(h, f.data(), static_cast<DWORD>(f.size()), &wrote, nullptr) && wrote == f.size();
  }
  // Reads whatever is waiting without ever blocking.
  static bool pull(HANDLE h, std::string& buf) {
    DWORD avail = 0;
    if (!PeekNamedPipe(h, nullptr, 0, nullptr, &avail, nullptr)) return false;
    while (avail > 0) {
      char tmp[4096];
      DWORD got = 0;
      if (!ReadFile(h, tmp, std::min<DWORD>(avail, sizeof tmp), &got, nullptr) || got == 0) return false;
      buf.append(tmp, got);
      avail -= got;
      if (buf.size() > (1u << 20)) return false;
    }
    return true;
  }

  void run() {
    int attempt = 0;
    while (!stop_) {
      HANDLE h = open_pipe();
      if (!h) {
        set_status(L"Discord isn't running. Waiting for it...");
        nap(5000);
        continue;
      }
      std::string buf;
      bool ready = false;
      bool ok = write_frame(h, 0, "{\"v\":1,\"client_id\":" + json_str(app_id_) + "}");
      for (int w = 0; ok && !ready && !stop_ && w < 100; ++w) {  // up to 5 s for READY
        ok = pull(h, buf);
        while (const auto f = parse_rpc_frame(buf)) {
          buf.erase(0, f->used);
          if (f->op == 1 && f->json.find("READY") != std::string::npos) ready = true;
          else if (f->op == 2) { ok = false; set_status(L"Discord refused the application ID (" + widen(f->json.substr(0, 80)) + L")."); }
        }
        if (!ready) Sleep(50);
      }
      if (!ready || !ok || stop_) {
        CloseHandle(h);
        if (!stop_) { if (status().find(L"refused") == std::wstring::npos) set_status(L"Could not talk to Discord; retrying..."); nap(10000); }
        continue;
      }
      set_status(L"Connected to Discord.");
      { std::lock_guard<std::mutex> l(m_); dirty_ = true; }
      attempt = 0;
      while (!stop_ && ok) {
        ok = pull(h, buf);
        while (const auto f = parse_rpc_frame(buf)) {
          buf.erase(0, f->used);
          if (f->op == 3) write_frame(h, 4, f->json);       // PING -> PONG
          else if (f->op == 2) ok = false;                  // CLOSE
          else if (f->op == 1) note_reply(f->json);
        }
        Activity a;
        bool active = false, send = false;
        {
          std::lock_guard<std::mutex> l(m_);
          if (dirty_) { a = act_; active = active_; dirty_ = false; send = true; }
        }
        if (send && ok) {
          const std::string nonce = "f" + std::to_string(++attempt);
          { std::lock_guard<std::mutex> l(m_); ++sent_; }
          ok = write_frame(h, 1, active ? set_activity_json(a, GetCurrentProcessId(), nonce) : clear_activity_json(GetCurrentProcessId(), nonce));
        }
        Sleep(100);
      }
      if (ok) write_frame(h, 1, clear_activity_json(GetCurrentProcessId(), "bye"));  // leaving: take the status down
      CloseHandle(h);
      if (!stop_) { set_status(L"Lost the connection to Discord; reconnecting..."); nap(3000); }
    }
  }
  static std::wstring widen(const std::string& s) { return furnnet::widen_utf8(s); }
  void note_reply(const std::string& json) {
    std::lock_guard<std::mutex> l(m_);
    reply_ = json.substr(0, 300);
    if (json.find("\"evt\":\"ERROR\"") != std::string::npos) {
      std::string msg = json;
      if (const auto p = json.find("\"message\":\""); p != std::string::npos) msg = json.substr(p + 11, json.find('"', p + 11) - (p + 11));
      status_ = widen("Discord rejected the update: " + msg);
    } else if (json.find("SET_ACTIVITY") != std::string::npos) {
      status_ = L"Connected to Discord; your activity was accepted.";
    }
  }

  std::string app_id_;
  std::thread th_;
  std::atomic<bool> stop_{false};
  std::mutex m_;
  Activity act_;
  bool active_ = false, dirty_ = false;
  int sent_ = 0;
  std::string reply_;
  std::wstring status_;
};

// ---- REST sender for the whisper relay ------------------------------------------------------------------------------------------
class DiscordRest {
 public:
  using Done = std::function<void(const std::string& message_id)>;

  DiscordRest() = default;
  DiscordRest(const DiscordRest&) = delete;
  DiscordRest& operator=(const DiscordRest&) = delete;
  ~DiscordRest() { stop(); }

  /// `channel` empty = talk to the user in a direct message from the bot.
  void start(const std::string& token, const std::string& user_id, const std::string& channel) {
    stop();
    token_ = token;
    user_ = user_id;
    channel_ = channel;
    stop_ = false;
    th_ = std::thread([this] { run(); });
  }
  void stop() {
    if (!th_.joinable()) return;
    { std::lock_guard<std::mutex> l(m_); stop_ = true; }
    cv_.notify_all();
    th_.join();
    jobs_.clear();
  }
  /// Message content only (already escaped). `done` runs on the worker thread with the new message's id.
  void post(const std::string& content, Done done = {}) { push({Job::Post, content, {}, std::move(done)}); }
  void react(const std::string& message_id, const std::string& emoji_url_encoded) { push({Job::React, emoji_url_encoded, message_id, {}}); }
  /// The gateway saw the owner write in a DM: that channel is where replies go.
  void learn_channel(const std::string& id) {
    std::lock_guard<std::mutex> l(m_);
    if (channel_.empty() && dm_.empty()) dm_ = id;
  }
  [[nodiscard]] std::string channel_id() {
    std::lock_guard<std::mutex> l(m_);
    return channel_.empty() ? dm_ : channel_;
  }
  [[nodiscard]] std::string last_error() {
    std::lock_guard<std::mutex> l(m_);
    return error_;
  }

 private:
  struct Job {
    enum Type { Post, React } type = Post;
    std::string text, id;
    Done done;
  };
  void push(Job j) {
    std::lock_guard<std::mutex> l(m_);
    if (!th_.joinable() || jobs_.size() > 50) return;
    jobs_.push_back(std::move(j));
    cv_.notify_one();
  }
  void set_error(const std::string& e) {
    std::lock_guard<std::mutex> l(m_);
    error_ = e;
  }
  furnnet::HttpResult call(const std::string& method, const std::string& path, const std::string& body) {
    const std::string headers = "Authorization: Bot " + token_ + "\r\nContent-Type: application/json\r\nUser-Agent: DiscordBot (https://furnarchy.invalid, 4)";
    auto r = furnnet::http_request(method, "discord.com", "/api/v10" + path, headers, body, 15000);
    if (r.status == 429) {  // rate limited: wait the time Discord asks for (at most 10 s) and try once more
      double wait = 1.0;
      if (const auto j = parse_json(r.body)) if (const Json* ra = j->get("retry_after"); ra && ra->type == Json::Type::Num) wait = ra->num;
      for (int w = 0; w < static_cast<int>(std::min(wait, 10.0) * 1000) && !stop_; w += 100) Sleep(100);
      if (!stop_) r = furnnet::http_request(method, "discord.com", "/api/v10" + path, headers, body, 15000);
    }
    return r;
  }
  std::string resolve_channel() {
    {
      std::lock_guard<std::mutex> l(m_);
      if (!channel_.empty()) return channel_;
      if (!dm_.empty()) return dm_;
    }
    const auto r = call("POST", "/users/@me/channels", "{\"recipient_id\":" + json_str(user_) + "}");
    if (r.status == 200 || r.status == 201) {
      if (const auto j = parse_json(r.body)) {
        const std::string id = j->str_or("id");
        if (!id.empty()) { std::lock_guard<std::mutex> l(m_); dm_ = id; return id; }
      }
    }
    set_error(r.status == 403 ? "Discord won't let the bot message you: share a server with it and allow messages from server members."
                              : "Could not open a message channel with the bot (" + std::to_string(r.status) + ").");
    return {};
  }
  void run() {
    for (;;) {
      Job j;
      {
        std::unique_lock<std::mutex> l(m_);
        cv_.wait(l, [&] { return stop_ || !jobs_.empty(); });
        if (stop_) return;
        j = std::move(jobs_.front());
        jobs_.pop_front();
      }
      const std::string ch = resolve_channel();
      if (ch.empty()) continue;
      if (j.type == Job::Post) {
        const auto r = call("POST", "/channels/" + ch + "/messages", "{\"content\":" + json_str(j.text) + ",\"allowed_mentions\":{\"parse\":[]}}");
        if (r.status == 200 || r.status == 201) {
          set_error("");
          if (j.done) if (const auto js = parse_json(r.body)) j.done(js->str_or("id"));
        } else {
          set_error(r.status == 403 ? "The bot may not post in that channel (check its permissions: View Channel and Send Messages)."
                    : r.status == 404 ? "Discord could not find that channel ID."
                    : r.status == 401 ? "Discord rejected the bot token."
                    : "Discord answered " + std::to_string(r.status) + " when relaying a whisper.");
        }
      } else {
        call("PUT", "/channels/" + ch + "/messages/" + j.id + "/reactions/" + j.text + "/@me", "");
      }
    }
  }

  std::string token_, user_, channel_, dm_, error_;
  std::thread th_;
  std::mutex m_;
  std::condition_variable cv_;
  std::deque<Job> jobs_;
  bool stop_ = false;
};

}  // namespace amp::discord
