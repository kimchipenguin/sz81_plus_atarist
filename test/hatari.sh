#!/bin/zsh
# Starts the Atari build in Hatari with EmuTOS (autostart, no mouse needed to
# launch it):   test/hatari.sh [falcon|st]
#   falcon: 68020-60 build, VGA 640x480; st: 68000 build, low resolution
# Control+F: full screen on/off; mouse to the top edge: the icon bar.
set -eu
R=${0:A:h}/..; M=${1:-falcon}
D=${TMPDIR:-/tmp}/sz81-hatari-$M; rm -rf $D; mkdir -p $D
cp -R $R/data $D/data; cp $R/sz81.rsc $D/SZ81.RSC
if [[ $M == falcon ]]; then
	cp $R/sz81_68020-60.app $D/SZ81.APP
	set -- --machine falcon --cpu-exact off --dsp none --fpu 68882 --monitor vga --tos /Users/miajaap/Develop/atari-mint-sdl/etos512us.img
else
	cp $R/sz81.app $D/SZ81.APP
	set -- --machine st --monitor rgb --tos /Users/miajaap/Develop/atari-mint-sdl/etos256us.img
fi
printf '#a000000\r\n#b000000\r\n#d\r\n#E 98 11\r\n#Z 01 C:\\SZ81.APP@ @\r\n' > $D/EMUDESK.INF
exec hatari --memsize 4 --fast-forward on --sound off "$@" --harddrive $D
