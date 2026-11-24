#pragma once
// The Furnarchy skin host: runs the FSML skin engine (skin.xml + skin.gm) in a layered overlay
// window that stays glued to the Furcadia client window.
#include <windows.h>

#include <memory>
#include <string>
#include <vector>

#include "fsml/fsml.hpp"

namespace furn::win {

class Runtime;

class SkinWindow final : private fsml::SkinHost {
 public:
  explicit SkinWindow(Runtime& rt);
  ~SkinWindow() override;
  /// Slow path from the runtime timer: creates the window and skin, tracks the client window.
  void on_timer();
  /// Fast path (own 30 ms timer): script ticks, module-state events, redraw, follow the client.
  void pump();
  /// Keeps the overlay glued to the client window (also called from a window-move hook).
  void follow();
  /// Mouse wheel over the skin. Returns true if the skin consumed it.
  bool wheel(int delta, POINT screen_pt);

 private:
  // fsml::SkinHost
  std::size_t mod_count() override;
  bool mod_info(std::size_t index, fsml::ModInfo* out) override;
  void mod_enable(std::size_t index, bool on) override;
  void mod_touch(std::size_t index) override;
  void mod_move(std::size_t from, std::size_t to) override;
  void speak(const std::string& text, bool error) override;
  void command(const std::string& cmd) override;
  void show_tip(const std::string& text, fsml::Pos mouse) override;
  void hide_tip() override;
  bool shift_down() override;
  void set_cursor(const std::string&) override {}
  void invalidate() override {}

  /// Tray order: display position -> index into the registry's manifest list. Saved in skin/module_order.txt.
  void sync_order();
  std::size_t real_index(std::size_t display);
  void save_order();
  bool ensure_window();
  void load_config();
  HWND find_client() const;
  int shift_x() const;
  fsml::Pos to_skin(POINT client_pt) const;
  void render();
  static LRESULT CALLBACK wnd_proc(HWND, UINT, WPARAM, LPARAM);
  static LRESULT CALLBACK move_hook(int, WPARAM, LPARAM);
  LRESULT handle(HWND, UINT, WPARAM, LPARAM);

  Runtime& rt_;
  std::unique_ptr<fsml::Skin> skin_;
  HWND hwnd_ = nullptr;
  HWND owner_ = nullptr;
  HWND tip_ = nullptr;
  HHOOK hook_ = nullptr;
  UINT_PTR fast_timer_ = 0;
  std::string skin_name_ = "ferret";
  bool anchor_right_ = true;
  int base_width_ = 640;
  bool failed_ = false;
  bool visible_ = false;
  bool tracking_ = false;
  bool in_follow_ = false;
  DWORD last_pump_ = 0;
  std::vector<int> mod_states_;
  std::vector<std::size_t> disp_;
  std::vector<std::string> order_;
  std::size_t disp_for_ = static_cast<std::size_t>(-1);
  bool order_loaded_ = false;
  int nudge_ = 0;
  fsml::Rect bounds_{};
  POINT win_pos_{-32000, -32000};
  RECT last_client_{0, 0, 0, 0};
};

}  // namespace furn::win
