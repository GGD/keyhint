# Keyhint

Click and scroll any window from the keyboard, on Omarchy.

![Keyhint labelling what can be clicked](docs/screenshot.png)

Press a key, and everything that can be clicked in the focused window gets a
short label. Type a label and it is clicked. Inspired by Vimac on the Mac.

## Modes

| Command          | What it does                                                        |
| ---------------- | ------------------------------------------------------------------- |
| `keyhint`        | Labels the buttons, links, and fields of the focused window          |
| `keyhint grid`   | Labels a grid over the window: a cell, then a spot in it             |
| `keyhint scroll` | Scrolls the focused window                                           |
| `keyhint targets`| Prints what `keyhint` would label (`--json`, `--window <address>`)   |

Hints only ever go on real controls. A window that doesn't describe its
content (a terminal, a canvas, an application with accessibility turned off)
says so; the grid, on its own key, reaches any point in it.

Running `keyhint` again while it is up takes it away.

## Keys

| Key                      | Action                                         |
| ------------------------ | ---------------------------------------------- |
| a label's letters        | Click it                                       |
| `Shift` + last letter    | Right click                                    |
| `Ctrl` + last letter     | Middle click (a link opens in a new tab)       |
| `Alt` + last letter      | Double click                                   |
| `Backspace`              | Take back a letter, or step out of a grid cell |
| `Space` in a grid cell   | Click the middle of the cell                   |
| `Esc`                    | Leave                                          |

In scroll mode:

| Key         | Action                |
| ----------- | --------------------- |
| `j` / `k`   | Down / up             |
| `h` / `l`   | Left / right          |
| `d` / `u`   | Half a window         |
| `g` / `G`   | Top / bottom          |
| `q` / `Esc` | Leave                 |

## Binding it

In `~/.config/hypr/bindings.conf`:

```
bindd = SUPER, semicolon, Keyhint, exec, keyhint hint
bindd = SUPER SHIFT, semicolon, Keyhint grid, exec, keyhint grid
bindd = SUPER, apostrophe, Keyhint scroll, exec, keyhint scroll
```

## What it needs from applications

Labels come from the accessibility bus (AT-SPI), the same one screen readers
use. GTK and Qt applications answer on it as they are. Chromium, and
applications built on it (Electron), only describe their pages when started
with `--force-renderer-accessibility`; for Chromium that is one line in
`~/.config/chromium-flags.conf`.

The pointer is driven through `wlr-virtual-pointer`, which Hyprland and the
wlroots compositors provide.

## Building

```
bin/build
bin/test
cmake --install build --prefix ~/.local
```

Needs `qt6-base`, `qt6-declarative`, `layer-shell-qt`, `at-spi2-core`, and
`wayland`.
