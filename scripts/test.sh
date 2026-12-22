#!/usr/bin/env bash
# 运行已构建的测试，不自动配置或构建。BUILD_DIR 可覆盖构建目录。
set -euo pipefail

cd "$(dirname "${BASH_SOURCE[0]}")/.."

BUILD_DIR="${BUILD_DIR:-build/cli/debug}"
if [[ ! -f "$BUILD_DIR/CTestTestfile.cmake" || ! -f "$BUILD_DIR/test_core.exe" ]]; then
    echo "错误: $BUILD_DIR 未构建，不自动构建。先运行 cmake --preset cli-debug && cmake --build --preset cli-debug" >&2
    exit 1
fi

ctest --test-dir "$BUILD_DIR" --output-on-failure --no-tests=error
