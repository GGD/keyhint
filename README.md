# Keyhint

Click and scroll any window from the keyboard, on [Omarchy](https://omarchy.org).

![Hints on a page, a link followed, the page scrolled, hints again](docs/demo.gif)

Press a key, and everything that can be clicked in the focused window gets a
short label. Type a label and it is clicked. It works in any application,
with nothing to set up for each one. Inspired by Vimac on the Mac.

Made for Omarchy: it takes its colours from the current theme and follows
the language picked in Setup. It also runs on any other Hyprland or sway
desktop; see [What it needs](#what-it-needs).

## Install

```
curl -fsSL https://raw.githubusercontent.com/GGD/keyhint/master/install.sh | bash
```

That installs what it builds with (all of it part of Omarchy already),
builds keyhint into `~/.local/bin`, and adds its three keys to
`~/.config/hypr/bindings.lua`, after copying that file aside:

| Key                   | Does                          |
| --------------------- | ----------------------------- |
| `Super` + `;`         | Labels what can be clicked    |
| `Super` + `Shift` + `;` | Labels a grid over the window |
| `Super` + `'`         | Scrolls                       |

Run it again to update. To do it by hand: clone, `bin/build`,
`cmake --install build --prefix ~/.local`, then `keyhint setup` for the keys.

## Modes

| Command          | What it does                                                        |
| ---------------- | ------------------------------------------------------------------- |
| `keyhint`        | Labels the buttons, links, and fields of the focused window          |
| `keyhint grid`   | Labels a grid over the window: a cell, then a spot in it             |
| `keyhint scroll` | Scrolls the focused window                                           |
| `keyhint targets`| Prints what `keyhint` would label (`--json`, `--window <address>`)   |
| `keyhint preview shot.png` | Saves a picture of the screen with the hints drawn on it, touching nothing |
| `keyhint check`  | Says what it has to work with, and how the focused window describes itself |
| `keyhint setup`  | Adds the key bindings to your Omarchy, Hyprland, or sway config |

The bar above the windows is labelled along with the focused window. The
grid, on its own key, reaches any point no label landed on.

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
| `j` / `k`   | Down / up (faster while held) |
| `h` / `l`   | Left / right          |
| `d` / `u`   | Half a window         |
| `g` / `G`   | Top / bottom          |
| `q` / `Esc` | Leave                 |

## Other desktops

The same install line works on any Hyprland or sway desktop: on Arch it
installs what is missing, elsewhere it lists what is needed. `keyhint
setup` writes to `hyprland.conf` or sway's `config` there. A package for
the AUR is in `packaging/aur`.

Without Omarchy's theme it uses a dark palette of its own, and English.

## What it needs

- A compositor with `wlr-layer-shell` and `wlr-virtual-pointer`, and a way
  to ask it which window has the keyboard: Hyprland and sway today. Other
  wlroots compositors (niri, river, labwc) are not supported yet; GNOME
  and KDE offer none of the three to applications and can't be.
- `grim`, for pictures of the screen. Where it can picture one window by
  itself (`grim -T`), keyhint has it do that.
- The accessibility bus (`at-spi2-core`), which desktops start by
  themselves.
- Optionally `tesseract` with its English data, to find addresses written
  out as plain text.

`keyhint check` says which of these it found, and whether the focused
window describes itself. Put its output in a bug report.

## Where the labels come from

Two places, merged:

- **What the window says about itself**, on the accessibility bus (AT-SPI),
  the same one screen readers use. GTK, Qt, Chromium, and every Electron
  application answer on it. These labels sit exactly on controls.
- **What can be seen**, in a picture of the screen taken with `grim`. The
  smallest things are found first (a word, an icon, a picture), then put
  together as a reader would: things on one line, near each other and of a
  size, are one target, so an icon joins its label while a picture beside a
  name, or the line under it, stays its own. This is what makes it work in
  every window (a terminal, an Electron app, a canvas) and on the bar, with
  nothing to set up. Running
  text (a paragraph, a terminal's output) is left alone, except for the
  links in it, which are told from the words around them by their colour.
  An address written out like any other word (`https://…` in a terminal) is
  found by reading the text with `tesseract`, where it is installed; those
  hints arrive a moment after the rest, and no label changes when they do.

What is seen is kept only where the window said nothing: not on a control
it named, nor on what it called plain text or a picture. So a window that
describes itself fully gets hints on exactly what can be clicked.

The window is pictured by itself (`grim -T`) where the compositor can do
that, so nothing lying over it is taken for part of it. A page embedded in
a window that doesn't say where the page is (a browser built around an
engine of its own) is placed by laying its controls onto what is seen,
within the room the page's size leaves it in the window.

Chromium and every Electron application describe themselves only once
asked, and only if the desktop's accessibility switch was on when they
started. Keyhint turns that switch on (it stays on) and asks each time, so
no launch flag is needed; an application already running when the switch
first went on has to be restarted once. With the switch on, a few
applications show that they think a screen reader is listening.

An application with several windows gives a description for each, and
their names don't always say which is which. The one that agrees with the
picture of the window is taken.

## What it can't do

- A terminal, a canvas, a game: nothing describes them, so they are seen
  and read. That is good for finding things and not exact; the grid reaches
  the rest.
- In a page that describes itself, something made to look like a button
  without being called one gets no label.
- An open menu or popup has not been tested.
- A link that has scrolled under a bar which stays put is left out only
  when nothing of it can be seen.
- Only the focused window and the bars are labelled.

The pointer is driven through `wlr-virtual-pointer`, which Hyprland and the
wlroots compositors provide.

## Building

```
bin/build
bin/test
cmake --install build --prefix ~/.local
```

Needs `qt6-base`, `qt6-declarative`, `layer-shell-qt`, `at-spi2-core`, and
`wayland`, and `grim` at run time. `tesseract` with its English data is
optional.
