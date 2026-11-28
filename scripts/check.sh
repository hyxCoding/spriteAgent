#!/usr/bin/env bash
# ============================================================
# scripts/check.sh
# 对项目全部源文件和头文件跑 clang-tidy 静态检查
#
# 用法:
#   ./scripts/check.sh                    检查 src/ include/ cli/ tests/ examples/
#   ./scripts/check.sh src include        只检查指定目录
#   ./scripts/check.sh -q                 只输出统计,不打印每条警告
#   ./scripts/check.sh -f                 自动修复低风险问题(会改源码)
#   ./scripts/check.sh -f src             只修指定目录
#   JOBS=8 ./scripts/check.sh             并行度(默认 4;fix 模式强制串行)
#   BUILD_DIR=build/release ./scripts/check.sh
#   ./scripts/check.sh > tidy.log 2>&1    存日志(在 Git Bash 里跑,PowerShell 不认 .sh)
#
# 前置: 需要 <BUILD_DIR>/compile_commands.json,先跑 cmake --preset debug
#       (脚本只做静态分析,不编译)
# ============================================================

set -uo pipefail

cd "$(dirname "${BASH_SOURCE[0]}")/.." || exit 1

BUILD_DIR="${BUILD_DIR:-build/debug}"
JOBS="${JOBS:-4}"

# ---- 参数 ----
QUIET=0
FIX=0
DIRS=()
for arg in "$@"; do
    case "$arg" in
        -q | --summary) QUIET=1 ;;
        -f | --fix) FIX=1 ;;
        -h | --help)
            echo "用法: ./scripts/check.sh [-q] [-f] [目录...]"
            echo "  -q, --summary  只输出统计,不打印每条警告"
            echo "  -f, --fix      自动修复低风险问题(串行执行,会改源码)"
            echo "  JOBS=N         并行度,默认 4(fix 模式强制 1)"
            echo "  BUILD_DIR=...  编译数据库目录,默认 build/debug"
            echo "  目录...        只检查这些目录,默认 src include cli tests examples"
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

# ---- 低风险自动修复的检查项 ----
# 只收"改完语义不变、diff 机械可读"的检查。命令行 -checks 会**完全覆盖**
# .clang-tidy 里的 Checks,所以用 -* 起头把其余全部显式关掉。
#
# 关于 misc-const-correctness(特意排除,踩过坑):
#   它不只看局部变量,还会对**函数参数**和**指针的 pointee** 建议 const,
#   而修复会直接改函数签名:
#     void stream_write(void* context, void* data, int size)
#       -> void* data 改成 const void*,和 stbi_write_func 的回调类型对不上
#     Command::Result do_list(Agent& agent, const std::string&)
#       -> Agent& 改成 const Agent&,和函数指针表的类型对不上
#   两条都会直接编译失败。选项也救不了:AnalyzeParameters=false 只能挡住引用参数,
#   pointee 那条没有任何开关(试过 AnalyzePointers / AnalyzeValues,都无效);
#   而 -config 会整个替换 .clang-tidy(HeaderFilterRegex 一丢,image.cpp 的警告
#   从 73 条涨到 420 条,全是 stb/json 头文件里的)。
#   所以它只作为**检查项**保留(照常报告),不进自动修复。
#
# 刻意排除的其他项:
#   readability-math-missing-parentheses
#                                      纯噪音:把 dst[i * 4 + 0] 改成 dst[(i * 4) + 0],
#                                      30 处全是不改也能跑的冗余括号,只让代码更难读
#   performance-enum-size              给枚举加底层类型,改变大小和 ABI
#   modernize-use-auto                 diff 太大,而且和 const 的交互不好审
#   modernize-return-braced-init-list  可能改变重载决议
#   performance-unnecessary-value-param
#   modernize-pass-by-value            改函数签名,可能影响调用方
#   readability-else-after-return
#   readability-simplify-boolean-expr  改控制流,机器改完不好审
#   cppcoreguidelines-pro-bounds-*     没有 fix,想修也修不了
#   bugprone-*                         同上
FIX_CHECKS=(
    misc-misplaced-const
    readability-trailing-comma
    readability-container-data-pointer
    readability-redundant-string-cstr
    readability-redundant-smartptr-get
    readability-qualified-auto
    modernize-use-nullptr
    modernize-use-override
    modernize-use-bool-literals
    modernize-use-equals-default
    modernize-use-equals-delete
    modernize-use-emplace
)
FIX_CHECKS_ARG="-*"
for _c in "${FIX_CHECKS[@]}"; do
    FIX_CHECKS_ARG+=",$_c"
