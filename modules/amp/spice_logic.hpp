#pragma once
// Spicetify source for Amp. The "Connect API" Spicetify extension (github.com/tobfd/spicetify-connect-api) runs inside Spotify and
// connects out to a WebSocket server (default ws://127.0.0.1:9090), sending a full player-state snapshot as JSON on every change
// (InitialState, SongChanged, PlayPauseChanged, ...). So Amp has to be the WebSocket server. This header holds the platform
// independent parts: HTTP upgrade handshake (SHA-1 + base64), WebSocket framing, a small JSON reader and the track extraction.
// The sockets and the thread live in spice_server.hpp.
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace amp::spice {

inline constexpr unsigned short kDefaultPort = 9090;
inline constexpr std::size_t kMaxText = 200;
inline constexpr std::size_t kMaxMessage = 1u << 20;

// ---- HTTP (only what the upgrade needs) ----------------------------------------------------------------------------
struct Request {
  std::string method, path;
  std::vector<std::pair<std::string, std::string>> headers;  // names lower-cased
  [[nodiscard]] std::string header(const std::string& name) const {
    for (const auto& [k, v] : headers) if (k == name) return v;
    return {};
  }
};

/// Parses a request head ("GET / HTTP/1.1 ... \r\n\r\n") from the front of `buf`. Returns bytes used, 0 if incomplete.
inline std::size_t parse_request(const std::string& buf, Request& r, bool& bad) {
  bad = false;
  const auto end = buf.find("\r\n\r\n");
  if (end == std::string::npos) {
    if (buf.size() > 16384) bad = true;
    return 0;
  }
  const std::string head = buf.substr(0, end);
  const auto eol = head.find("\r\n");
  const std::string line = head.substr(0, eol);
  const auto sp1 = line.find(' ');
  const auto sp2 = line.rfind(' ');
  if (sp1 == std::string::npos || sp2 == sp1) { bad = true; return 0; }
  r = Request{};
  r.method = line.substr(0, sp1);
  r.path = line.substr(sp1 + 1, sp2 - sp1 - 1);
  std::size_t pos = eol == std::string::npos ? head.size() : eol + 2;
  while (pos < head.size()) {
    auto next = head.find("\r\n", pos);
    if (next == std::string::npos) next = head.size();
    const std::string h = head.substr(pos, next - pos);
    pos = next + 2;
    const auto colon = h.find(':');
    if (colon == std::string::npos) continue;
    std::string k = h.substr(0, colon), v = h.substr(colon + 1);
    for (auto& c : k) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.erase(v.begin());
    while (!v.empty() && (v.back() == ' ' || v.back() == '\t')) v.pop_back();
    r.headers.emplace_back(std::move(k), std::move(v));
  }
  return end + 4;
}

// ---- SHA-1 / base64 (for Sec-WebSocket-Accept) ---------------------------------------------------------------------
inline std::string sha1(const std::string& data) {
  std::uint32_t h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
  std::string m = data;
  const std::uint64_t bits = static_cast<std::uint64_t>(data.size()) * 8;
  m += static_cast<char>(0x80);
  while (m.size() % 64 != 56) m += '\0';
  for (int i = 7; i >= 0; --i) m += static_cast<char>((bits >> (i * 8)) & 0xFF);
  const auto rol = [](std::uint32_t v, int n) { return (v << n) | (v >> (32 - n)); };
  for (std::size_t off = 0; off < m.size(); off += 64) {
    std::uint32_t w[80];
    for (int i = 0; i < 16; ++i) {
      w[i] = (static_cast<std::uint32_t>(static_cast<unsigned char>(m[off + static_cast<std::size_t>(i) * 4])) << 24) |
             (static_cast<std::uint32_t>(static_cast<unsigned char>(m[off + static_cast<std::size_t>(i) * 4 + 1])) << 16) |
             (static_cast<std::uint32_t>(static_cast<unsigned char>(m[off + static_cast<std::size_t>(i) * 4 + 2])) << 8) |
             static_cast<std::uint32_t>(static_cast<unsigned char>(m[off + static_cast<std::size_t>(i) * 4 + 3]));
    }
    for (int i = 16; i < 80; ++i) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; ++i) {
      std::uint32_t f, k;
      if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999u; }
      else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1u; }
      else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
      else { f = b ^ c ^ d; k = 0xCA62C1D6u; }
      const std::uint32_t t = rol(a, 5) + f + e + k + w[i];
      e = d; d = c; c = rol(b, 30); b = a; a = t;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
  }
  std::string out;
  for (const std::uint32_t v : h) for (int i = 3; i >= 0; --i) out += static_cast<char>((v >> (i * 8)) & 0xFF);
  return out;
}

