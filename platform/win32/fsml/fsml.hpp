#pragma once
// FSML: the Furnarchy skin engine. A skin is an XML tree of frames, images and buttons (skin.xml)
// whose behaviour is scripted in gm (skin.gm). This is a C++20 port of the Furnarchy 2 engine with
// GDI+ drawing in place of SDL/FreeImage and a Furnarchy 4 host interface instead of the f2_* API.
#include <windows.h>

#include <cstdint>
#include <initializer_list>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace furn::win::fsml {

struct Pos {
  int x = 0, y = 0;
  friend bool operator==(const Pos&, const Pos&) = default;
};
struct Size {
  int w = 0, h = 0;
};
struct Rect {
  int x = 0, y = 0, w = 0, h = 0;
  [[nodiscard]] bool contains(Pos p) const { return p.x >= x && p.y >= y && p.x < x + w && p.y < y + h; }
};
[[nodiscard]] Rect rect_union(const Rect& a, const Rect& b);
[[nodiscard]] Rect rect_intersect(const Rect& a, const Rect& b);

// ---- images ---------------------------------------------------------------------------------
struct Image {
  void* gp = nullptr;  // GpImage*
  int w = 0, h = 0;
  std::vector<std::uint8_t> pixels;  // premultiplied BGRA backing store (TGA/generated images)
  Image() = default;
  Image(const Image&) = delete;
  Image& operator=(const Image&) = delete;
  ~Image();
};
using ImagePtr = std::shared_ptr<Image>;

/// Loads images relative to the skin folder (TGA decoded here; PNG/BMP/GIF/JPEG through GDI+).
/// A source of the form "gen:<Module name>\..." produces a generated 32x32 module icon.
class ImageCache {
 public:
  explicit ImageCache(std::wstring root) : root_(std::move(root)) {}
  ImagePtr get(const std::string& src);

 private:
  std::wstring root_;
  std::map<std::string, ImagePtr> cache_;
};

// ---- drawing --------------------------------------------------------------------------------
class Canvas {
 public:
  /// `gfx` is a GpGraphics*; (ox, oy) maps skin coordinates to bitmap coordinates; `clip` is in bitmap space.
  Canvas(void* gfx, int ox, int oy, Rect clip);
  void push_viewport(const Rect* vp);
  void pop_viewport();
  /// Copies a (size) region of `img` starting at src_pos to dst_pos (viewport-relative), clipped.
  bool draw_image(const Image& img, Pos src_pos, Pos dst_pos, Size size);

 private:
  struct Vp {
    Pos origin;
    Rect clip;
  };
  void* gfx_;
  std::vector<Vp> stack_;
};

// ---- host services ---------------------------------------------------------------------------
struct ModInfo {
  std::string name, root, thumb;
  int state = 0;  ///< bit 0 = enabled
};
class SkinHost {
 public:
  virtual ~SkinHost() = default;
  virtual std::size_t mod_count() = 0;
  virtual bool mod_info(std::size_t index, ModInfo* out) = 0;
  virtual void mod_enable(std::size_t index, bool on) = 0;
  virtual void mod_touch(std::size_t index) = 0;
  /// Moves the module shown at position `from` to position `to` (the tray's display order).
  virtual void mod_move(std::size_t from, std::size_t to) = 0;
  virtual void speak(const std::string& text, bool error) = 0;
  virtual void command(const std::string& cmd) = 0;
  virtual void show_tip(const std::string& text, Pos mouse) = 0;
  virtual void hide_tip() = 0;
  virtual bool shift_down() = 0;
  virtual void set_cursor(const std::string& name) = 0;
  virtual void invalidate() = 0;  ///< something visible changed
};

class Elem;
class Script;

/// Shared context of one skin instance.
struct Env {
  ImageCache* images = nullptr;
  Script* script = nullptr;
  SkinHost* host = nullptr;
};

// ---- elements --------------------------------------------------------------------------------
enum class Type { Any, Skin, Frame, Button, Image, Template };
using ElemPtr = std::shared_ptr<Elem>;

class Attrs {
 public:
  [[nodiscard]] const std::string* get(std::string_view name) const;
  [[nodiscard]] std::string str(std::string_view name, const std::string& def = {}) const;
  [[nodiscard]] int integer(std::string_view name, int def = 0) const;
  [[nodiscard]] bool has(std::string_view name) const { return get(name) != nullptr; }
  /// An empty value removes the attribute.
  void set(const std::string& name, const std::string& value);

