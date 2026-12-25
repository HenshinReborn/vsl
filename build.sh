#!/bin/bash
# Builds vsl.vpk. Run setup.sh first. Needs VitaSDK, and Rust 1.97 with rust-src.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
export VITASDK="${VITASDK:-/usr/local/vitasdk}"
export PATH="$VITASDK/bin:$PATH"
[ -d "$ROOT/third_party" ] || { echo "Run ./setup.sh first." >&2; exit 1; }

# The Tailscale client. RUSTC_BOOTSTRAP lets the stable compiler build Rust's own library for the Vita.
(
    export RUSTUP_TOOLCHAIN="${RUSTUP_TOOLCHAIN:-1.97.0}" RUSTC_BOOTSTRAP=1
    export CARGO_TARGET_ARMV7_SONY_VITA_NEWLIBEABIHF_LINKER=arm-vita-eabi-gcc
    export CC_armv7_sony_vita_newlibeabihf=arm-vita-eabi-gcc AR_armv7_sony_vita_newlibeabihf=arm-vita-eabi-ar
    cd "$ROOT/third_party/tailscale-vita"
    cargo build -Zbuild-std=std,panic_unwind --target armv7-sony-vita-newlibeabihf --release -p vsl-tunnel
)

cmake -S "$ROOT" -B "$ROOT/build"
cmake --build "$ROOT/build" -j"$(nproc)"
cp "$ROOT/build/vsl.vpk" "$ROOT/vsl.vpk"
echo "Install this on the Vita: $ROOT/vsl.vpk"
