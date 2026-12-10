#!/bin/bash
# Regenerate parameters from the KiCad board, export STLs, run clash checks, render previews.
set -e
cd "$(dirname "$0")"
python3 gen_params.py > /dev/null
mkdir -p out
for p in shell cap; do
  openscad -o out/$p.stl -D "part=\"$p\"" housing.scad 2>&1 | grep -E "ECHO|WARNING|ERROR|Simple|Volumes" || true
done
for p in clash_shell clash_cap clash_parts; do
  if openscad -o out/_clash.stl -D "part=\"$p\"" housing.scad 2>&1 | grep -q "top level object is empty"; then
    echo "$p: clear"; else echo "$p: INTERFERENCE"; fi
done
rm -f out/_clash.stl
img() { openscad -o out/$1.png --camera=${4:-0,0,2},$3,${5:-110} --projection=o \
        --imgsize=1200,900 --preview -D "part=\"$2\"" housing.scad 2>/dev/null; }
img iso        assembly  60,0,30
img iso_usb    check     65,0,-60
img exploded   exploded  60,0,30 0,0,2 200
img under      check     0,180,0
img usb_end    check     90,0,-90
img section_y  section_y 90,0,0
img section_y2 section_y2 90,0,0
img section_x  section_x 90,0,-90
img section_z  section_z 0,0,0
img parts      parts     55,0,150
img print      print     60,0,30 15,0,15 180
