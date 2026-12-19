#!/usr/bin/env bash
set -eu
cd "$(dirname "$0")/.."
mkdir -p tests/bin
g++ -std=c++17 -Wall -Wextra -Werror -Iinclude -Itests/fakes -I"${CJSON_INCLUDE:-/usr/include/cjson}" \
 tests/native.cpp src/control.cpp src/signals.cpp src/storage.cpp -l:libcjson.so.1 -o tests/bin/native
tests/bin/native
