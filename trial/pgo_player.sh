#!/usr/bin/env bash
# PGO for the player build (ISO patcher): instrumented build_player_pgo (player hooks, player generated code), the
# same training run as port/build.sh pgo, merged into trial/snc_player.profdata, then build_player rebuilt with it.
#   bash trial/pgo_player.sh        (from snc_pc; after trial/dolrecomp_player is generated)
set -euo pipefail
cd "$(dirname "$0")/.."
source toolchain/env.sh
GEN="$(pwd)/trial/dolrecomp_player/generated"
PRESS_TT="300:A:20,9300:START:8,9600:LEFT:8,9800:A:8,10300:A:8,10800:DOWN:8,10900:DOWN:8,11000:DOWN:8,11300:A:8,11800:A:8,12300:A:8,12800:A:30000"
cmake -S port -B build_player_pgo -G Ninja -DCMAKE_BUILD_TYPE=Release -DSNC_PLAYER=ON "-DSNC_GENERATED=$GEN" -DSNC_PGO=gen > build_player_pgo_cfg.log
cmake --build build_player_pgo
rm -f build_player_pgo/*.profraw
LLVM_PROFILE_FILE="$(pwd)/build_player_pgo/boot_%p.profraw" SNC_MODS=none SNC_MEMCARD=none SNC_HOSTINPUT=0 SNC_GFX=1 SNC_PRESS="$PRESS_TT" \
    ./build_player_pgo/snc_harness.exe orig/main.dol boot 9000000 > /dev/null 2>&1
llvm-profdata merge -o trial/snc_player.profdata build_player_pgo/*.profraw
cmake -S port -B build_player -G Ninja -DCMAKE_BUILD_TYPE=Release -DSNC_PLAYER=ON "-DSNC_GENERATED=$GEN" -DSNC_PGO=use \
    "-DSNC_PGO_DATA=$(pwd)/trial/snc_player.profdata" > build_player_cfg.log
cmake --build build_player
SNC_MODS=none SNC_MEMCARD=none ./build_player/snc_harness.exe orig/main.dol test
