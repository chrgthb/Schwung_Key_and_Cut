#!/usr/bin/env bash
# Install the module onto a Move running Schwung (default host: move.local).
set -euo pipefail

HOST="${1:-move.local}"
ID="key-and-cut"
DEST="/data/UserData/schwung/modules/audio_fx/${ID}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"

"${ROOT}/scripts/build.sh"
# Unpack beside the old copy and swap: a running slot may have the .so mapped.
ssh "ableton@${HOST}" "rm -rf '${DEST}.new' && mkdir -p '${DEST}.new' && tar -xzf - -C '${DEST}.new' --strip-components=1 && rm -rf '${DEST}' && mv '${DEST}.new' '${DEST}'" \
  < "${ROOT}/dist/${ID}-module.tar.gz"
echo "Installed to ${HOST}:${DEST} - restart Schwung or rescan modules."
