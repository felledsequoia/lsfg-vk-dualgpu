#!/usr/bin/env bash
# Run vkcube through the dual-GPU lsfg-vk build and sample both GPUs.
# Usage: test-vkcube.sh <profile> <fg-gpu-or-empty> <seconds>
set -u
ROOT=$(cd "$(dirname "$0")" && pwd)
OUT="$ROOT/lsfg-test"
mkdir -p "$OUT"
PROFILE=${1:-4x}
FG=${2:-}
SECS=${3:-15}

timeout $((SECS + 2)) nvidia-smi \
  --query-gpu=index,utilization.gpu,pcie.link.width.current \
  --format=csv,noheader,nounits -lms 500 > "$OUT/smi.log" 2>&1 &
SMI=$!

env VK_IMPLICIT_LAYER_PATH="$ROOT/build/lsfg-vk-layer" \
    LSFGVK_PROFILE="$PROFILE" \
    ${FG:+LSFGVK_FG_GPU=$FG} \
    LSFGVK_LOG_LEVEL=debug \
    timeout "$SECS" vkcube > "$OUT/vkcube.log" 2>&1
RC=$?
wait "$SMI" 2>/dev/null

echo "vkcube rc=$RC (124 = ran until timeout, good)"
echo "--- layer log (non-shader lines):"
grep -v 'name=' "$OUT/vkcube.log" | grep -v '^\s*$' | tail -12
echo "--- errors:"
grep -i -E 'error|exception|timed out|failed|validation' "$OUT/vkcube.log" | head -10
echo "--- average GPU utilization (index: avg% over samples):"
awk -F', ' '{s[$1]+=$2; n[$1]++} END {for (i in s) printf "GPU%s: %.1f%% (%d samples)\n", i, s[i]/n[i], n[i]}' "$OUT/smi.log" | sort
