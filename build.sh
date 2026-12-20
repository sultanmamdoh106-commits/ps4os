#!/usr/bin/env bash
# Build ps4os: Rust kernel (no_std) -> staticlib -> link with boot.S -> flat binary.
set -euo pipefail
cd "$(dirname "$0")"
export PATH="$HOME/.cargo/bin:$PATH"
mkdir -p build

rustc --edition 2021 --target x86_64-unknown-none --crate-type staticlib --crate-name ps4os \
    -C opt-level=2 -C panic=abort -C code-model=small -C relocation-model=static \
    -C target-feature=-sse,-sse2,-avx \
    src/main.rs -o build/libps4os.a

as --64 -o build/boot.o src/boot.S

LLD="$(find "$HOME/.rustup/toolchains" -path '*/bin/rust-lld' 2>/dev/null | head -1)"
if [ -z "$LLD" ]; then
    echo "rust-lld not found (install Rust target x86_64-unknown-none)" >&2
    exit 1
fi

"$LLD" -flavor gnu -T linker.ld -z max-page-size=0x1000 -o build/kernel.elf build/boot.o build/libps4os.a
objcopy -O binary build/kernel.elf build/kernel.bin

echo "built: build/kernel.elf  build/kernel.bin"
ls -l build/kernel.elf build/kernel.bin
