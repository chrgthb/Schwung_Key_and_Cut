#!/usr/bin/env bash
# Build key-and-cut-module.tar.gz (extracts to key-and-cut/) for Schwung Manager.
# Needs an aarch64 g++: native, or aarch64-linux-gnu-g++ (package
# g++-aarch64-linux-gnu). Set CROSS_PREFIX to use another toolchain.
set -euo pipefail

ID="key-and-cut"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DIST="${ROOT}/dist/${ID}"
DSP="${ROOT}/src/dsp"
MAX_GLIBC="2.34" # Move's

if [ -z "${CROSS_PREFIX+x}" ]; then
  CROSS_PREFIX=""
  if [ "$(uname -m)" != "aarch64" ]; then CROSS_PREFIX="aarch64-linux-gnu-"; fi
fi

rm -rf "${ROOT}/dist"
mkdir -p "${DIST}"

# Not plain -ffast-math: that pulls in libmvec, which Move's glibc lacks.
"${CROSS_PREFIX}gcc" -shared -fPIC -o "${DIST}/${ID}.so" \
  "${DSP}/key_and_cut.cpp" "${DSP}/runtime.cpp" \
  -std=c++17 -O3 -mcpu=cortex-a72 \
  -fno-math-errno -fno-trapping-math -ffinite-math-only -fno-signed-zeros \
  -fassociative-math -freciprocal-math -fcx-limited-range \
  -fno-exceptions -fno-rtti -fvisibility=hidden -D_Static_assert=static_assert \
  -Wall -Wextra -I"${DSP}" -isystem "${DSP}/third_party" \
  -Wl,-Bsymbolic -Wl,--no-undefined -s -lm

newest="$("${CROSS_PREFIX}objdump" -T "${DIST}/${ID}.so" | grep -o 'GLIBC_[0-9.]*' | sed 's/GLIBC_//' | sort -Vu | tail -1)"
if [ "$(printf '%s\n%s\n' "${newest}" "${MAX_GLIBC}" | sort -V | tail -1)" != "${MAX_GLIBC}" ]; then
  echo "ERROR: ${ID}.so needs glibc ${newest}, Move has ${MAX_GLIBC}" >&2
  exit 1
fi

cp "${ROOT}/src/module.json" "${ROOT}/src/help.json" "${ROOT}/LICENSE" "${DIST}/"
cat "${DSP}/third_party/signalsmith-stretch/LICENSE.txt" "${DSP}/third_party/signalsmith-linear/LICENSE.txt" \
  > "${DIST}/THIRD_PARTY_LICENSES.txt"
tar -czf "${ROOT}/dist/${ID}-module.tar.gz" -C "${ROOT}/dist" "${ID}"
echo "Built ${ROOT}/dist/${ID}-module.tar.gz (needs glibc ${newest})"
