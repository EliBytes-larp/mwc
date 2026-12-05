# mwc

Minimal C++ wallpaper setter for X11/XWayland.

- Sets wallpaper itself (no `feh`/`swaybg`/etc.)
- Supports image and video files via FFmpeg
- Exits after the wallpaper is set

## Build

```sh
g++ -O2 -s -o mwc mwc.cpp -lX11 -lavformat -lavcodec -lavutil -lswscale
```

## Install

```sh
cp mwc ~/.local/bin/
```

## Usage

```sh
mwc /path/to/image_or_video
```
