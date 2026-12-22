#!/bin/sh
# Builds DeepFilterNet's library for meson: build-deepfilter.sh <Cargo.toml> <target folder> <output file>
set -e
# Rust puts the sources' paths into the program, for its error messages: without the builder's home folder.
sources=$(cd "$(dirname "$1")/.." && pwd)
RUSTFLAGS="--remap-path-prefix=${CARGO_HOME:-$HOME/.cargo}=cargo --remap-path-prefix=$sources=phomic"
export RUSTFLAGS
cargo build --release --locked --quiet --manifest-path "$1" --target-dir "$2"
cp "$2/release/libphomic_deepfilter.a" "$3"
