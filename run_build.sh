#!/bin/sh

rm -rf build
cmake --preset macos
cmake --build --preset macos -j

# Scriptable MacVM (the macvm submodule) -> build/macvm/Scriptable MacVM.app, CLI at build/macvm/bin/macvm
[ -f src/submodules/macvm/build.sh ] || git submodule update --init src/submodules/macvm
bash src/submodules/macvm/build.sh
