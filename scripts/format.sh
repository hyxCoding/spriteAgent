#!/usr/bin/env bash
# ============================================================
# scripts/format.sh
# 用 clang-format 格式化项目里所有 .cpp / .hpp
#
# 用法:
#   ./scripts/format.sh                  格式化 src include cli tests examples
#   ./scripts/format.sh src tests        只格式化指定目录
#   ./scripts/format.sh -c               只检查不改文件(CI / pre-commit 用)
#   CLANG_FORMAT=/path/to/clang-format ./scripts/format.sh
#
# 规则来自项目根目录的 .clang-format,不用额外指定。
# 行尾: clang-format 的 LineEnding 默认 DeriveLF,输入 CRLF 输出仍是 CRLF,
#       不会被悄悄改成 LF(仓库里靠 core.autocrlf 在提交时转 LF)
#
# 版本: clang-format 跨版本会改变嵌套 braced-init-list 的排版,同一份代码在 23.1.4
#       和 21.x 上可能一个合规一个不合规。CI 里用 pip 钉死了 clang-format==23.1.4,
#       本地也请用同一个版本,否则会出现"本地过了 CI 不过"。
# ============================================================

set -uo pipefail

cd "$(dirname "${BASH_SOURCE[0]}")/.." || exit 1

# 与 .github/workflows/ci.yml 的 clang-format 版本保持一致
CLANG_FORMAT_VERSION="23.1.4"

# ---- 参数 ----
CHECK=0
DIRS=()
for arg in "$@"; do
    case "$arg" in
        -c | --check) CHECK=1 ;;
        -h | --help)
            echo "用法: ./scripts/format.sh [-c] [目录...]"
            echo "  -c, --check    只检查不改文件,有不合规的返回 1"
            echo "  CLANG_FORMAT   指定 clang-format 路径(默认从 PATH 找)"
            echo "  目录...        只格式化这些目录,默认 src include cli tests examples"
            exit 0
            ;;
        -*)
            echo "未知参数: $arg (用 -h 看用法)" >&2
            exit 2
            ;;
        *) DIRS+=("$arg") ;;
    esac
done
if [[ ${#DIRS[@]} -eq 0 ]]; then
    DIRS=(src include cli tests examples)
fi

# ---- clang-format 位置 ----
# 优先级: 环境变量 CLANG_FORMAT > PATH
if [[ -z "${CLANG_FORMAT:-}" ]]; then
    if command -v clang-format >/dev/null 2>&1; then
        CLANG_FORMAT="$(command -v clang-format)"
    else
        echo "错误: 找不到 clang-format。设置环境变量 CLANG_FORMAT=/path/to/clang-format" >&2
        exit 1
    fi
fi

# 版本必须和 CI 一致:跨版本会改变排版,否则会出现"本地过、CI 不过"
FOUND_VERSION="$("$CLANG_FORMAT" --version 2>/dev/null | sed -n 's/^clang-format version \([0-9.]*\).*/\1/p')"
if [[ "$FOUND_VERSION" != "$CLANG_FORMAT_VERSION" ]]; then
    echo "错误: clang-format 版本是 ${FOUND_VERSION:-未知},需要 $CLANG_FORMAT_VERSION (与 CI 一致)" >&2
    echo "      安装: python -m pip install clang-format==$CLANG_FORMAT_VERSION" >&2
    exit 1
fi

# ---- 前置检查 ----
for d in "${DIRS[@]}"; do
    [[ -d "$d" ]] || {
        echo "错误: 目录不存在: $d" >&2
        exit 1
    }
done
[[ -f .clang-format ]] || {
    echo "错误: 项目根目录没有 .clang-format" >&2
    exit 1
}

# ---- 收集文件 ----
mapfile -t FILES < <(find "${DIRS[@]}" -type f \( -name '*.cpp' -o -name '*.hpp' \) | sort)
if [[ ${#FILES[@]} -eq 0 ]]; then
    echo "错误: 在 ${DIRS[*]} 下没找到 .cpp / .hpp" >&2
    exit 1
fi

echo "clang-format: $CLANG_FORMAT"
"$CLANG_FORMAT" --version | sed 's/^/              /'
echo "检查目录    : ${DIRS[*]}"
echo "文件数      : ${#FILES[@]}"
echo

# ---- 先扫一遍,找出不合规的 ----
# --dry-run  只报告不写盘
# --Werror   需要改动时返回非 0,方便用退出码判断
NEED=()
for f in "${FILES[@]}"; do
    if ! "$CLANG_FORMAT" --dry-run --Werror "$f" >/dev/null 2>&1; then
        NEED+=("$f")
    fi
done

if [[ ${#NEED[@]} -eq 0 ]]; then
    echo "全部合规,${#FILES[@]} 个文件都不需要改动"
    exit 0
fi

# ---- 只检查模式 ----
if [[ $CHECK -eq 1 ]]; then
    echo "以下 ${#NEED[@]} 个文件不符合 .clang-format:"
    printf '  %s\n' "${NEED[@]}"
    echo
    echo "修复: ./scripts/format.sh"
    exit 1
fi

# ---- 格式化 ----
FAILED=0
for f in "${NEED[@]}"; do
    if ! "$CLANG_FORMAT" -i "$f"; then
        echo "格式化失败: $f" >&2
        FAILED=1
    fi
done

echo "已格式化 ${#NEED[@]} 个文件 (共 ${#FILES[@]} 个):"
printf '  %s\n' "${NEED[@]}"
echo

# ---- 复查:格式化后应该全部合规,不合规说明有问题 ----
LEFT=0
for f in "${NEED[@]}"; do
    if ! "$CLANG_FORMAT" --dry-run --Werror "$f" >/dev/null 2>&1; then
        echo "  仍不合规: $f" >&2
        LEFT=$((LEFT + 1))
    fi
done

if [[ $FAILED -ne 0 || $LEFT -ne 0 ]]; then
    echo "有 $LEFT 个文件格式化后仍不合规" >&2
    exit 1
fi
echo "复查通过,全部合规"
