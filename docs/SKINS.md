# Making a Furnarchy skin

A skin is a folder that decides how the on-screen **module tray** looks and behaves. Skins use the same
format as Furnarchy 2 (a `skin.xml` for the layout and a `skin.gm` script, written in GameMonkey), so older skins
mostly work as they are.

## Quick start

1. Copy `skin\_template` to `skin\mine` (any name).
2. In `skin\skin.ini` set `skin=mine`.
3. Edit the pictures and the two files, then restart the client. Skins are read at start-up.
4. If something is wrong, the chat box says *Skin 'mine' could not be loaded* and `furnarchy.log` has the reason
   (an XML mistake, or a script line that did not compile).

Skins that come with Furnarchy 4:

| Skin | What it is |
|---|---|
| `ferret` | The default. The Fat layout with ferret artwork. |
| `fat` | The original look. 6 modules per row (change it with `perRow` on the `modlist` frame in `skin.xml`), extra rows only when needed, drag a module to move it. |
| `old` | The classic small tray (4 modules, scroll arrows). Choose it with `skin=old`. |
| `_template` | A small, commented, working skin to copy. |

## skin.ini

```
skin=ferret       # folder name under skin\
anchor=right      # right: keep the same distance from the right edge when the window is wider; left: stay put
base_width=640    # the client width your coordinates were laid out for
```

## Files in a skin folder

* `skin.xml` — the elements (frames, images, buttons) and which script function handles which event.
* `skin.gm` — the script.
* Pictures: `.tga` (32-bit, with transparency) or anything Windows can load (`.png`, `.bmp`...).
* `skin.db` — optional; the script can store small values here (see `dbRead` / `dbWrite`). The Fat skin remembers
  where you dragged the icon.
* A module can have its own picture: `thumb.png` (or `icon.png`, `thumb.bmp`, `thumb.tga`) in its folder, 32 x 32.
  Modules without one get a coloured letter icon.

## skin.xml

```xml
<skin onLoad="onLoad">
  <frame id="modlist" x="300" y="16" visible="no"> ... </frame>
  <button id="icon" x="590" y="20" height="36" scrollY="36" src="icon.tga" onMouseClick="onIconClick"/>
</skin>
```

Elements: `skin` (the root), `frame` (a group; children move with it), `image`, `button` and `template`
(a frame that is not shown until the script builds copies of it with `construct`).

Attributes (all optional):

| Attribute | Meaning |
|---|---|
| `id` | A name the script can look up with `elemFind("id")`. |
| `x`, `y` | Position inside the parent (pixels). |
| `width`, `height` | Size. Images and buttons use the picture's size if you leave these out. |
| `src` | The picture file. |
| `scrollX`, `scrollY` | Which part of the picture to show. This is how one file holds several looks (on/off, up/over/down). |
| `visible` | `yes` or `no`. |
| `tip` | Tooltip text. |

**Buttons** take a picture with three states side by side: normal, mouse-over, pressed. The button's width is
one third of the picture.

**Events** are attributes whose value is the *name of a script function*:
`onLoad` (skin only), `onMouseOver`, `onMouseOut`, `onMouseMove`, `onMouseDown`, `onMouseUp`, `onMouseClick`,
`onMouseRDown`, `onMouseRUp`, `onMouseRClick`, `onMouseDblClick`, `onMouseWheel`, `onTick`, `onModState`.
Mouse events receive the position inside the element; `onMouseWheel` also gets the direction; `onModState` gets the
module number and its new state (1 = on).

Not every element needs a handler. An event goes to the element under the mouse. The root `<skin>` element can also have
`onMouseMove` / `onMouseUp` handlers, which the script can set on the fly to follow the mouse during a drag. If such a
handler returns `true` the event stops there (that is how a drag stops its mouse-up from also counting as a click).

## skin.gm

GameMonkey is a small C-like language. Variables are local to a function unless you write `global`. Strings,
numbers and tables (`{ }`) work as you would expect; integer division gives an integer.

```
global onModClick = function( pt )
{
   if (toInt( this.modState ) & 0x1) { modEnable( toInt( this.modIndex ), false ); }
   else                              { modEnable( toInt( this.modIndex ), true ); }
};
```

Inside a handler, `this` is the element that got the event. Any attribute can be read and set with a dot
(`this.x = 40;`, `e.visible = "no";`). You can also invent attributes to carry your own data (`e.modIndex = 3;`).

### Functions Furnarchy gives your script

| Function | What it does |
|---|---|
| `elemFind("id")` / `elemFind("id", parent)` | The element with that id (anywhere, or inside `parent`). |
| `elemRect(e)` | A table `{x, y, w, h}` for the element. |
| `elemRoot()` | The root `<skin>` element. |
| `construct("template_id")` | Builds a copy of a template. Returns a table of the new elements; `[0]` is the frame. |
| `modCount()` | How many modules there are. |
| `modInfo(i)` | A table: `name`, `root` (folder), `thumb` (picture file) and `state` (1 = on). |
| `modEnable(i, true/false)` | Turn module number `i` on or off. |
| `modTouch(i)` | The module was right-clicked: opens its window or prints its help. |
| `modMove(from, to)` | Move the module at position `from` to position `to`. The new order is saved. All module numbers in a skin are *tray positions*, in the order the player arranged them. |
| `command("text")` | Run a Furnarchy command. |
| `speak("text")`, `errSpeak("text")` | Show a line in the chat box. |
| `shiftState()` | True while Shift is held. |
| `dbOpen()`, `dbClose()`, `dbRead("key")`, `dbWrite("key", "value")` | The skin's `skin.db` file. |
| `toInt`, `toString`, `toFloat`, `length`, `split`, `join`, `slice` | The usual helpers. |

### How the Fat skin does its rows

Look at `skin\fat\skin.gm`. In `onLoad` it builds one frame per module, working out the row and column from the module
number (`row = i / MODS_PER_ROW`, `col = i - row * MODS_PER_ROW`, with `MODS_PER_ROW` read from the `perRow` attribute of the `modlist` frame), sets `e.x`/`e.y`, adds blank slots to finish the last row and extra
left/right end pieces for each further row. The drag-to-move code (`onModDown`, `onModDragMove`, `onModDragEnd`) watches
the mouse through the root element, then calls `modMove`.

## Tips

* Keep picture sizes exactly as the XML expects; skins are drawn pixel for pixel.
* Pictures with transparency (`.tga` with a transparency channel) let the tray have rounded or shaped edges.
* A module's list position is not its folder order: always use the numbers `modInfo`/`modEnable` take, never your own.
* To test without restarting the game, there is no live reload. Keep the tray's `skin.gm` short, and check
  `furnarchy.log` after a failed load.
