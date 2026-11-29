#!/usr/bin/env bash
set -euo pipefail

BIN_FILE="${1:-./vishwakarma_pi_engine}"
INPUT_FILE="${2:-}"
WORK_DIR="${3:-./pi_test_out}"

if [[ ! -x "$BIN_FILE" ]]; then
  echo "Error: executable '$BIN_FILE' not found. Run ./build.sh first."
  exit 1
fi

mkdir -p "$WORK_DIR"
CLEANUP_INPUT=0

if [[ -z "$INPUT_FILE" ]]; then
  INPUT_FILE="$WORK_DIR/sample_test.bin"
  python3 - "$INPUT_FILE" <<'PY'
import sys
path = sys.argv[1]
with open(path, "wb") as f:
    f.write(b"\x00" * (4 * 1024 * 1024))
    f.write(b"CZ_TEST_BLOCK_" * ((6 * 1024 * 1024) // 14))
    f.write(bytes(range(256)) * ((6 * 1024 * 1024) // 256))
PY
  CLEANUP_INPUT=1
fi

if [[ ! -f "$INPUT_FILE" ]]; then
  echo "Error: input file '$INPUT_FILE' not found."
  exit 1
fi

BASE_NAME="$(basename "$INPUT_FILE")"
NORMAL_OUT="$WORK_DIR/${BASE_NAME}.normal.out"
SECRET_OUT="$WORK_DIR/${BASE_NAME}.secret.czs"
TIME_LOG="$WORK_DIR/pi_metrics.log"

ORIG_SIZE=$(stat -c%s "$INPUT_FILE")
ORIG_SHA=$(sha256sum "$INPUT_FILE" | awk '{print $1}')

echo "=== [1] Running Normal Low-Load Stream Test ==="
if command -v /usr/bin/time >/dev/null 2>&1; then
  /usr/bin/time -f "Normal Wall: %es | User CPU: %Us | Sys CPU: %Ss | Max RSS: %M KB" \
    -o "$TIME_LOG" \
    "$BIN_FILE" --normal-stream "$INPUT_FILE" "$NORMAL_OUT"
else
  "$BIN_FILE" --normal-stream "$INPUT_FILE" "$NORMAL_OUT"
fi

NORM_SIZE=$(stat -c%s "$NORMAL_OUT")
NORM_SHA=$(sha256sum "$NORMAL_OUT" | awk '{print $1}')

echo ""
echo "=== [2] Running Secret Mode Size Check ==="
if command -v /usr/bin/time >/dev/null 2>&1; then
  /usr/bin/time -a -f "Secret Wall: %es | User CPU: %Us | Sys CPU: %Ss | Max RSS: %M KB" \
    -o "$TIME_LOG" \
    "$BIN_FILE" --secret-pack "$INPUT_FILE" "$SECRET_OUT"
else
  "$BIN_FILE" --secret-pack "$INPUT_FILE" "$SECRET_OUT"
fi

SECRET_SIZE=$(stat -c%s "$SECRET_OUT")

echo ""
echo "=== Raspberry Pi Benchmark Summary ==="
echo "Architecture   : $(uname -m)"
echo "Input File     : $INPUT_FILE ($ORIG_SIZE bytes)"
echo "Normal Out     : $NORM_SIZE bytes"
echo "Secret Out     : $SECRET_SIZE bytes"
echo "Original SHA256: $ORIG_SHA"
echo "Normal SHA256  : $NORM_SHA"

if [[ "$ORIG_SHA" == "$NORM_SHA" && "$ORIG_SIZE" -eq "$NORM_SIZE" ]]; then
  echo "Integrity Check: PASS (100% Bit-Exact)"
else
  echo "Integrity Check: FAIL"
  exit 1
fi

if [[ -f "$TIME_LOG" ]]; then
  echo ""
  echo "=== CPU & Memory Load Metrics ==="
  cat "$TIME_LOG"
fi

if [[ "$CLEANUP_INPUT" -eq 1 ]]; then
  rm -f "$INPUT_FILE"
fi
