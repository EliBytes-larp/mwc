# mwc

Minimal wallpaper setter for X11/XWayland. One small C++ binary, no helpers.

- Sets the root wallpaper itself (no `feh`/`swaybg`/etc.)
- Images and looping videos (FFmpeg), seamless switching between them
- Frames go through MIT-SHM staging — nothing crosses the socket per frame
- VAAPI hardware decode when available (zero-copy mapped surfaces), software decode otherwise
- Exits as soon as the first frame is on screen; videos keep playing in the background

## Install

```sh
git clone https://github.com/EliBytes-larp/mwc.git
cd mwc
sh install.sh
```

The installer installs dependencies (Arch/Debian/Fedora/openSUSE), builds `mwc`, copies it to `~/.local/bin`, then removes the cloned folder.

Add `~/.local/bin` to `PATH` (`fish_add_path ~/.local/bin`, or `export PATH="$HOME/.local/bin:$PATH"`).

## Usage

```sh
mwc /path/to/image_or_video
```
