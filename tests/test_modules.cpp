#include "doctest.h"
#include "furn/module_registry.hpp"

using namespace furn;

namespace {
struct Fake : ModuleInstance {
  int* enables;
  std::string* log;
  Fake(int* e, std::string* l) : enables(e), log(l) {}
  void on_enable(bool on) override { *enables += on ? 1 : -1; }
  void on_inbound(Line& l) override { *log += "i:" + l.text + ";"; l.text += "+"; }
  void on_outbound(Line& l) override { *log += "o:" + l.text + ";"; }
  bool on_command(const std::vector<std::string>& a) override { return !a.empty() && a[0] == "fake"; }
  void on_tick(std::uint32_t ms) override { *log += "t" + std::to_string(ms) + ";"; }
};
constexpr const char* kUuid = "{01234567-89ab-cdef-0123-456789abcdef}";
}  // namespace

TEST_CASE("uuid parsing") {
  const auto u = Uuid::parse(kUuid);
  REQUIRE(u.has_value());
  CHECK(u->bytes[0] == 0x01);
  CHECK(u->bytes[15] == 0xEF);
  CHECK(u->to_string() == kUuid);
  CHECK(Uuid::parse("01234567-89AB-CDEF-0123-456789ABCDEF") == u);
  CHECK_FALSE(Uuid::parse("nonsense").has_value());
  CHECK_FALSE(Uuid::parse("{01234567-89ab-cdef-0123-456789abcde}").has_value());
}

TEST_CASE("manifest parsing") {
  std::string err;
  auto m = ModuleManifest::parse(std::string("name=AFK\nuuid=") + kUuid + "\nadapter=f2\n", "afk", &err);
  REQUIRE(m.has_value());
  CHECK(m->name == "AFK");
  CHECK(m->adapter == Adapter::Legacy2x);
  CHECK(m->dll == "afk.dll");
  CHECK_FALSE(ModuleManifest::parse("name=x\n", "x", &err).has_value());
  CHECK(err.find("uuid") != std::string::npos);
  CHECK_FALSE(ModuleManifest::parse(std::string("uuid=") + kUuid + "\nadapter=wat\n", "x", &err));
}

TEST_CASE("registry lifecycle and dispatch") {
  int enables = 0;
  std::string log;
  ModuleRegistry reg([&](const ModuleManifest&, std::string&) { return std::make_unique<Fake>(&enables, &log); });
  auto m = ModuleManifest::parse(std::string("name=Fake\nuuid=") + kUuid + "\n", "fake");
  REQUIRE(m);
  CHECK(reg.add(*m));
  CHECK_FALSE(reg.add(*m));  // duplicate
  CHECK_FALSE(reg.is_enabled("fake"));

  Line l;
  l.text = "x";
  reg.dispatch_inbound(l);
  CHECK(log.empty());  // disabled modules see nothing

  CHECK(reg.enable("FAKE"));
  CHECK(enables == 1);
  CHECK(reg.is_enabled(kUuid));  // addressable by uuid too
  reg.dispatch_inbound(l);
  CHECK(l.text == "x+");
  CHECK(reg.dispatch_command({"fake"}));
  CHECK_FALSE(reg.dispatch_command({"nope"}));
  reg.tick(160);
  CHECK(log.find("t160") != std::string::npos);
  CHECK(reg.enabled_folders() == std::vector<std::string>{"fake"});

  CHECK(reg.disable("fake"));
  CHECK(enables == 0);
  CHECK_FALSE(reg.disable("fake"));
}

TEST_CASE("registry reports load failures") {
  ModuleRegistry reg([](const ModuleManifest&, std::string& e) -> std::unique_ptr<ModuleInstance> {
    e = "boom";
    return nullptr;
  });
  auto m = ModuleManifest::parse(std::string("uuid=") + kUuid + "\n", "bad");
  REQUIRE(m);
  reg.add(*m);
  std::string err;
  CHECK_FALSE(reg.enable("bad", &err));
  CHECK(err == "boom");
  CHECK_FALSE(reg.enable("nosuch", &err));
}

