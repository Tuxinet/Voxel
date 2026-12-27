#!/bin/bash
# Builds and runs the game. Release by default: asserts and Vulkan validation cost a lot of frame time.
# ./unixBuild.sh debug keeps them on (build/).
cd "$(dirname "$0")" || exit 1
if [ "$1" = "debug" ]; then
  dir=build type=RelWithDebInfo
else
  dir=build-release type=Release
fi
cmake -S . -B "$dir" -DCMAKE_BUILD_TYPE="$type" -DCMAKE_EXPORT_COMPILE_COMMANDS=1 || exit 1
make -C "$dir" -j"$(nproc)" LveEngine && make -C "$dir" -j"$(nproc)" Shaders && cd "$dir" && ./LveEngine
