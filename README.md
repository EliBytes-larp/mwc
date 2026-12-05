# mwc

Minimal C++ wallpaper setter for X11/XWayland.

- Sets wallpaper itself (no `feh`/`swaybg`/etc.)
- Supports image and video files via FFmpeg
- Exits after the wallpaper is set (videos keep playing in background)
- Seamless switching between images and videos

## Install

```sh
git clone https://github.com/EliBytes-larp/mwc.git
cd mwc
sh install.sh
```

The installer installs dependencies (Arch/Debian/Fedora/openSUSE), builds `mwc`, copies it to `~/.local/bin`, then removes the cloned folder.

## Usage

```sh
mwc /path/to/image_or_video
```