inline std::string base64(const std::string& in) {
  static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string o;
  for (std::size_t i = 0; i < in.size(); i += 3) {
    const std::uint32_t v = (static_cast<std::uint32_t>(static_cast<unsigned char>(in[i])) << 16) |
                            (i + 1 < in.size() ? static_cast<std::uint32_t>(static_cast<unsigned char>(in[i + 1])) << 8 : 0u) |
                            (i + 2 < in.size() ? static_cast<std::uint32_t>(static_cast<unsigned char>(in[i + 2])) : 0u);
    o += tbl[(v >> 18) & 63];
    o += tbl[(v >> 12) & 63];
    o += i + 1 < in.size() ? tbl[(v >> 6) & 63] : '=';
    o += i + 2 < in.size() ? tbl[v & 63] : '=';
  }
  return o;
}

inline std::string accept_key(const std::string& client_key) { return base64(sha1(client_key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11")); }

/// The reply to a WebSocket upgrade request, or a plain "this is a WebSocket port" page for anything else.
inline std::string handshake_response(const Request& r, bool& upgraded) {
  upgraded = false;
  std::string up = r.header("upgrade");
  for (auto& c : up) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  const std::string key = r.header("sec-websocket-key");
  if (up != "websocket" || key.empty()) {
    const std::string body = "Amp is listening for the Spicetify Connect API extension.\n";
    return "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
  }
  upgraded = true;
  return "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " + accept_key(key) + "\r\n\r\n";
}

// ---- WebSocket frames ------------------------------------------------------------------------------------------------
struct Frame {
  int op = 0;  // 1 text, 2 binary, 8 close, 9 ping, 10 pong
  std::string payload;
};

inline std::string make_frame(int op, const std::string& payload) {
  std::string f;
  f += static_cast<char>(0x80 | (op & 0x0F));
  if (payload.size() < 126) f += static_cast<char>(payload.size());
  else if (payload.size() < 65536) { f += static_cast<char>(126); f += static_cast<char>(payload.size() >> 8); f += static_cast<char>(payload.size() & 0xFF); }
  else { f += static_cast<char>(127); for (int i = 7; i >= 0; --i) f += static_cast<char>((static_cast<std::uint64_t>(payload.size()) >> (i * 8)) & 0xFF); }
  return f + payload;
}

/// Collects bytes from a client and hands back whole messages (fragments are joined; control frames come through as they are).
class FrameReader {
 public:
  void feed(const char* d, std::size_t n) { buf_.append(d, n); }
  /// Returns true and fills `out` when a message is ready. `bad` is set for a protocol error or an oversized message.
  bool next(Frame& out, bool& bad) {
    bad = false;
    for (;;) {
      if (buf_.size() < 2) return false;
      const auto b0 = static_cast<unsigned char>(buf_[0]), b1 = static_cast<unsigned char>(buf_[1]);
      const bool fin = (b0 & 0x80) != 0;
      const int op = b0 & 0x0F;
      const bool masked = (b1 & 0x80) != 0;
      std::uint64_t len = b1 & 0x7F;
      std::size_t pos = 2;
      if (len == 126) {
        if (buf_.size() < 4) return false;
        len = (static_cast<std::uint64_t>(static_cast<unsigned char>(buf_[2])) << 8) | static_cast<unsigned char>(buf_[3]);
        pos = 4;
      } else if (len == 127) {
        if (buf_.size() < 10) return false;
        len = 0;
        for (int i = 0; i < 8; ++i) len = (len << 8) | static_cast<unsigned char>(buf_[2 + static_cast<std::size_t>(i)]);
        pos = 10;
      }
      if (len > kMaxMessage || !masked) { bad = true; return false; }  // browsers always mask
      if (buf_.size() < pos + 4 + len) return false;
      unsigned char key[4];
      for (std::size_t i = 0; i < 4; ++i) key[i] = static_cast<unsigned char>(buf_[pos + i]);
      pos += 4;
      std::string payload = buf_.substr(pos, static_cast<std::size_t>(len));
      for (std::size_t i = 0; i < payload.size(); ++i) payload[i] = static_cast<char>(static_cast<unsigned char>(payload[i]) ^ key[i % 4]);
      buf_.erase(0, pos + static_cast<std::size_t>(len));
      if (op >= 8) { out.op = op; out.payload = std::move(payload); return true; }
      if (op != 0) msg_op_ = op;
      msg_ += payload;
      if (msg_.size() > kMaxMessage) { bad = true; return false; }
      if (fin) { out.op = msg_op_; out.payload = std::move(msg_); msg_.clear(); return true; }
    }
  }

 private:
  std::string buf_, msg_;
  int msg_op_ = 1;
};

// ---- a small JSON reader ---------------------------------------------------------------------------------------------
inline void put_utf8(std::string& o, unsigned cp) {
  if (cp < 0x80) o += static_cast<char>(cp);
  else if (cp < 0x800) { o += static_cast<char>(0xC0 | (cp >> 6)); o += static_cast<char>(0x80 | (cp & 0x3F)); }
  else if (cp < 0x10000) { o += static_cast<char>(0xE0 | (cp >> 12)); o += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); o += static_cast<char>(0x80 | (cp & 0x3F)); }
  else { o += static_cast<char>(0xF0 | (cp >> 18)); o += static_cast<char>(0x80 | ((cp >> 12) & 0x3F)); o += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); o += static_cast<char>(0x80 | (cp & 0x3F)); }
}

struct Json {
  enum class T { Null, Bool, Num, Str, Arr, Obj } t = T::Null;
  bool b = false;
  double n = 0;
  std::string s;
  std::vector<Json> a;
  std::vector<std::pair<std::string, Json>> o;
  [[nodiscard]] const Json* get(const std::string& key) const {
    if (t != T::Obj) return nullptr;
    for (const auto& [k, v] : o) if (k == key) return &v;
    return nullptr;
  }
  [[nodiscard]] std::string str() const { return t == T::Str ? s : std::string(); }
};

namespace detail {
struct Reader {
  const std::string& s;
  std::size_t p = 0;
  int depth = 0;
  void ws() { while (p < s.size() && (s[p] == ' ' || s[p] == '\t' || s[p] == '\n' || s[p] == '\r')) ++p; }
  unsigned hex4() {
    unsigned v = 0;
    for (int k = 0; k < 4; ++k) {
      if (p >= s.size()) return v;
      const char c = s[p++];
      v = v * 16 + static_cast<unsigned>(c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 0);
    }
    return v;
  }
  bool string(std::string& o) {
    if (p >= s.size() || s[p] != '"') return false;
    ++p;
    while (p < s.size() && s[p] != '"') {
      char c = s[p++];
      if (c != '\\') { o += c; continue; }
      if (p >= s.size()) return false;
      c = s[p++];
      switch (c) {
        case 'n': case 't': case 'r': case 'b': case 'f': o += ' '; break;
        case 'u': {
          unsigned cp = hex4();
          if (cp >= 0xD800 && cp < 0xDC00 && p + 1 < s.size() && s[p] == '\\' && s[p + 1] == 'u') {
            const std::size_t save = p;
            p += 2;
            const unsigned lo = hex4();
            if (lo >= 0xDC00 && lo < 0xE000) cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); else p = save;
          }
          put_utf8(o, cp);
          break;
        }
        default: o += c; break;
      }
    }
    if (p >= s.size()) return false;
    ++p;
    return true;
  }
  bool value(Json& j) {
    if (++depth > 40) return false;
    ws();
    if (p >= s.size()) return false;
    bool ok = false;
    const char c = s[p];
    if (c == '"') { j.t = Json::T::Str; ok = string(j.s); }
    else if (c == '{') {
      j.t = Json::T::Obj;
      ++p;
      ws();
      if (p < s.size() && s[p] == '}') { ++p; ok = true; }
      else {
        for (;;) {
          ws();
          std::string k;
          if (!string(k)) break;
          ws();
          if (p >= s.size() || s[p] != ':') break;
          ++p;
          Json v;
          if (!value(v)) break;
          j.o.emplace_back(std::move(k), std::move(v));
          ws();
          if (p < s.size() && s[p] == ',') { ++p; continue; }
          if (p < s.size() && s[p] == '}') { ++p; ok = true; }
          break;
        }
      }
    } else if (c == '[') {
      j.t = Json::T::Arr;
      ++p;
      ws();
      if (p < s.size() && s[p] == ']') { ++p; ok = true; }
      else {
        for (;;) {
          Json v;
          if (!value(v)) break;
          j.a.push_back(std::move(v));
          ws();
          if (p < s.size() && s[p] == ',') { ++p; continue; }
          if (p < s.size() && s[p] == ']') { ++p; ok = true; }
          break;
        }
      }
    } else if (s.compare(p, 4, "true") == 0) { j.t = Json::T::Bool; j.b = true; p += 4; ok = true; }
    else if (s.compare(p, 5, "false") == 0) { j.t = Json::T::Bool; j.b = false; p += 5; ok = true; }
    else if (s.compare(p, 4, "null") == 0) { p += 4; ok = true; }
    else {
      char* end = nullptr;
      j.n = std::strtod(s.c_str() + p, &end);
      const auto used = static_cast<std::size_t>(end - (s.c_str() + p));
      if (used > 0) { j.t = Json::T::Num; p += used; ok = true; }
    }
    --depth;
    return ok;
  }
};
}  // namespace detail

