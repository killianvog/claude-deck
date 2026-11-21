#!/usr/bin/env bash
# Generate the UI fonts as LVGL 8 C fonts (4 bpp, ASCII 0x20-0x7E) into firmware/src/fonts/.
# All JetBrains Mono: Bold for titles, names, buttons and labels, Regular for body text.
#
#   JBM_DIR=/path/to/JetBrainsMono/fonts/ttf tools/brandfonts.sh
#
# JetBrains Mono is under the SIL Open Font License 1.1 (firmware/src/fonts/OFL.txt), so the
# generated .c files may be shared. The .ttf files themselves are not in this repo. Needs node (npx).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
JB=${JBM_DIR:?set JBM_DIR to the folder with JetBrainsMono-Regular.ttf and -Bold.ttf}
OUT="$ROOT/firmware/src/fonts"
cd "$JB"  # relative paths, so the generated headers don't carry a local path
conv() {  # name size font
  npx -y lv_font_conv@1.5.2 --no-compress --no-prefilter --bpp 4 --format lvgl --lv-include lvgl.h \
    --size "$2" --font "$3" -r 0x20-0x7E -o "$1.c"
  mv "$1.c" "$OUT/$1.c"
  echo "  firmware/src/fonts/$1.c"
}
conv brand_title 40 JetBrainsMono-Bold.ttf
conv brand_name  16 JetBrainsMono-Bold.ttf
conv brand_body  16 JetBrainsMono-Regular.ttf
conv brand_btn   15 JetBrainsMono-Bold.ttf
conv brand_label 11 JetBrainsMono-Bold.ttf
