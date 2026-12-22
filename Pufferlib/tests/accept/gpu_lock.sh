#!/usr/bin/env bash
# Run "$@" holding the host-wide GPU lock. One test_brotato_cuda SPS batch
# allocates about 9 GiB of device state; two at once exhausted the 16 GiB card
# on 2026-12-22 and the WSL guest kernel reset, killing every lane's work.
# Exit 75 means the lock could not be taken within BROTATO_GPU_LOCK_WAIT seconds.
LOCK=${BROTATO_GPU_LOCK:-/tmp/brotato-gpu.lock}
WAIT=${BROTATO_GPU_LOCK_WAIT:-7200}
exec 7>"$LOCK" || exit 75
flock -x -w "$WAIT" 7 || exit 75
"$@"
