#!/bin/sh

rm -rf build
cmake --preset macos
cmake --build --preset macos -j

# Scriptable MacVM (the macvm submodule) -> build/macvm/Scriptable MacVM.app, CLI at build/macvm/bin/macvm
[ -f src/submodules/macvm/src/scripts/build.sh ] || git submodule update --init src/submodules/macvm
bash src/submodules/macvm/src/scripts/build.sh

# userzfs (the userzfs submodule) -> build/userzfs/{bin,etc,lib,UserZFS.app}
[ -f src/submodules/userzfs/scripts/macos/build.sh ] || git submodule update --init src/submodules/userzfs
bash src/submodules/userzfs/scripts/macos/build.sh
