#include <cstring>

#include "doctest.h"
#include "furn/command_dispatcher.hpp"
#include "furn/crc32.hpp"
#include "furn/events.hpp"
#include "furn/ini.hpp"
#include "furn/line_buffer.hpp"
#include "furn/text.hpp"

using namespace furn;

TEST_CASE("crc32 known vectors") {
  CHECK(crc32(std::string_view("123456789")) == 0xCBF43926u);
  CHECK(crc32(std::string_view("")) == 0u);
  Crc32 c;
  c.update(std::string_view("1234"));
  c.update(std::string_view("56789"));
  CHECK(c.value() == 0xCBF43926u);
}

TEST_CASE("ini parsing") {
  const auto ini = IniFile::parse(
      "# comment\n; also comment\nName = \"Bob\"\nCRC32=23677FF0\n[Sec]\nflag=yes\nnum=42\n");
  CHECK(ini.get("name") == "Bob");
  CHECK(ini.get("NAME") == "Bob");
  CHECK(ini.get_hex("crc32") == 0x23677FF0u);
  CHECK(ini.get_bool("flag", "sec") == true);
  CHECK(ini.get_int("num", "SEC") == 42);
  CHECK_FALSE(ini.get("missing").has_value());
  CHECK(ini.get_or("missing", "dflt") == "dflt");
  CHECK_FALSE(ini.get("flag").has_value());  // section-scoped
}

TEST_CASE("text helpers") {
  CHECK(text::to_lower("AbC") == "abc");
  CHECK(text::iequals("Hello", "hELLO"));
  CHECK_FALSE(text::iequals("a", "ab"));
  CHECK(text::istarts_with("@AFK now", "@afk"));
  CHECK(text::trim("  x \t") == "x");
  const auto a = text::split_args("one 'two three' \"four five\" six\\ seven");
  REQUIRE(a.size() == 4);
  CHECK(a[0] == "one");
  CHECK(a[1] == "two three");
  CHECK(a[2] == "four five");
  CHECK(a[3] == "six seven");
  CHECK(text::escape_markup("<b>") == "&lt;b&gt;");
  CHECK(text::strip_markup("a<b>c</b>d") == "acd");
  CHECK(text::clip_line("abc\r\ndef") == "abc");
}

TEST_CASE("line buffer frames lines across pushes") {
  LineBuffer lb;
  lb.push("ab");
  CHECK_FALSE(lb.pop_line().has_value());
  lb.push("c\r\nde");
  CHECK(lb.pop_line() == "abc");
  CHECK_FALSE(lb.pop_line().has_value());
  lb.push("f\n\n");
  CHECK(lb.pop_line() == "def");
  CHECK(lb.pop_line() == "");
  CHECK_FALSE(lb.pop_line().has_value());
}

TEST_CASE("line buffer splits runaway lines") {
  LineBuffer lb(8);
  lb.push(std::string(20, 'x'));
  const auto l = lb.pop_line();
  REQUIRE(l.has_value());
  CHECK(l->size() <= 8);
  CHECK(lb.take_overflow_flag());
  CHECK_FALSE(lb.take_overflow_flag());
}

TEST_CASE("byte queue") {
  ByteQueue q;
  q.push("hello world");
  CHECK(q.peek(5) == "hello");
  CHECK(q.pop(6) == "hello ");
  CHECK(q.size() == 5);
  q.consume(5);
  CHECK(q.empty());
}

TEST_CASE("signal/connection") {
  Signal<int> s;
  int total = 0;
  {
    auto c1 = s.connect([&](int v) { total += v; });
    auto c2 = s.connect([&](int v) { total += v * 10; });
    s.emit(1);
    CHECK(total == 11);
    c2.disconnect();
    s.emit(1);
    CHECK(total == 12);
  }
  s.emit(1);
  CHECK(total == 12);
  CHECK(s.slot_count() == 0);
}

TEST_CASE("signal: self-disconnect during emit") {
  Signal<> s;
  int n = 0;
  Connection c;
  c = s.connect([&] { ++n; c.disconnect(); });
  s.emit();
  s.emit();
  CHECK(n == 1);
}

TEST_CASE("command dispatcher") {
  CommandDispatcher d;
  int hits = 0;
  std::vector<std::string> seen;
  const auto id = d.add("Afk", [&](const CommandDispatcher::Args& a) { ++hits; seen = a; return true; });
  CHECK(d.dispatch("afk away 'be right back'"));
  CHECK(hits == 1);
  REQUIRE(seen.size() == 3);
  CHECK(seen[2] == "be right back");
  CHECK_FALSE(d.dispatch("other"));
  CHECK(d.remove(id));
  CHECK_FALSE(d.dispatch("afk"));
}

TEST_CASE("speech classification") {
  using K = CommandDispatcher::SpeechClass::Kind;
  CHECK(CommandDispatcher::classify_speech("hello", "@").kind == K::Plain);
  const auto c = CommandDispatcher::classify_speech("@afk", "@");
  CHECK(c.kind == K::Command);
  CHECK(c.payload == "afk");
  const auto e = CommandDispatcher::classify_speech("@@hi", "@");
  CHECK(e.kind == K::EscapedSpeech);
  CHECK(e.payload == "@hi");
}

TEST_CASE("wire speech classification (client sends speech as \"message)") {
  using K = CommandDispatcher::SpeechClass::Kind;
  const auto c = CommandDispatcher::classify_wire_line("\"@furn", "@");
  CHECK(c.kind == K::Command);
  CHECK(c.payload == "furn");
  const auto e = CommandDispatcher::classify_wire_line("\"@@hi", "@");
  CHECK(e.kind == K::EscapedSpeech);
  CHECK(e.payload == "\"@hi");
  CHECK(CommandDispatcher::classify_wire_line("\"hello", "@").kind == K::Plain);
  CHECK(CommandDispatcher::classify_wire_line("@furn", "@").kind == K::Command);  // tolerant: unquoted
  CHECK(CommandDispatcher::classify_wire_line("@@hi", "@").payload == "@hi");
  CHECK(CommandDispatcher::classify_wire_line("wh bob @x", "@").kind == K::Plain);
}

#include "furn/url_redact.hpp"
TEST_CASE("web log addresses hide secrets") {
  using furn::redact_url;
  CHECK(redact_url("/dreams/12345.fdz") == "/dreams/12345.fdz");
  CHECK(redact_url("/a?id=5&name=bob") == "/a?id=5&name=bob");
  CHECK(redact_url("/a?token=abc&x=1") == "/a?token=<hidden>&x=1");
  CHECK(redact_url("/a?x=AbCdEfGhIjKlMnOpQrStUvWx1234") == "/a?x=<hidden>");
  CHECK(redact_url("/session/AbCdEfGhIjKlMnOpQrStUvWx1234/info") == "/session/<hidden>/info");
  CHECK(redact_url("/img/AbCdEfGhIjKlMnOpQrStUvWx1234.png") == "/img/AbCdEfGhIjKlMnOpQrStUvWx1234.png");  // a file name, not a key
  CHECK(redact_url("/plain/words/only") == "/plain/words/only");
}
