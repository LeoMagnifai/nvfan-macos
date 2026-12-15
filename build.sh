#!/bin/sh
# Needs Apple's command line tools:  xcode-select --install
set -e
cd "$(dirname "$0")"
clang -O2 -Wall -Wextra -arch x86_64 nvfan.c -framework IOKit -framework CoreFoundation -o nvfan
echo "built ./nvfan"