done

# ---- clang-tidy 位置 ----
# 优先级: 环境变量 CLANG_TIDY > PATH > 本机 LLVM 安装路径
if [[ -z "${CLANG_TIDY:-}" ]]; then
    if command -v clang-tidy >/dev/null 2>&1; then
        CLANG_TIDY="$(command -v clang-tidy)"
    elif [[ -x "/d/clang+llvm-23.1.1-x86_64-pc-windows-msvc/bin/clang-tidy.exe" ]]; then
        CLANG_TIDY="/d/clang+llvm-23.1.1-x86_64-pc-windows-msvc/bin/clang-tidy.exe"
    else
        echo "错误: 找不到 clang-tidy。设置环境变量 CLANG_TIDY=/path/to/clang-tidy" >&2
        exit 1
    fi
fi

# ---- 前置检查 ----
[[ -d "$BUILD_DIR" ]] || {
    echo "错误: 构建目录不存在: $BUILD_DIR" >&2
    exit 1
}
[[ -f "$BUILD_DIR/compile_commands.json" ]] || {
    echo "错误: 缺少 $BUILD_DIR/compile_commands.json" >&2
    echo "      先跑: cmake --preset ${BUILD_DIR#build/}" >&2
    exit 1
}
for d in "${DIRS[@]}"; do
    [[ -d "$d" ]] || {
        echo "错误: 目录不存在: $d" >&2
        exit 1
    }
done

# ---- fix 模式: 强制串行 ----
# 修复会改文件。并行跑时,两个 .cpp 可能在同一时刻改同一个头文件(它俩都 include 了),
# 后写的覆盖先写的,文件就坏了,而且没法恢复。所以 fix 模式一律串行。
if [[ $FIX -eq 1 && "$JOBS" != "1" ]]; then
    echo "fix 模式强制串行 (JOBS=$JOBS -> 1):并行改文件会写坏同一个头文件" >&2
    JOBS=1
fi

