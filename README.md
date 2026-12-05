# mwc

Minimal C++ wallpaper setter for X11/XWayland.

- Sets wallpaper itself (no `feh`/`swaybg`/etc.)
- Supports image and video files via FFmpeg
- Exits after the wallpaper is set

## Dependencies

- Arch: `sudo pacman -S libx11 ffmpeg`
- Debian/Ubuntu: `sudo apt install g++ libx11-dev libavformat-dev libavcodec-dev libavutil-dev libswscale-dev`

## Install

```sh
git clone https://github.com/EliBytes-larp/mwc.git
cd mwc
sh install.sh
```

## Usage

```sh
mwc /path/to/image_or_video
```
