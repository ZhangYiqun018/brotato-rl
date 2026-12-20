#!/usr/bin/env bash
# Runs the acceptance gate from any directory; see tests/accept/accept.py.
set -euo pipefail
cd "$(dirname "$0")/../.."
export BROTATO_GAME_ROOT="${BROTATO_GAME_ROOT:-$HOME/game/v1.2.0.7/recovered}"
exec python3 tests/accept/accept.py "$@"
