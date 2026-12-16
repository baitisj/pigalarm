#!/bin/sh
# run_tests.sh BLOWFANG_DIR: every test of PigAlarm's radio relay that needs no radio.
#   1. pigmsg.h and wheek.h on the PC (and the wheek preview, build/wheek.wav)
#   2. Gemini's nusimg.c host test (the NUS GATT server)
#   3. mini/pignus.c on the PC against a model of the image and the BK4829's transmitter, and
#      built -D PIG_AFSK=1 (mini/afsk_tx.h): its register log made into audio and decoded
#      (host/afsk_check.py: numpy, scipy and blowfang's modem/aprs.py)
#   3b. k6/afskrx.h (pigrx.c -D PIG_AFSK=1's receiver) against a model of the K6 chip's plain FSK
#      receiver, on the Mini's frames (host/afskrx_check.py)
#   4. k6/pigrx.c on an emulated Cortex-M0 (blowfang's harness; needs clang, lld, unicorn)
#   5. with PI32V2_BIN set (pi32v2-llvm's bin): the Mini module built by blowfang's mini_mod.py
# SPDX-License-Identifier: MIT
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
bf=$(cd "${1:?usage: run_tests.sh BLOWFANG_DIR}" && pwd)
out="$here/../build"
mkdir -p "$out"
cc=${CC:-gcc}
mod="$bf/radios/uv5rmini/mod"

$cc -std=c11 -Wall -Wextra -Werror -D_DEFAULT_SOURCE -I "$here" "$here/host/pig_host.c" -o "$out/pig_host" -lm
"$out/pig_host" "$out/wheek.wav" "$out/ping.wav" "$out/purr.wav"
$cc -std=c11 -Wall -Werror -D NUS_HOST -I "$mod" "$here/nus_host.c" -o "$out/nus_host"
"$out/nus_host"
$cc -std=c11 -Wall -Werror -D_DEFAULT_SOURCE -D NUS_HOST -D MM_NEED_LEVEL=5 -I "$here" -I "$mod" \
  "$here/host/pignus_host.c" -o "$out/pignus_host"
$cc -std=c11 -Wall -Werror -D_DEFAULT_SOURCE -D NUS_HOST -D MM_NEED_LEVEL=5 -D PIG_SELF=2 -D PIG_PA=104u \
  -I "$here" -I "$mod" "$here/host/pignus_host.c" -o "$out/pignus_host_self"
"$out/pignus_host_self"
"$out/pignus_host"
$cc -std=c11 -Wall -Werror -D_DEFAULT_SOURCE -D NUS_HOST -D MM_NEED_LEVEL=5 -D PIG_BEAT_TEST=1 \
  -I "$here" -I "$mod" "$here/host/pignus_host.c" -o "$out/pignus_host_beat"
"$out/pignus_host_beat"
$cc -std=c11 -Wall -Werror -D_DEFAULT_SOURCE -D NUS_HOST -D MM_NEED_LEVEL=5 -D PIG_SELF=2 -D PIG_PA=104u \
  -I "$here" -I "$mod" "$here/host/pignus_host.c" -o "$out/pignus_host_self"
"$out/pignus_host_self"
$cc -std=c11 -Wall -Werror -D_DEFAULT_SOURCE -D NUS_HOST -D MM_NEED_LEVEL=5 -D PIG_AFSK=1 -D PIG_SELF=2 -D PIG_BEAT_MS=0u \
  -D PIG_PA=104u -I "$here" -I "$mod" "$here/host/afsk_host.c" -o "$out/afsk_host"
"$out/afsk_host" "$out/afsk.log"
python3 "$here/host/afsk_check.py" "$bf" "$out/afsk.log"
$cc -std=c11 -Wall -Wextra -Werror -O1 "$here/host/afskrx_host.c" -o "$out/afskrx_host"
python3 "$here/host/afskrx_check.py" "$bf" "$out/afskrx_host"

"$here/install.sh" "$bf"
(cd "$bf" && python3 -m pytest -q tests/test_k6_pigrx.py tests/test_k6_minilink.py)
if [ -n "${PI32V2_BIN:-}" ]; then
  (cd "$bf/radios/uv5rmini" && python3 tools/mini_mod.py build --level 5 mod/pignus.c -o "$out/pignus.m5u")
  (cd "$bf/radios/uv5rmini" && python3 tools/mini_mod.py build --level 5 mod/pignus.c -D PIG_AFSK=1 \
    -o "$out/pignus_afsk.m5u")
fi
echo "run_tests.sh: all passed"
