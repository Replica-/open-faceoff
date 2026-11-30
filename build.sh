#!/usr/bin/env bash
# Build with MSYS2 UCRT64 (gcc + ninja + SDL3).  usage: ./build.sh [Debug|Release]
set -euo pipefail
cd "$(dirname "$0")"
TYPE="${1:-Debug}"
DIR="build/$(echo "$TYPE" | tr '[:upper:]' '[:lower:]')"
cmake -S . -B "$DIR" -G Ninja -DCMAKE_BUILD_TYPE="$TYPE"
cmake --build "$DIR"
