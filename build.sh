#!/usr/bin/env bash
# Builds build/QuietHud.dll with the compiler in tools/ (run it from Git Bash).
set -e
cd "$(dirname "$0")"
export PATH="$PWD/tools/llvm-mingw-dl/llvm-mingw-20261215-ucrt-x86_64/bin:$PATH"
mkdir -p build
x86_64-w64-mingw32-clang++ -std=c++20 -O2 -Wall -Wextra -fms-extensions -shared -static -s \
  src/QuietHud.cpp -o build/QuietHud.dll -lpsapi
cp src/QuietHud.ini build/QuietHud.ini
