#pragma once
// gm scripting for skins. Kept separate so the gm headers stay out of the other translation units.
#include <memory>
#include <string>

#include "fsml.hpp"

namespace furn::win::fsml {

struct Arg {
  enum class Kind { Int, Str, Pos, Elem } kind = Kind::Int;
  int i = 0;
  std::string s;
  Pos p;
  Elem* e = nullptr;
  static Arg Int(long v) { Arg a; a.kind = Kind::Int; a.i = static_cast<int>(v); return a; }
  static Arg Str(std::string v) { Arg a; a.kind = Kind::Str; a.s = std::move(v); return a; }
  static Arg At(Pos v) { Arg a; a.kind = Kind::Pos; a.p = v; return a; }
  static Arg El(Elem* v) { Arg a; a.kind = Kind::Elem; a.e = v; return a; }
};

class Script {
 public:
  /// Compiles and runs `script_file` (a missing file is allowed). `db_file` backs dbOpen()/dbRead()/...
  Script(Skin* skin, SkinHost& host, const std::wstring& script_file, const std::wstring& db_file);
  ~Script();
  /// Calls the global gm function `handler` with `from` as `this`. Returns its integer result (0 if none).
  int call(Elem* from, const char* handler, std::initializer_list<Arg> args = {});
  void tick(unsigned dt);
  /// Used by templates: remembers elements created by construct().
  void push_constructed(Elem* e);

 struct Impl;  // public so the gm callbacks can reach it; defined in the .cpp

 private:
  std::unique_ptr<Impl> impl_;
};

}  // namespace furn::win::fsml
