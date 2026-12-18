#!/usr/bin/env bash
# Applies the only upstream modification of the webOS port (4 lines in the
# top-level CMakeLists.txt). Idempotent: safe after every upstream merge.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PATCH="$ROOT/patches/webos/0001-cmake-platform-hook.patch"
cd "$ROOT"
if grep -q "NSL_PLATFORM_OVERRIDE" CMakeLists.txt; then
    exit 0
fi
if git apply --check "$PATCH" 2>/dev/null; then
    git apply "$PATCH"
    echo "webOS platform hook applied to CMakeLists.txt"
else
    echo "error: $PATCH no longer applies; re-create the hook by hand (see docs/WEBOS.md)" >&2
    exit 1
fi
