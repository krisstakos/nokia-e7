#!/bin/sh
# Talk to EKA2L1's control API in the running `eka` container (make eka-run).
#   eka-api.sh GET  /status
#   eka-api.sh GET  /apps
#   eka-api.sh POST /apps/0xE1A57003/launch
#   eka-api.sh POST /input/touch '{"x":180,"y":320}'     (screen pixels)
#   eka-api.sh POST /input/touch '{"action":"swipe","x":180,"y":500,"toX":180,"toY":200,"durationMs":300}'
#   eka-api.sh POST /input/touch '{"action":"down","x":90,"y":200,"id":1}'  (then move, up; ids 0 and 1: pinch)
#   eka-api.sh PUT  /session/screen-mode '{"mode":1}'    (landscape)
#   eka-api.sh POST /input/key   '{"key":"backspace"}'   (names: GET /keys)
#   eka-api.sh POST /input/text  '{"text":"hello"}'      (letters and digits only, uppercase)
#   eka-api.sh POST /input/accelerometer '{...}'
#   eka-api.sh GET  /screenshot > shot.png
set -e
method=$1; path=$2; body=$3
exec docker exec "${EKA_CONTAINER:-eka}" curl -s -X "$method" "localhost:${EKA_PORT:-8765}/v1$path" ${body:+-d "$body"}
