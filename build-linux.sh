#!/bin/sh
# Build EccLogViewer on Linux with Qt 6.
#   Debian/Ubuntu: sudo apt install cmake ninja-build g++ qt6-base-dev libqt6sql6-sqlite
#   Fedora:        sudo dnf install cmake ninja-build gcc-c++ qt6-qtbase-devel
#   Arch:          sudo pacman -S cmake ninja qt6-base
# Then optionally:  sudo cmake --install build-linux
set -e
cd "$(dirname "$0")"
cmake -S . -B build-linux -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="${PREFIX:-/usr/local}"
cmake --build build-linux
echo "Built $(pwd)/build-linux/EccLogViewer"