TEST_CASE("chatbox dispatch can block, player menu is delivered") {
  struct Blocker : ModuleInstance {
    std::string menu;
    void on_enable(bool) override {}
    void on_inbound(Line&) override {}
    void on_outbound(Line&) override {}
    bool on_command(const std::vector<std::string>&) override { return false; }
    void on_tick(std::uint32_t) override {}
    bool on_chatbox(const char* l) override { return std::string(l) == "spam"; }
    void on_player_menu(const char* n) override { menu = n; }
  };
  Blocker* raw = nullptr;
  ModuleRegistry reg([&](const ModuleManifest&, std::string&) {
    auto b = std::make_unique<Blocker>();
    raw = b.get();
    return b;
  });
  auto m = ModuleManifest::parse(std::string("uuid=") + kUuid + "\n", "blk");
  reg.add(*m);
  CHECK_FALSE(reg.dispatch_chatbox("spam"));  // not enabled yet
  REQUIRE(reg.enable("blk"));
  CHECK(reg.dispatch_chatbox("spam"));
  CHECK_FALSE(reg.dispatch_chatbox("ham"));
  reg.dispatch_player_menu("Bob");
  CHECK(raw->menu == "Bob");
}

#include <fstream>

#include "furn/module_verify.hpp"
#include "furn/sha256.hpp"

TEST_CASE("sha256 known answers") {
  CHECK(furn::sha256_hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  CHECK(furn::sha256_hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  CHECK(furn::sha256_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
  furn::Sha256 h;  // the million-'a' vector, fed in odd-sized pieces
  const std::string chunk(1237, 'a');
  std::size_t left = 1000000;
  while (left) { const auto n = std::min(left, chunk.size()); h.update(chunk.data(), n); left -= n; }
  CHECK(h.hex() == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

TEST_CASE("module files are checked against the release checksums") {
  namespace fs = std::filesystem;
  const fs::path root = fs::temp_directory_path() / "furn_modverify_test";
  fs::remove_all(root);
  fs::create_directories(root / "amp");
  const auto put = [&](const char* n, const std::string& s) { std::ofstream(root / "amp" / n, std::ios::binary) << s; };
  put("amp.dll", "real module bytes");
  put("helper.exe", "helper");
  const auto list = [&](const std::string& dll_hash) {
    std::ofstream(root / "amp" / "module.sha256") << dll_hash << "  amp.dll\n" << furn::sha256_hex("helper") << " *helper.exe\n";
  };
  const fs::path trusted = root / "trusted.txt";
  list(furn::sha256_hex("real module bytes"));
  CHECK(furn::verify_module(root / "amp", "amp.dll", trusted).trust == furn::ModuleTrust::Verified);
  put("helper.exe", "swapped");  // a listed side file was changed
  const auto bad = furn::verify_module(root / "amp", "amp.dll", trusted);
  CHECK(bad.trust == furn::ModuleTrust::Modified);
  CHECK(bad.file == "helper.exe");
  put("helper.exe", "helper");
  put("amp.dll", "patched");
  CHECK(furn::verify_module(root / "amp", "amp.dll", trusted).trust == furn::ModuleTrust::Modified);
  // a module that is not on any list is Unlisted until the user trusts that exact file
  fs::create_directories(root / "mine");
  std::ofstream(root / "mine" / "mine.dll", std::ios::binary) << "my own build";
  CHECK(furn::verify_module(root / "mine", "mine.dll", trusted).trust == furn::ModuleTrust::Unlisted);
  CHECK(furn::trust_module(root / "mine", "mine.dll", trusted));
  CHECK(furn::verify_module(root / "mine", "mine.dll", trusted).trust == furn::ModuleTrust::Trusted);
  std::ofstream(root / "mine" / "mine.dll", std::ios::binary) << "my own build, edited";
  CHECK(furn::verify_module(root / "mine", "mine.dll", trusted).trust == furn::ModuleTrust::Unlisted);  // approval is for that exact file
  fs::remove_all(root);
}
