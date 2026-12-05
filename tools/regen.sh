#!/usr/bin/env bash
# Regenerate the recompiled game code, touching only files whose content changed (so ninja recompiles only the
# chunks a patch / hook / emitter change really altered: a full rebuild is ~3 minutes, one chunk seconds).
#   bash tools/regen.sh [out dir] [patches file] [hooks file]
# defaults: trial/dolrecomp, trial/dolrecomp_patches.txt, trial/dolrecomp_hooks.txt. The recompiler writes into
# <out>_stage; changed / new files are copied into <out>/generated, files that no longer exist are removed.
set -euo pipefail
cd "$(dirname "$0")/.."
OUT=${1:-trial/dolrecomp}
PATCHES=${2:-trial/dolrecomp_patches.txt}
HOOKS=${3:-trial/dolrecomp_hooks.txt}
STAGE="${OUT}_stage"
rm -rf "${STAGE:?}"
# one C function per guest function (DOLRECOMP_FUNCTIONS, indexed dispatch): since 2026-11-23 the default
# (-6% with fast float measured together -20%; full builds ~45 s instead of ~3 min; kart physics per tick identical)
DOLRECOMP_FUNCTIONS="$(pwd)/trial/dolrecomp_functions.txt" DOLRECOMP_DISPATCH_LOOKUP=indexed \
DOLRECOMP_ENTRIES="$(pwd)/trial/dolrecomp_entries.txt" DOLRECOMP_HOOKS="$(pwd)/$HOOKS" \
DOLRECOMP_PATCHES="$(pwd)/$PATCHES" \
    ./thirdparty/DolRecomp/build/dolrecomp.exe -j"$(nproc)" --cpu gekko --gamecube orig/main.dol "$STAGE" > "$OUT.log"
python tools/sync_changed.py "$STAGE/generated" "$OUT/generated"
rm -rf "${STAGE:?}"
