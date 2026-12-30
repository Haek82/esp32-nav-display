#!/bin/sh
# Regenerates the LVGL font C files in this directory (needs node + npx).
# Usage: sh gen_fonts.sh <dir with BarlowCondensed-SemiBold.ttf, inter-latin-600-normal.woff>
#   Barlow Condensed SemiBold: github.com/google/fonts ofl/barlowcondensed (OFL, see OFL-BarlowCondensed.txt)
#   Inter SemiBold (latin woff): npm @fontsource/inter  (OFL, see OFL-Inter.txt)
set -e
SRC="${1:-.}"
cd "$(dirname "$0")"
# Numbers: digits and punctuation, N E S W, unit letters. Sizes 42/52/62/76 stay numeric only.
NUMSYM=' %+-.,:/0123456789°NESWVAhkmnstfdCF'
for s in 42 52 62 76; do
  npx --yes lv_font_conv --font "$SRC/BarlowCondensed-SemiBold.ttf" --size $s --bpp 4 --no-compress --no-kerning \
    --symbols "$NUMSYM" --format lvgl --lv-include lvgl.h --lv-font-name nd_num_$s -o nd_num_$s.c
done
for s in 24 34; do
  npx --yes lv_font_conv --font "$SRC/BarlowCondensed-SemiBold.ttf" --size $s --bpp 4 --no-compress --no-kerning \
    -r 0x20-0x7E -r 0xB0 -r 0xB1 --format lvgl --lv-include lvgl.h --lv-font-name nd_num_$s -o nd_num_$s.c
done
for s in 12 14 15 18; do
  npx --yes lv_font_conv --font "$SRC/inter-latin-600-normal.woff" --size $s --bpp 4 --no-compress --no-kerning \
    -r 0x20-0x7E -r 0xA0-0xFF -r 0x2013-0x2014 -r 0x2022 -r 0x2026 --format lvgl --lv-include lvgl.h --lv-font-name nd_ui_$s -o nd_ui_$s.c
done
# keep local paths out of the generated files
sed -i 's#--font [^ ]*#--font <src>#' nd_*.c
