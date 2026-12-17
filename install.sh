#!/bin/bash
# Installs keyhint for this user: what it builds with (on Arch and Omarchy),
# the program into ~/.local, and its key bindings. Run it again to update.
set -euo pipefail

repo=https://github.com/GGD/keyhint
src="${XDG_CACHE_HOME:-$HOME/.cache}/keyhint/src"
needs=(git cmake base-devel qt6-base qt6-declarative layer-shell-qt at-spi2-core wayland grim)

if command -v pacman >/dev/null; then
  missing=()
  for package in "${needs[@]}"; do
    pacman -Qq "$package" >/dev/null 2>&1 || pacman -Qqg "$package" >/dev/null 2>&1 || missing+=("$package")
  done
  if ((${#missing[@]})); then
    echo "Installing ${missing[*]}"
    sudo pacman -S --needed --noconfirm "${missing[@]}"
  fi
else
  echo "Not Arch: make sure these, as your distribution names them, are installed:"
  echo "  ${needs[*]}"
fi

if [[ -d $src/.git ]]; then
  git -C "$src" pull --quiet --ff-only
else
  mkdir -p "$(dirname "$src")"
  git clone --quiet --depth 1 "$repo" "$src"
fi

"$src/bin/build" >/dev/null
cmake --install "$src/build" --prefix "$HOME/.local" >/dev/null
echo "Installed $("$HOME/.local/bin/keyhint" --version) to ~/.local/bin"
echo
"$HOME/.local/bin/keyhint" setup
