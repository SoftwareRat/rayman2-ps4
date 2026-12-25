#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
BUILD_DIR="${1:-${ROOT_DIR}/build-ps4}"

export OO_PS4_TOOLCHAIN="${OO_PS4_TOOLCHAIN:-/opt/OpenOrbis-PS4-Toolchain}"

echo "=== Configuring Rayman 2 for PlayStation 4 (OpenOrbis) ==="
cmake -S "${ROOT_DIR}" -B "${BUILD_DIR}" -G Ninja \
  --toolchain "${ROOT_DIR}/tools/ps4-orbis.cmake" \
  -DCMAKE_BUILD_TYPE=Release

echo "=== Building Rayman 2 PS4 ELF, eboot.bin, and PKG ==="
cmake --build "${BUILD_DIR}"

echo ""
echo "=== Build complete! ==="
ls -lh "${BUILD_DIR}"/*.pkg "${BUILD_DIR}/ps4_pkg/eboot.bin"
