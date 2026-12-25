#!/usr/bin/env bash
# Test the module built by build.sh. Runs on an aarch64 Linux machine.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SO="${ROOT}/dist/key-and-cut/key-and-cut.so"
TMP="$(mktemp -d)"
trap 'rm -rf "${TMP}"' EXIT

[ -f "${SO}" ] || "${ROOT}/scripts/build.sh"
g++ -std=c++17 -O2 -fno-builtin-malloc -D_Static_assert=static_assert -I"${ROOT}/src/dsp" \
  "${ROOT}/tests/test_module.cpp" -o "${TMP}/test_module" -rdynamic -ldl
"${TMP}/test_module" "${SO}"
