#!/usr/bin/env bash
# Run the host plugin test binary. All arguments are passed through to the
# Catch-compatible shim (for example: run.sh [motionplayer] or a name filter).
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"

BIN="${PLUGIN_TESTS_BIN:-}"
if [ -z "${BIN}" ]; then
    for candidate in \
        "${KR_BUILD_DIR:+${KR_BUILD_DIR}/plugin-tests/plugin_tests}" \
        "${REPO_ROOT}/build/plugin-tests/plugin_tests" \
        "$(dirname "${REPO_ROOT}")/krsdl3-build/S9/macos/plugin-tests/plugin_tests"; do
        if [ -n "${candidate}" ] && [ -x "${candidate}" ]; then
            BIN="${candidate}"
            break
        fi
    done
fi

if [ -z "${BIN}" ] || [ ! -x "${BIN}" ]; then
    echo "plugin_tests binary not found. Build it with:" >&2
    echo "  cmake --build /Volumes/HUAWEI-M2LITE/app/krsdl3-build/S9/macos --target plugin_tests -j 8" >&2
    echo "or set PLUGIN_TESTS_BIN / KR_BUILD_DIR." >&2
    exit 2
fi

exec "${BIN}" "$@"
