#!/bin/sh
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"

# Detect privilege escalation tool (root -> doas -> sudo)
if [ "$(id -u)" -eq 0 ]; then
    PRIV=""
elif command -v doas >/dev/null 2>&1; then
    PRIV="doas"
elif command -v sudo >/dev/null 2>&1; then
    PRIV="sudo"
else
    PRIV=""
fi

if command -v pacman >/dev/null 2>&1; then
    $PRIV pacman -S --needed --noconfirm base-devel libx11 libxext ffmpeg
elif command -v apt-get >/dev/null 2>&1; then
    $PRIV apt-get update && $PRIV apt-get install -y g++ libx11-dev libxext-dev libavformat-dev libavcodec-dev libavutil-dev libswscale-dev
elif command -v dnf >/dev/null 2>&1; then
    $PRIV dnf install -y gcc-c++ libX11-devel libXext-devel ffmpeg-free-devel || $PRIV dnf install -y gcc-c++ libX11-devel libXext-devel ffmpeg-devel
elif command -v zypper >/dev/null 2>&1; then
    $PRIV zypper install -y gcc-c++ libX11-devel libXext-devel ffmpeg-devel
elif command -v xbps-install >/dev/null 2>&1; then
    $PRIV xbps-install -Sy base-devel libX11-devel libXext-devel ffmpeg-devel
elif command -v apk >/dev/null 2>&1; then
    $PRIV apk add g++ libx11-dev libxext-dev ffmpeg-dev
elif command -v emerge >/dev/null 2>&1; then
    $PRIV emerge --noreplace x11-libs/libX11 x11-libs/libXext media-video/ffmpeg
elif command -v swupd >/dev/null 2>&1; then
    $PRIV swupd bundle-add c-basic devpkg-libX11 devpkg-libXext devpkg-ffmpeg
elif command -v eopkg >/dev/null 2>&1; then
    $PRIV eopkg install -y -c system.devel libx11-devel libxext-devel ffmpeg-devel
elif command -v slackpkg >/dev/null 2>&1; then
    echo "Slackware detected: ensure gcc, libX11, libXext, and ffmpeg (from SlackBuilds) are installed."
elif command -v g++ >/dev/null 2>&1; then
    echo "Unknown package manager, but g++ was found. Attempting to compile..."
else
    echo "Unsupported distro and no g++ compiler found." >&2
    echo "Please install g++, ffmpeg dev libs, and libX11/libXext dev libs manually, then re-run." >&2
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

case ":$PATH:" in
    *":$HOME/.local/bin:"*) ;;
    *) echo "note: add $HOME/.local/bin to PATH (fish: fish_add_path $HOME/.local/bin)" ;;
esac