# ---- 收集文件 ----
mapfile -t FILES < <(find "${DIRS[@]}" -type f \( -name '*.cpp' -o -name '*.hpp' \) | sort)
if [[ ${#FILES[@]} -eq 0 ]]; then
    echo "错误: 在 ${DIRS[*]} 下没找到 .cpp / .hpp" >&2
    exit 1
fi

echo "clang-tidy  : $CLANG_TIDY"
echo "编译数据库  : $BUILD_DIR/compile_commands.json"
echo "检查目录    : ${DIRS[*]}"
echo "文件数      : ${#FILES[@]}  (并行 $JOBS)"
if [[ $FIX -eq 1 ]]; then
    echo "模式        : fix  只修 ${#FIX_CHECKS[@]} 项低风险检查"
else
    echo "模式        : check"
fi
echo

# ---- 逐个跑,每个文件的输出单独落盘 ----
# 并行跑时多个进程往同一个 stdout 写会互相插队,所以先各写各的,最后按文件顺序合并
OUT="$(mktemp -d)"
# 用 find -delete 而不是 rm -rf:路径里带盘符时 rm -rf 会被某些环境的安全策略拦掉
trap 'find "$OUT" -type f -delete 2>/dev/null; rmdir "$OUT" 2>/dev/null' EXIT
export CLANG_TIDY BUILD_DIR OUT FIX FIX_CHECKS_ARG

tidy_one() {
    local f="$1"
    local log="$OUT/${f//\//_}.log"
    # --quiet                     去掉 "N warnings generated." 统计行
    # --extra-arg=-Wno-everything 静音 clang 编译器自身的诊断(stb/json/curl
    #                             会产出几万条),不影响 clang-tidy 的 check
    if [[ "${FIX:-0}" -eq 1 ]]; then
        # --fix                 只对"有自动修复"的诊断生效,没 fix 的照常只报告
        # --format-style=file   修完按项目根目录的 .clang-format 重排改动处
        "$CLANG_TIDY" -p "$BUILD_DIR" --quiet --extra-arg=-Wno-everything \
            -checks="$FIX_CHECKS_ARG" --fix --format-style=file "$f" >"$log" 2>&1
    else
        "$CLANG_TIDY" -p "$BUILD_DIR" --quiet --extra-arg=-Wno-everything "$f" >"$log" 2>&1
    fi
}
export -f tidy_one

printf '%s\0' "${FILES[@]}" | xargs -0 -n 1 -P "$JOBS" bash -c 'tidy_one "$1"' _

# ---- 输出 ----
if [[ $QUIET -eq 0 ]]; then
    for f in "${FILES[@]}"; do
        log="$OUT/${f//\//_}.log"
        [[ -f "$log" ]] || continue
        cat "$log"
    done
    echo
fi

# ---- 统计 ----
# 注意: 头文件既会被引用它的 .cpp 检查一遍,又会被单独跑一遍,同一处问题会出现多次,
# 所以除了总数再给一个去重后的数字,那个才是真实的问题条数
WARN=$(cat "$OUT"/*.log 2>/dev/null | grep -cE ': warning: ')
ERR=$(cat "$OUT"/*.log 2>/dev/null | grep -cE ': error: ')
DEDUP=$(cat "$OUT"/*.log 2>/dev/null | grep -E ': (warning|error): ' | sort -u | wc -l)

echo "============================================================"
echo "按检查项统计:"
cat "$OUT"/*.log 2>/dev/null \
    | grep -oE '\[[a-z0-9.,-]+\]$' \
    | tr -d '[]' \
    | sort | uniq -c | sort -rn \
    | awk '{printf "  %5d  %s\n", $1, $2}'
echo "------------------------------------------------------------"

# ---- fix 模式收尾 ----
if [[ $FIX -eq 1 ]]; then
    echo "warning: $WARN    error: $ERR    (去重后 $DEDUP 条,都是修复前的诊断)"
    echo
    if command -v git >/dev/null 2>&1 && git rev-parse --git-dir >/dev/null 2>&1; then
        CHANGED=$(git status --porcelain -- '*.cpp' '*.hpp' 2>/dev/null | wc -l | tr -d ' ')
        echo "工作区里已改动的 cpp/hpp: $CHANGED 个 (含本次 fix,也可能含你之前手工改的)"
        git status --short -- '*.cpp' '*.hpp' 2>/dev/null | sed 's/^/  /'
        echo
        echo "想逐行过一遍: git diff -- '*.cpp' '*.hpp'"
        echo "想整体撤回:   git checkout -- '*.cpp' '*.hpp'"
    fi
    echo
    echo "提示: 上面的统计是修复前的。再跑一次 ./scripts/check.sh 看还剩什么。"
    echo "      fix 只覆盖有自动修复的检查,其余问题需要手工改。"
    # fix 模式的退出码只看 error:解析失败才是真问题,剩下的 warning 本来就要人工判断
    [[ $ERR -gt 0 ]] && exit 1
    exit 0
fi

echo "warning: $WARN    error: $ERR    (去重后 $DEDUP 条)"

if [[ $WARN -gt 0 || $ERR -gt 0 ]]; then
    exit 1
fi
echo "干净"
