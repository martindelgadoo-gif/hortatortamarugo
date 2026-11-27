#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Sampler fork: 2026 (Tamarugo)
# Host instructions per sample of the mix, by scenario, through callgrind (no hardware counter needed: a Linux VM, CI).
# Each scenario runs alone; only its measured 2 s render is counted. x86-64 instructions, so they are compared with
# each other (before / after), not with tests/drum_cost_ref.txt's numbers (the author's Mac).
#   tools/cost_grind.sh [SCENARIO ...]       default: idle heavy heavy_smpl
#   COST_EXTRA=cost_sampler.h                the sampler's scenarios too (tests/cost_sampler.h)
set -e
cd "$(dirname "$0")/.."
OUT=build/host/grind
mkdir -p "$OUT"
EX=""
[ -n "$COST_EXTRA" ] && EX="-DCOST_EXTRA=\"$COST_EXTRA\""
${CC:-cc} -O2 -g -Wall -Wno-unused-function -Wno-int-to-pointer-cast -Wno-macro-redefined -Wno-unused-variable \
    -Ibuild/gen -Ifirmware/src -Itests $EX -o build/host/cost_grind tests/cost_grind.c -lm
[ $# -eq 0 ] && set -- idle heavy heavy_smpl
for s in "$@"; do
    valgrind --tool=callgrind --collect-atstart=no --callgrind-out-file="$OUT/$s.out" build/host/cost_grind "$s" \
        > "$OUT/$s.txt" 2> "$OUT/$s.log" || { echo "cost_grind: $s failed"; cat "$OUT/$s.log" | tail -5; exit 1; }
    n=$(awk '{print $2}' "$OUT/$s.txt")
    ir=$(awk '/^(summary|totals):/ {print $2; exit}' "$OUT/$s.out")
    awk -v s="$s" -v ir="$ir" -v n="$n" 'BEGIN { printf "%-16s %8.1f instr/sample\n", s, ir / n }'
done
