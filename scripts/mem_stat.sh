#!/bin/bash
# ─────────────────────────────────────────────────────────────
# 采一次内存快照
#   用法: ./scripts/mem_stat.sh <pid> <标签>
#   输出: 标签  VSS  RSS  |  VSS峰值  RSS峰值
#
# 数据来自 /proc/<pid>/status：
#   VmSize = VSS（虚拟地址空间）      VmRSS = RSS（驻留物理内存）
#   VmPeak = VSS 历史峰值             VmHWM = RSS 历史峰值（内核自动记录）
# ─────────────────────────────────────────────────────────────

pid=$1
tag=${2:-当前}

if [ -z "$pid" ] || [ ! -r "/proc/$pid/status" ]; then
    echo "$tag	[进程 ${pid:-?} 不存在]"
    exit 1
fi

awk -v tag="$tag" '
    BEGIN { vss = rss = peak = hwm = 0 }
    /^VmSize:/ { vss  = $2 }
    /^VmRSS:/  { rss  = $2 }
    /^VmPeak:/ { peak = $2 }
    /^VmHWM:/  { hwm  = $2 }
    END {
        printf "%s\tVSS=%8d kB\tRSS=%8d kB\t| 峰值 VSS=%8d kB\tRSS峰值=%8d kB\n",
               tag, vss, rss, peak, hwm
    }
' "/proc/$pid/status"