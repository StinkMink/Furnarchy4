#include "../modules/amp/spice_logic.hpp"
#include "doctest.h"

using namespace amp::spice;

TEST_CASE("spice: websocket handshake") {
  // the example from RFC 6455
  CHECK(accept_key("dGhlIHNhbXBsZSBub25jZQ==") == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
  CHECK(base64(sha1("abc")) == "qZk+NkcGgWq6PiVxeFDCbJzQ2J0=");
  Request r;
  bool bad = false;
  const std::string head = "GET / HTTP/1.1\r\nHost: 127.0.0.1:9090\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nOrigin: https://xpui.app.spotify.com\r\n\r\nEXTRA";
  CHECK(parse_request(head, r, bad) == head.size() - 5);
  bool up = false;
  const std::string resp = handshake_response(r, up);
  CHECK(up);
  CHECK(resp.rfind("HTTP/1.1 101", 0) == 0);
  CHECK(resp.find("Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") != std::string::npos);
  Request plain;
  CHECK(parse_request("GET / HTTP/1.1\r\nHost: x\r\n\r\n", plain, bad) > 0);
  handshake_response(plain, up);
  CHECK_FALSE(up);
  CHECK(parse_request("GET / HTTP/1.1\r\nHost", plain, bad) == 0);
}

TEST_CASE("spice: websocket frames") {
  // "Hello" masked, from RFC 6455
  const unsigned char hello[] = {0x81, 0x85, 0x37, 0xfa, 0x21, 0x3d, 0x7f, 0x9f, 0x4d, 0x51, 0x58};
  FrameReader fr;
  Frame f;
  bool bad = false;
  fr.feed(reinterpret_cast<const char*>(hello), 5);
  CHECK_FALSE(fr.next(f, bad));  // incomplete
  fr.feed(reinterpret_cast<const char*>(hello) + 5, sizeof hello - 5);
  CHECK(fr.next(f, bad));
  CHECK(f.op == 1);
  CHECK(f.payload == "Hello");
  // fragmented: "Hel" + "lo"
  const unsigned char a[] = {0x01, 0x83, 0, 0, 0, 0, 'H', 'e', 'l'};
  const unsigned char b[] = {0x80, 0x82, 0, 0, 0, 0, 'l', 'o'};
  fr.feed(reinterpret_cast<const char*>(a), sizeof a);
  CHECK_FALSE(fr.next(f, bad));
  fr.feed(reinterpret_cast<const char*>(b), sizeof b);
  CHECK(fr.next(f, bad));
  CHECK(f.payload == "Hello");
  const unsigned char ping[] = {0x89, 0x80, 1, 2, 3, 4};
  fr.feed(reinterpret_cast<const char*>(ping), sizeof ping);
  CHECK(fr.next(f, bad));
  CHECK(f.op == 9);
  const unsigned char unmasked[] = {0x81, 0x01, 'x'};
  fr.feed(reinterpret_cast<const char*>(unmasked), sizeof unmasked);
  CHECK_FALSE(fr.next(f, bad));
  CHECK(bad);
  CHECK(make_frame(1, "hi") == std::string("\x81\x02hi"));
}

TEST_CASE("spice: reading the player state") {
  Track t;
  const std::string snap =
      R"({"eventName":"SongChanged","payload":{"playerData":{"item":{"name":"Dear Policeman","uri":"spotify:track:4u7EnebtmKWzUH433cf5Qv","artists":[{"name":"Satanic Steakhouse"},{"name":"Guest é"}],)"
      R"("images":[{"url":"spotify:image:small1","label":"small"},{"url":"spotify:image:big2","label":"xlarge"}],"metadata":{"title":"x"}},"isPaused":false},"isPlaying":true}})";
  CHECK(extract_track(snap, t));
  CHECK(t.title == "Dear Policeman");
  CHECK(t.artist == "Satanic Steakhouse, Guest \xC3\xA9");
  CHECK(t.art_url == "https://i.scdn.co/image/big2");
  CHECK(t.url == "https://open.spotify.com/track/4u7EnebtmKWzUH433cf5Qv");
  CHECK(t.playing);
  const std::string paused = R"({"eventName":"PlayPauseChanged","payload":{"playerData":{"item":{"name":"T","metadata":{"artist_name":"A","image_url":"spotify:image:h"}}},"isPlaying":false}})";
  CHECK(extract_track(paused, t));
  CHECK(t.artist == "A");
  CHECK(t.art_url == "https://i.scdn.co/image/h");
  CHECK(t.url.empty());  // no uri in this one - a local file or anything without a web link
  CHECK_FALSE(t.playing);
  CHECK_FALSE(extract_track(R"({"eventName":"Ping","payload":{"timestamp":1}})", t));
  CHECK_FALSE(extract_track("not json", t));
  CHECK_FALSE(extract_track(R"({"payload":{"playerData":{"item":{"name":""}}}})", t));
  CHECK(image_url("http://evil/x").empty());
  CHECK(image_url("https://i.scdn.co/image/z") == "https://i.scdn.co/image/z");
  CHECK(track_url("spotify:track:abc123") == "https://open.spotify.com/track/abc123");
  CHECK(track_url("spotify:episode:abc123").empty());  // a podcast episode has no track link
  CHECK(track_url("").empty());
}
