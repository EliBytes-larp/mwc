#!/bin/sh
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
if command -v pacman >/dev/null; then
    sudo pacman -S --needed --noconfirm base-devel libx11 libxext ffmpeg
elif command -v apt-get >/dev/null; then
    sudo apt-get install -y g++ libx11-dev libxext-dev libavformat-dev libavcodec-dev libavutil-dev libswscale-dev
elif command -v dnf >/dev/null; then
    sudo dnf install -y gcc-c++ libX11-devel libXext-devel ffmpeg-devel
elif command -v zypper >/dev/null; then
    sudo zypper install -y gcc-c++ libX11-devel libXext-devel ffmpeg-devel
else
    echo "unsupported distro: install ffmpeg dev libs and libX11/libXext dev libs manually" >&2
    exit 1
fi
g++ -Os -march=native -flto -fno-exceptions -fno-rtti -fno-unwind-tables \
   -fno-asynchronous-unwind-tables -fno-ident \
   -Wl,-z,noseparate-code -Wl,--build-id=none -Wl,--gc-sections -Wl,--as-needed -s \
   -o "$DIR/mwc" "$DIR/mwc.cpp" -lX11 -lXext -lavformat -lavcodec -lavutil -lswscale
mkdir -p "$HOME/.local/bin"
install -m 755 "$DIR/mwc" "$HOME/.local/bin/mwc"
cd "$HOME"
rm -rf "$DIR"
echo "installed: $HOME/.local/bin/mwc"
case ":$PATH:" in *":$HOME/.local/bin:"*) ;; *) echo "note: add $HOME/.local/bin to PATH (fish: fish_add_path $HOME/.local/bin)" ;; esac
