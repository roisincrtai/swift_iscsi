#!/bin/sh

rm -rf build
cmake --preset macos
cmake --build --preset macos -j

