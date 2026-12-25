#!/usr/bin/env bash
# The AVX twin of trial/build_online.sh (docs/AVX_PLAN.md): the same game build for processors with AVX but without
# AVX2 / FMA (-DSNC_CPU=avx). tools/make_patcher.py takes its runtime objects from here (patcher/lib/avx).
# Same generated code, options and profile. Run trial/build_online.sh FIRST: it regenerates the code, this does not.
#   bash trial/build_online_avx.sh        (from snc_pc)
# The folder is build_online_avx (~0.6 GB); SNC_BUILD_AVX=<folder> puts it elsewhere (make_patcher.py reads the same
# variable; a folder outside snc_pc leaves its own path in the objects' debug info: not for a release).
set -euo pipefail
cd "$(dirname "$0")/.."
source toolchain/env.sh
GEN="$(pwd)/trial/dolrecomp_player/generated"
OUT="${SNC_BUILD_AVX:-build_online_avx}"
if [ ! -f "$GEN/generated.h" ]; then
    echo "no generated code in $GEN: run  bash trial/build_online.sh  first" >&2
    exit 1
fi
cmake -S port -B "$OUT" -G Ninja -DCMAKE_BUILD_TYPE=Release -DSNC_CPU=avx -DSNC_PLAYER=ON -DSNC_ONLINE=ON "-DSNC_GENERATED=$GEN" \
    -DSNC_PGO=use "-DSNC_PGO_DATA=$(pwd)/trial/snc_player.profdata" > build_online_avx_cfg.log
cmake --build "$OUT"
SNC_MODS=none SNC_MEMCARD=none "$OUT/snc_harness.exe" orig/main.dol test
