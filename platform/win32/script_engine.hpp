#pragma once
// The GameMonkey scripting engine, a core part of the Furnarchy proxy (not a module).
// The Runtime owns one engine; the Director module drives it through the host API.
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "furn/module_api.h"
#include "furn/pipeline.hpp"

namespace furn::win {

class ScriptEngine {
 public:
  virtual ~ScriptEngine() = default;
  virtual void start() = 0;                                  ///< creates folders, runs autorun scripts
  virtual void stop() = 0;                                   ///< kills everything
  virtual void tick(unsigned ms) = 0;
  virtual void line(Line& l, bool inbound) = 0;              ///< onInbound / onOutbound
  virtual bool command(const std::vector<std::string_view>& argv) = 0;  ///< @script ... and scripts' onCommand
  virtual bool key(unsigned vk, bool shift) = 0;             ///< onChar
  virtual std::string state() = 0;                           ///< "A|name|autorun\nR|id|name\n"
  virtual int script_run(const std::string& name, const std::string& args) = 0;  ///< id, 0 on failure
  virtual int script_kill(const std::string& name_or_id) = 0;                    ///< how many were killed
  virtual void script_autorun(const std::string& name, bool on) = 0;
  virtual std::string scripts_path() = 0;
};

std::unique_ptr<ScriptEngine> make_script_engine(const FurnHost& host, const std::filesystem::path& root);

}  // namespace furn::win
