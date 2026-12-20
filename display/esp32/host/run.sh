#!/bin/sh
# Host preview + layout tests. Needs: g++, python3-PIL, LovyanGFX 1.2.7 in ~/Arduino/libraries and liblgfx.a
# built for LGFX_LINUX_FB (see README in the delivery folder).
set -e
cd "$(dirname "$0")"
../tools/assemble.sh > /dev/null
cmp ../shared/shiftlight.h /mnt/project-files/display_v7/stm32/Lib/shiftlight.h || { echo "FAIL: STM32 Lib/shiftlight.h differs from the ESP copy"; }
STM_LIB=/mnt/project-files/display_v7/stm32/Lib
gcc -std=c11 -O2 -Wall -Wextra -I$STM_LIB -c xlink/stm_side.c -o /tmp/xl_stm_side.o
gcc -std=c11 -O2 -Wall -Wextra -I$STM_LIB -c $STM_LIB/frame.c -o /tmp/xl_frame.o
g++ -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Wno-misleading-indentation -Wno-unused-function \
    -DHOST_PREVIEW -DLGFX_LINUX_FB -DUI_FB_DOUBLE=0 -I. -I$HOME/Arduino/libraries/LovyanGFX/src \
    host_main.cpp /tmp/xl_stm_side.o /tmp/xl_frame.o ${LGFX_LIB:-/tmp/hp/liblgfx.a} -lpthread -o ui_host
mkdir -p out && rm -f out/*
set +e
./ui_host; rc=$?
set -e
python3 - <<'PY'
from PIL import Image; import glob, os
os.chdir('out')
fs=sorted(glob.glob('*.ppm'))
for f in fs: Image.open(f).save(f[:-4]+'.png'); os.remove(f)
def sheet(names, out, cols=3):
    ims=[Image.open(n) for n in names]
    if not ims: return
    W,H=480,320; rows=(len(ims)+cols-1)//cols
    s=Image.new('RGB',(cols*(W+8)+8, rows*(H+8)+8),(40,40,40))
    for i,im in enumerate(ims): s.paste(im,(8+(i%cols)*(W+8), 8+(i//cols)*(H+8)))
    s.save(out)
for sc in ['normal','extreme','nodata','legacy','sim']:
    sheet(sorted(glob.glob('[0-9][0-9]_*_%s.png'%sc)) + sorted(glob.glob('pit_%s_*.png'%sc)), 'sheet_%s.png'%sc)
PY
exit $rc