inline bool parse_json(const std::string& text, Json& out) {
  detail::Reader r{text};
  out = Json{};
  return r.value(out);
}

// ---- the track -------------------------------------------------------------------------------------------------------
struct Track {
  std::string title, artist, art_url, url;  // UTF-8; url = the track's open.spotify.com link, "" if not known
  bool playing = true;
};

/// Spotify images come as "spotify:image:<hash>"; the picture itself lives at i.scdn.co.
inline std::string image_url(const std::string& u) {
  if (u.rfind("spotify:image:", 0) == 0) return "https://i.scdn.co/image/" + u.substr(14);
  if (u.rfind("https://", 0) == 0) return u;
  return {};
}

/// A Spotify URI ("spotify:track:<id>") as a plain web link anyone can open; "" for anything else (local files,
/// podcast episodes with no such id, or an already-empty uri).
inline std::string track_url(const std::string& uri) {
  if (uri.rfind("spotify:track:", 0) == 0) return "https://open.spotify.com/track/" + uri.substr(14);
  return {};
}

inline std::string clip(std::string s) {
  if (s.size() > kMaxText) s.resize(kMaxText);
  return s;
}

/// Reads one message from the extension. Every event except Ping carries a full snapshot in payload.playerData (Spicetify.Player.data).
inline bool extract_track(const std::string& msg, Track& t) {
  Json root;
  if (!parse_json(msg, root) || root.t != Json::T::Obj) return false;
  const Json* payload = root.get("payload");
  if (!payload) return false;
  const Json* pd = payload->get("playerData");
  if (!pd || pd->t != Json::T::Obj) return false;
  const Json* item = pd->get("item");
  if (!item || item->t != Json::T::Obj) return false;
  const Json* meta = item->get("metadata");
  Track r;
  r.title = item->get("name") ? item->get("name")->str() : std::string();
  if (r.title.empty() && meta && meta->get("title")) r.title = meta->get("title")->str();
  if (const Json* artists = item->get("artists"); artists && artists->t == Json::T::Arr) {
    for (const auto& a : artists->a) {
      const Json* n = a.get("name");
      if (n && !n->str().empty()) r.artist += (r.artist.empty() ? "" : ", ") + n->str();
    }
  }
  if (r.artist.empty() && meta && meta->get("artist_name")) r.artist = meta->get("artist_name")->str();
  std::string uri = item->get("uri") ? item->get("uri")->str() : std::string();
  if (uri.empty() && meta && meta->get("uri")) uri = meta->get("uri")->str();
  r.url = track_url(uri);
  // the biggest picture available
  const auto pick_image = [&]() -> std::string {
    std::string best;
    if (const Json* imgs = item->get("images"); imgs && imgs->t == Json::T::Arr) {
      for (const char* label : {"xlarge", "large", "standard", "small"})
        for (const auto& im : imgs->a) {
          const Json* l = im.get("label");
          const Json* u = im.get("url");
          if (l && u && l->str() == label && !image_url(u->str()).empty()) return image_url(u->str());
        }
      for (const auto& im : imgs->a) if (const Json* u = im.get("url"); u && best.empty()) best = image_url(u->str());
    }
    if (!best.empty()) return best;
    if (meta) for (const char* k : {"image_xlarge_url", "image_large_url", "image_url"})
      if (const Json* u = meta->get(k); u && !image_url(u->str()).empty()) return image_url(u->str());
    if (const Json* alb = item->get("album")) if (const Json* imgs = alb->get("images"); imgs && imgs->t == Json::T::Arr)
      for (const auto& im : imgs->a) if (const Json* u = im.get("url"); u && !image_url(u->str()).empty()) return image_url(u->str());
    return {};
  };
  r.art_url = pick_image();
  if (const Json* ip = payload->get("isPlaying"); ip && ip->t == Json::T::Bool) r.playing = ip->b;
  else if (const Json* paused = pd->get("isPaused"); paused && paused->t == Json::T::Bool) r.playing = !paused->b;
  r.title = clip(r.title);
  r.artist = clip(r.artist);
  if (r.title.empty()) return false;
  t = r;
  return true;
}

}  // namespace amp::spice
