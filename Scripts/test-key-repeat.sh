#!/usr/bin/env bash
set -euo pipefail
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TEST_DIR="$(mktemp -d "${TMPDIR:-/tmp}/chiakey-key-repeat.XXXXXX")"
trap 'rm -rf "$TEST_DIR"' EXIT
IMK_DIR="$ROOT_DIR/ChiaKey-Source/Loaders/OSX-IMK"
clang -fobjc-arc -Wall -Wextra -Werror -I"$IMK_DIR" \
  "$ROOT_DIR/Scripts/tests/TestKeyRepeat.m" \
  -framework Cocoa -o "$TEST_DIR/test-key-repeat"
"$TEST_DIR/test-key-repeat"
