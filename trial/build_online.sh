#!/usr/bin/env bash
# The ONLINE player build for the online ISO patcher (python tools/make_patcher.py --online): the player build
# (no SnC tool) with the online lobby, on the player build's generated code and PGO profile (no retraining).
#   bash trial/build_online.sh        (from snc_pc)
set -euo pipefail
cd "$(dirname "$0")/.."
source toolchain/env.sh
GEN="$(pwd)/trial/dolrecomp_player/generated"
bash tools/regen.sh trial/dolrecomp_player trial/dolrecomp_patches.txt trial/dolrecomp_hooks_player.txt
cmake -S port -B build_online -G Ninja -DCMAKE_BUILD_TYPE=Release -DSNC_PLAYER=ON -DSNC_ONLINE=ON "-DSNC_GENERATED=$GEN" \
    -DSNC_PGO=use "-DSNC_PGO_DATA=$(pwd)/trial/snc_player.profdata" > build_online_cfg.log
cmake --build build_online
SNC_MODS=none SNC_MEMCARD=none ./build_online/snc_harness.exe orig/main.dol test