 private:
  std::map<std::string, std::string, std::less<>> m_;
};

class Elem {
 public:
  virtual ~Elem() = default;
  [[nodiscard]] virtual Type type() const = 0;
  [[nodiscard]] virtual Rect rect() const { return {}; }
  [[nodiscard]] virtual const std::string* attr(const std::string&) const { return nullptr; }
  virtual void set_attr(const std::string&, const std::string&) {}
  virtual Elem* find(const std::string&, Type = Type::Any) { return nullptr; }
  virtual bool construct(const std::string&) { return false; }
  virtual bool add_child(ElemPtr, Elem* /*before*/ = nullptr) { return false; }
  [[nodiscard]] virtual ElemPtr clone() const { return nullptr; }
  [[nodiscard]] virtual bool visible() const { return false; }

  // internal plumbing (public so the elements can call each other)
  virtual void set_parent(Elem*) {}
  virtual void draw(Canvas&) {}
  // events that bubble down
  virtual void on_tick(unsigned) {}
  virtual void on_mod_state(unsigned, long) {}
  virtual void on_mouse_over(Pos) {}
  virtual void on_mouse_move(Pos, Pos) {}
  virtual void on_mouse_hover(Pos) {}
  virtual void on_mouse_out(Pos) {}
  virtual void on_mouse_down(Pos, unsigned) {}
  virtual void on_mouse_up(Pos) {}
  virtual void on_mouse_rdown(Pos, unsigned) {}
  virtual void on_mouse_rup(Pos) {}
  virtual void on_dbl_click(Pos) {}
  virtual void on_wheel(Pos, int) {}
  // events that bubble up
  virtual void on_invalidate(Elem*) {}
  virtual void on_show_tip(const std::string&) {}
  virtual void on_hide_tip() {}
};

/// The root of a loaded skin: skin.xml + skin.gm + skin.db.
class Skin final : public Elem {
 public:
  /// Throws std::runtime_error with a readable message if the skin cannot be loaded.
  Skin(const std::wstring& skin_dir, SkinHost& host);
  ~Skin() override;

  [[nodiscard]] Type type() const override { return Type::Skin; }
  [[nodiscard]] Rect rect() const override;
  [[nodiscard]] const std::string* attr(const std::string& n) const override { return attrs_.get(n); }
  void set_attr(const std::string& n, const std::string& v) override { attrs_.set(n, v); }
  bool add_child(ElemPtr child, Elem* before = nullptr) override;
  Elem* find(const std::string& id, Type t = Type::Any) override;
  bool construct(const std::string& id) override;
  [[nodiscard]] bool visible() const override { return attrs_.str("visible", "yes") != "no"; }

  /// Bounding box of everything currently visible, in skin coordinates. w/h = 0 if nothing is shown.
  [[nodiscard]] Rect bounds() const;
  void paint(Canvas& canvas);

  void tick(unsigned dt);
  void mod_state(unsigned mod, long state);
  // Input in skin coordinates. Return true if an element is under the pointer.
  bool mouse_move(Pos p);
  bool mouse_down(Pos p, bool right);
  bool mouse_up(Pos p, bool right);
  bool mouse_dblclick(Pos p);
  bool mouse_wheel(Pos p, int delta);  ///< raw wheel delta (multiples of 120)
  [[nodiscard]] bool hit(Pos p) const;
  [[nodiscard]] bool dirty() const { return dirty_; }
  void clear_dirty() { dirty_ = false; }
  [[nodiscard]] Script* script() { return script_.get(); }

  void on_invalidate(Elem* from) override;
  void on_show_tip(const std::string& tip) override;
  void on_hide_tip() override;

 private:
  struct Component {
    ElemPtr elem;
    Rect rect;
  };
  Elem* child_from_point(Pos p);
  static Pos to_child(const Elem* child, Pos p);

  SkinHost& host_;
  Env env_;
  std::unique_ptr<ImageCache> images_;
  std::unique_ptr<Script> script_;
  Attrs attrs_;
  std::vector<Component> children_;
  bool dirty_ = true;

  struct Mouse {
    Pos pos;
    unsigned flags = 0;
    Elem* target = nullptr;
    unsigned hover_time = 0, repeat_unwind = 0, rep_l = 0, rep_r = 0;
    int wheel_delta = 0;
  } mouse_;
};

}  // namespace furn::win::fsml
