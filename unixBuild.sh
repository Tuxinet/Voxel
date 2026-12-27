#!/bin/bash
mkdir -p build
cd build
cmake -S ../ -B . -DCMAKE_EXPORT_COMPILE_COMMANDS=1
make -j"$(nproc)" && make -j"$(nproc)" Shaders && ./LveEngine
cd ..
