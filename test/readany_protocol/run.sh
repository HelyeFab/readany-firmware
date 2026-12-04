#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
build_dir=$(mktemp -d "${TMPDIR:-/tmp}/crosspoint-readany-protocol-tests.XXXXXX")
trap 'rm -rf "$build_dir"' EXIT
json_dir="${ARDUINOJSON_DIR:-.pio/libdeps/default/ArduinoJson/src}"
c++ -std=c++20 -Wall -Wextra -Werror -fno-exceptions -I"$json_dir" -Isrc \
  test/readany_protocol/ReadAnyProtocolTest.cpp src/readany/ReadAnyProtocol.cpp \
  -o "$build_dir/test"
"$build_dir/test"
