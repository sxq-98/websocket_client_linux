#!/usr/bin/env bash
set -euo pipefail

# 工程根目录
ROOT="$(cd "$(dirname "$0")" && pwd)"

# libwebsockets 静态库位置（根据你的当前结构）
ARCHIVE="$ROOT/build/libwebsockets.a"

# 输出文件
OUT="$ROOT/libwebsockets_analysis.txt"

if [ ! -f "$ARCHIVE" ]; then
  echo "找不到静态库: $ARCHIVE" >&2
  exit 1
fi

# 创建临时目录，用完自动删除
TMPDIR="$(mktemp -d)"
trap 'rm -rf "$TMPDIR"' EXIT

# 解包 .a 到临时目录
cd "$TMPDIR"
ar -x "$ARCHIVE"

# 统计每个 .o 的字节数，按大小从大到小排序，再格式化成 xxK / x.xK 写回 txt
# 输出格式：file_name sizeK，并在最后增加一行 TOTAL 总大小
{
  total_bytes=0
  for f in *.o; do
    size_bytes="$(stat -c%s "$f")"
    total_bytes=$((total_bytes + size_bytes))
    echo "$size_bytes $f"
  done | sort -nr | awk '
    {
      kb = $1 / 1024.0
      # >=10K 显示整数 K，小于 10K 显示 1 位小数，类似 9.5K、9.2K
      if (kb >= 10) {
        printf "%s %.0fK\n", $2, kb
      } else {
        printf "%s %.1fK\n", $2, kb
      }
      total_kb += kb
    }
    END {
      if (total_kb >= 10) {
        printf "TOTAL %.0fK\n", total_kb
      } else {
        printf "TOTAL %.1fK\n", total_kb
      }
    }
  '
} > "$OUT"

echo "已更新: $OUT"