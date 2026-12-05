#!/bin/sh
set -e
g++ -O2 -s -o mwc mwc.cpp -lX11 -lavformat -lavcodec -lavutil -lswscale
mkdir -p "$HOME/.local/bin"
install -m 755 mwc "$HOME/.local/bin/mwc"
rm -f README.md install.sh mwc mwc.cpp
echo "installed: $HOME/.local/bin/mwc"
