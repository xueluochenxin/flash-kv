#!/bin/bash
# ─────────────────────────────────────────────────────────────
# 内存三态测量：pool / stdlib / jemalloc
#   用法: ./scripts/mem_bench.sh
# ─────────────────────────────────────────────────────────────
set -u

cd "$(dirname "$0")/.." || exit 1

TMP=$(mktemp)                          # 报告（build/ 会被 make clean 删，所以放 /tmp）
STAGE=$(mktemp -d)                     # 三个二进制的临时存放区
trap 'rm -f "$TMP"; rm -rf "$STAGE"' EXIT

say() { echo "$@" | tee -a "$TMP"; }

say "==============================================="
say " 内存三态测量  $(date '+%F %T')"
say "==============================================="

# ── 前置检查：端口不能被占 ──
PORT=$(awk -F'[:,]' '/listen_port/ {gsub(/[^0-9]/, "", $2); print $2; exit}' config.json 2>/dev/null)
PORT=${PORT:-8888}

if command -v ss >/dev/null 2>&1 && ss -ltn 2>/dev/null | grep -q ":$PORT[^0-9]"; then
    say "[错误] 端口 $PORT 已被占用："
    ss -ltnp 2>/dev/null | grep ":$PORT[^0-9]" | sed 's/^/       /' | tee -a "$TMP"
    say "       先停掉：pkill -f flash_kv"
    exit 1
fi

# ── ① 编出三个二进制（先全放临时目录）──
for A in pool stdlib jemalloc; do
    echo "[构建] ALLOC=$A ..."
    make clean >/dev/null 2>&1
    if ! make -s ALLOC=$A >/dev/null 2>&1; then
        echo "[失败] ALLOC=$A 编译失败"
        exit 1
    fi
    cp flash_kv "$STAGE/flash_kv.$A" || exit 1
done

# 全部编完，再一次性放进 build/
mkdir -p build
cp "$STAGE"/flash_kv.* build/ || exit 1

echo "[构建] 完成："
ls -l build/flash_kv.* | sed 's/^/       /'
echo

# ── ② 逐个测量 ──
for A in pool stdlib jemalloc; do
    say "───── ALLOC=$A ─────"

    rm -rf data
    LOG="build/server.$A.log"

    if [ "$A" = "jemalloc" ]; then
        MALLOC_CONF=narenas:1 "./build/flash_kv.$A" >"$LOG" 2>&1 &
    else
        "./build/flash_kv.$A" >"$LOG" 2>&1 &
    fi
    PID=$!
    sleep 1

    # 进程没了就把服务端日志打出来，别静默失败
    if [ ! -r "/proc/$PID/status" ]; then
        say "  [错误] 服务进程已退出，日志 $LOG："
        sed 's/^/         /' "$LOG" | tee -a "$TMP"
        continue
    fi

    ./scripts/mem_stat.sh "$PID" "开始" | tee -a "$TMP"

    ./test/testcase1 >/dev/null 2>&1
    rc=$?
    if [ $rc -ne 0 ]; then
        say "  [警告] testcase1 返回 $rc"
    fi

    sleep 0.5

    ./scripts/mem_stat.sh "$PID" "结束" | tee -a "$TMP"

    kill -9 "$PID" 2>/dev/null
    wait "$PID" 2>/dev/null

    say ""
done

# ── ③ 报告落盘 ──
mkdir -p build
cp "$TMP" build/mem_report.txt
echo "结果已保存到 build/mem_report.txt"