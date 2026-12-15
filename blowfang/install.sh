#!/bin/sh
# install.sh BLOWFANG_DIR: copy PigAlarm's radio modules, their headers and their tests into a
# blowfang checkout (https://github.com/baitisj/blowfang), where they build and run with that
# repository's own tools. Nothing in blowfang is changed but these copies.
#
#   UV-5R Mini (radios/uv5rmini/mod/): pignus.c, afsk_tx.h, nusimg.c, bt_nus.h, pigmsg.h
#   K6 (c/k6/mod/):                     pigrx.c, afskrx.h, pigmsg.h, wheek.h
#   tests/test_k6_pigrx.py, tools/pig_kiss.py
# SPDX-License-Identifier: MIT
set -eu
here=$(cd "$(dirname "$0")" && pwd)
bf=${1:?usage: install.sh BLOWFANG_DIR}
[ -f "$bf/c/k6/mod/minilink.h" ] && [ -f "$bf/radios/uv5rmini/mod/link.h" ] || {
  echo "install.sh: $bf is not a blowfang checkout with the 70 cm link (minilink.h, link.h)" >&2
  exit 1
}
cp "$here/mini/pignus.c" "$here/mini/afsk_tx.h" "$here/nusimg.c" "$here/bt_nus.h" "$here/pigmsg.h" "$bf/radios/uv5rmini/mod/"
cp "$here/k6/pigrx.c" "$here/k6/afskrx.h" "$here/pigmsg.h" "$here/wheek.h" "$bf/c/k6/mod/"
cp "$here/tests/test_k6_pigrx.py" "$bf/tests/"
cp "$here/tools/pig_kiss.py" "$bf/tools/"
echo "installed into $bf"
