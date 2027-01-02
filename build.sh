#!/usr/bin/env bash
# build.sh: the command line for Linux or macOS, as it is released. The same code and the same compilers give the same files, whatever folder this lies in.
#
#   ./build.sh          the command line, into bin/p3r-cli
#   ./build.sh --all    the shader translator before it (.NET 10, clang), and the shader compiler with the port's own shaders (meson, ninja, bison, flex, mako)
#
# nasm has to be there, in the path or as NASM: the quick ways of the two codecs that pack the game's films smaller are written for it.
# The window is Windows' own: build.ps1.
set -e
cd "$(dirname "$0")"
if [ "$1" = --all ]; then
    bash translator/build.sh
    bash compiler/build.sh
    bash compiler/own.sh
fi
"${NASM:-nasm}" -v > /dev/null 2>&1 || { echo "nasm is missing (nasm.us): put it into the path, or its place into NASM"; exit 1; }
rust=$(rustc --print sysroot)
flags="--remap-path-prefix=${CARGO_HOME:-$HOME/.cargo}=cargo --remap-path-prefix=$rust=rust --remap-path-prefix=$PWD=p3r"
# the names of its functions stay in it: anybody can see that none is for a network (app/imports.py)
export CARGO_PROFILE_RELEASE_STRIP=debuginfo
one() {
    rustup target add "$1" 2> /dev/null
    cargo build --release --locked -p p3r-cli --target "$1"
}
mkdir -p bin
if [ "$(uname -s)" = Darwin ]; then
    export MACOSX_DEPLOYMENT_TARGET=12.0 RUSTFLAGS="$flags"
    one aarch64-apple-darwin
    one x86_64-apple-darwin
    lipo -create target/{aarch64,x86_64}-apple-darwin/release/p3r-cli -output bin/p3r-cli
    codesign --force --sign - --identifier p3r-cli bin/p3r-cli
    shasum -a 256 bin/p3r-cli
else
    # two functions newer than most systems are left out, which Rust is ready for: it starts with every C library since 2.34, of 2021
    export RUSTFLAGS="$flags -C link-arg=-Wl,--defsym=pidfd_spawnp=0,--defsym=pidfd_getpid=0"
    one x86_64-unknown-linux-gnu
    cp target/x86_64-unknown-linux-gnu/release/p3r-cli bin/p3r-cli
    sha256sum bin/p3r-cli
fi
