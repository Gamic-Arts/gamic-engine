#!/usr/bin/env bash
# Builds the SDL_shadercross CLI (HLSL -> SPIR-V/MSL via DXC + SPIRV-Cross) into
# ~/.cache/gamic/toolchain. One-time, ~10-30 minutes (DXC is LLVM-based).
# CMake finds the result automatically (cmake/Shaders.cmake); override with -DGAMIC_SHADERCROSS=<path>.
set -euo pipefail

CACHE="${GAMIC_TOOLCHAIN_CACHE:-$HOME/.cache/gamic}"
PREFIX="$CACHE/toolchain"
SDL_TAG="release-3.4.18"
SHADERCROSS_COMMIT="1ff05bec573988a98ef9e0260b4da44f512b8367"
JOBS="$(sysctl -n hw.ncpu 2>/dev/null || nproc)"
mkdir -p "$CACHE" "$PREFIX"

if [ ! -f "$PREFIX/lib/cmake/SDL3/SDL3Config.cmake" ]; then
  echo "== SDL3 ($SDL_TAG, shared) -> $PREFIX"
  [ -d "$CACHE/SDL" ] || git clone --depth 1 --branch "$SDL_TAG" https://github.com/libsdl-org/SDL.git "$CACHE/SDL"
  cmake -S "$CACHE/SDL" -B "$CACHE/SDL/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$PREFIX" -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF
  cmake --build "$CACHE/SDL/build" -j "$JOBS"
  cmake --install "$CACHE/SDL/build"
fi

echo "== SDL_shadercross ($SHADERCROSS_COMMIT, vendored DXC + SPIRV-Cross)"
[ -d "$CACHE/SDL_shadercross" ] || git clone https://github.com/libsdl-org/SDL_shadercross.git "$CACHE/SDL_shadercross"
cd "$CACHE/SDL_shadercross"
git fetch -q origin && git checkout -q "$SHADERCROSS_COMMIT"
git submodule update --init --recursive --depth 1 --jobs 8
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$PREFIX" \
  -DCMAKE_INSTALL_PREFIX="$PREFIX" -DCMAKE_INSTALL_RPATH="$PREFIX/lib" \
  -DSDLSHADERCROSS_VENDORED=ON -DSDLSHADERCROSS_DXC=ON -DSDLSHADERCROSS_CLI=ON \
  -DSDLSHADERCROSS_SHARED=ON -DSDLSHADERCROSS_STATIC=OFF -DSDLSHADERCROSS_INSTALL=ON \
  -DSDLSHADERCROSS_INSTALL_RUNTIME=OFF
cmake --build build -j "$JOBS"
cmake --install build
echo "== done: $PREFIX/bin/shadercross"
"$PREFIX/bin/shadercross" --help 2>&1 | head -5 || true
