#!/bin/sh
set -eu

BIN="${1:-./deskarium}"
TMP_PPM="/tmp/deskarium_cli_test_$$.ppm"
trap 'rm -f "$TMP_PPM"' EXIT

expect_fail() {
    desc="$1"
    pattern="$2"
    shift 2
    out=$("$BIN" "$@" 2>&1 || true)
    if "$BIN" "$@" >/dev/null 2>&1; then
        echo "[FAIL] cli: $desc (unexpectedly succeeded)" >&2
        exit 1
    fi
    case "$out" in
        *"$pattern"*)
            echo "[PASS] cli: $desc"
            ;;
        *)
            echo "[FAIL] cli: $desc (expected '$pattern', got: $out)" >&2
            exit 1
            ;;
    esac
}

# --help exits 0
"$BIN" --help >/dev/null 2>&1
echo "[PASS] cli: --help"

# Error handling
expect_fail "missing --fps value"    "requires an argument" --fps
expect_fail "invalid --fps integer"  "invalid integer"      --fps abc
expect_fail "invalid --speed float"  "invalid number"       --speed nope
expect_fail "negative --seed"        "invalid seed"         --seed -5
expect_fail "invalid --bg hex"       "invalid --bg color"   --bg nothex
expect_fail "invalid --water hex"    "invalid --water color" --water '#12345'
expect_fail "unknown --restock"      "unknown --restock"    --restock bogus --headless-sim 1
expect_fail "unknown option"         "Unknown option"       --not-a-real-flag

# Valid short headless run + PPM snapshot
"$BIN" --headless-sim 5 --seed 42 --light 0.65 --bg '#1e2430' --water '#286478' \
       --sim-temp 65 --sim-load 0.5 --hud --snapshot "$TMP_PPM" >/dev/null
test -s "$TMP_PPM"
echo "[PASS] cli: headless sim + snapshot"
