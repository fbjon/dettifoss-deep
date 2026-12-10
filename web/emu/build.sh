#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# OMNI in the browser: the host simulator compiled to WebAssembly (Emscripten), plus its page.
#   [OM_VERSION=0.1] web/emu/build.sh  ->  build/emu/{index.html, worklet.js, og.png, omni.wasm, fonts/}
#   and build/emu/dettifoss-deep-emu-BRANCH-COMMIT.html, all of it in one file that opens from the disk
# Same sources and flags as host/build_host.sh (-ffp-contract=off, like the device).
set -e
cd "$(dirname "$0")/../.."
mkdir -p build/gen build/emu
[ -f build/gen/felucca_font.h ] || python3 tools/gen_font.py build/gen/felucca_font.h >/dev/null
python3 tools/gen_words.py firmware/words.tsv web/words build/gen/ann_words.h >/dev/null
BUILD="$(git describe --tags --always --dirty=+ 2>/dev/null | tr -cd 'A-Za-z0-9._+/:= -')"   # as tools/build.py
emcc -O2 -ffp-contract=off -std=gnu99 -Wall -Wno-unused-function -Wno-unused-parameter -Wno-unused-variable \
    -DOM_HOST -DOM_WEB "-DOM_VERSION=\"$(printf %s "${OM_VERSION:-DEV}" | tr a-z- A-Z' ')\"" \
    "-DOM_BUILD=\"${BUILD:-unknown}\"" -Ifirmware/src -Ifirmware/src/dsp -Ibuild/gen \
    --no-entry -sSTANDALONE_WASM -sSTACK_SIZE=1048576 -sINITIAL_MEMORY=33554432 -sFILESYSTEM=0 \
    -o build/emu/omni.wasm web/emu/omni_web.c firmware/src/dsp/drone.c
cp web/emu/index.html web/emu/worklet.js web/emu/og.png build/emu/
mkdir -p build/emu/fonts && cp web/emu/fonts/* build/emu/fonts/
python3 tools/pack_emu.py build/emu           # stamps the build on the page, and packs it into one file
python3 tools/make_ja.py build/emu >/dev/null   # the front page in Japanese, build/emu/ja
python3 tools/make_manual.py build/emu       # the manual's pages, build/emu/manual (its sounds once rendered:
                                              # tools/make_manual.py --renders)
echo "emu: build/emu ($(wc -c < build/emu/omni.wasm) B wasm)"
