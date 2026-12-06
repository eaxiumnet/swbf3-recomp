#!/bin/sh
# Fetch Dolphin's free GameCube/Wii system data into a run folder's fonts/:
# the boot ROM fonts (generated from Droid Sans, Apache-2.0, see
# font-licenses.txt) and dsp_coef.bin (Dolphin's free windowed-sinc
# resampling coefficients, from the Dolphin project, GPL-2.0-or-later).
# Downloaded at run time, never committed. Pinned commit and hashes below.
#   tools/get_dolphin_sys.sh <run folder>/fonts
DST=${1:?fonts dir}; C=a5e2a0d97307ef146879a6f46a86d728a3ac2e97
mkdir -p "$DST" && cd "$DST" || exit 1
for n in font_western.bin font_japanese.bin dsp_coef.bin font-licenses.txt; do
  curl -sSfL -o "$n" "https://raw.githubusercontent.com/dolphin-emu/dolphin/$C/Data/Sys/GC/$n" || exit 1
done
sha256sum -c <<'SUMS'
d7741279c2e8ec5c5fb318f8fbdd6de6bf583520d288e836a5383233a4238179  dsp_coef.bin
38f9f59d505bc4e2d86b0196706195f33ad72b7fe9d029cf263072cde19d044f  font_japanese.bin
4ad991be2b0aa305f09b90a79fc50f57833b30b008890b5ef1336cc3d9d0bae0  font_western.bin
5cf813ce581cbd1e8dc7d024f7190754842900d66300488bca6f1531fc1be86e  font-licenses.txt
SUMS
