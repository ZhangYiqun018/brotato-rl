#!/usr/bin/env bash
# Host-wide CUDA build admission, shared by accept.py and run_brotato_tests.sh.
# A full-optimisation ptxas of brotato peaks near 48 GB, a mid one near 6 GB,
# and the WSL VM has 50 GB: full builds run alone, mid builds run up to
# BROTATO_CUDA_MID_SLOTS at a time.  Usage: cuda_lock.sh <command...>
# Exits 75 when the lock is not obtained within BROTATO_CUDA_LOCK_WAIT seconds.
LOCK=${BROTATO_CUDA_BUILD_LOCK:-/tmp/brotato-nvcc.lock}
WAIT=${BROTATO_CUDA_LOCK_WAIT:-7200}
exec 8>"$LOCK" || exit 75
if [ -n "${PTXAS_FAST_COMPILE:-}" ] && [ "${PTXAS_FAST_COMPILE}" != "0" ]; then
    flock -s -w "$WAIT" 8 || exit 75
    slots=${BROTATO_CUDA_MID_SLOTS:-3}
    deadline=$((SECONDS + WAIT))
    while :; do
        for i in $(seq 0 $((slots - 1))); do
            exec 9>"$LOCK.mid$i" || exit 75
            flock -n 9 && break 2
            exec 9>&-
        done
        [ "$SECONDS" -ge "$deadline" ] && exit 75
        sleep 5
    done
else
    flock -x -w "$WAIT" 8 || exit 75
fi
"$@"
