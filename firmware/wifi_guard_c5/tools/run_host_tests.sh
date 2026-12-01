#!/usr/bin/env bash
# Runs every test that needs no board and no ESP-IDF: the C unit tests (frame parser, deauth counter, config commands) built with
# AddressSanitizer + UBSan, the passive-only source check, and the Home Assistant receiver tests. CI runs exactly this script.
#
#   bash firmware/wifi_guard_c5/tools/run_host_tests.sh
#   CC=clang PYTHON=python bash firmware/wifi_guard_c5/tools/run_host_tests.sh
#
# Needs a C compiler (gcc or clang: Linux, macOS, WSL, MSYS2) and Python 3 (tested with 3.12). No packages: the receiver tests stub pyserial and paho.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"      # firmware/wifi_guard_c5
repo="$(cd "$here/../.." && pwd)"
CC="${CC:-gcc}"
PYTHON="${PYTHON:-python3}"

if ! command -v "$CC" >/dev/null 2>&1; then
    echo "No C compiler found ('$CC'). Install gcc or clang (Linux, macOS, WSL, MSYS2), or let GitHub Actions run these tests." >&2
    exit 2
fi
if ! command -v "$PYTHON" >/dev/null 2>&1; then
    echo "No Python found ('$PYTHON'). Set PYTHON=python (or the full path)." >&2
    exit 2
fi

out="$(mktemp -d)"
trap 'rm -rf "$out"' EXIT
cd "$here"

cflags=(-std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined -fno-sanitize-recover=all -Imain)

run_c_test() {   # run_c_test <name> <sources...>
    local name="$1"; shift
    echo "== C test: $name"
    "$CC" "${cflags[@]}" "test/test_${name}.c" "$@" -o "$out/test_${name}"
    "$out/test_${name}"
}

run_c_test frame_parser main/frame_parser.c
run_c_test deauth_tracker main/deauth_tracker.c
run_c_test config_cmd main/config_cmd.c main/config_validate.c

echo "== passive-only check"
"$PYTHON" tools/check_passive.py

echo "== add-on receiver tests"
(cd "$repo/ha_addon/wifi_guard" && "$PYTHON" test_receiver.py)

echo "all host tests passed"
