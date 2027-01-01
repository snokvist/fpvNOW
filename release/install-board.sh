#!/bin/sh
# fpvNOW onto a board's own storage, and started with the board: for one with BusyBox's init and no desktop (Radxa Zero 3W). As root, from the unpacked package.
#   ./install-board.sh              install, or update what is there (settings, laps and the chip's firmware stay)
#   ./install-board.sh --uninstall  take it away again, settings too; recordings stay
set -eu
S=$(cd "$(dirname "$(readlink -f "$0")")" && pwd) D=/opt/fpvnow I=/etc/init.d
say() { echo "fpvNOW: $*"; }
die() { say "$*" >&2; exit 1; }
[ "$(id -u)" = 0 ] || die "run this as root"
[ -d $I ] && command -v start-stop-daemon > /dev/null || die "this board starts its programs in another way: nothing done"

if [ "${1:-}" = --uninstall ]; then
	[ ! -x $I/S99fpvnow ] || $I/S99fpvnow stop
	rm -rf $I/S99fpvnow $D $D.new $D.old
	[ ! -e $I/off.S99waybeam_hub ] || { mv $I/off.S99waybeam_hub $I/S99waybeam_hub; say "waybeam-hub starts with the board again"; }
	sync; say "gone"; exit 0
fi
[ $# = 0 ] || { sed -n '3,4s/^# *//p' "$0"; exit 2; }
[ "$S" != $D ] || die "this is the installed one: run the one of the new package"
[ -x "$S/fpvnow" ] || die "there is no fpvnow beside this script"

# The new one whole beside the old one first: if anything fails up to there, the old one stays as it is
[ -x $D/fpvnow ] || [ ! -d $D.old ] || { rm -rf $D; mv $D.old $D; } # (an update whose power was cut)
trap 'rm -rf $D.new' EXIT
rm -rf $D.new; mkdir -p /opt; cp -r "$S" $D.new || die "no room for it in /opt"
for d in cfg .local; do [ ! -e $D/$d ] || { rm -rf "$D.new/$d"; cp -a $D/$d $D.new/; }; done
if [ -d $D.new/aic8800 ]; then
	[ ! -d $D/aic8800/firmware ] || [ -d $D.new/aic8800/firmware ] || cp -r $D/aic8800/firmware $D.new/aic8800/
	sh $D.new/aic8800/fetch-firmware.sh > /dev/null || say "the firmware of the built-in receiver could not be fetched: with the internet there, run $D/aic8800/fetch-firmware.sh and restart"
fi
cp "$S/fpvnow-init.sh" $I/.fpvnow; chmod 755 $I/.fpvnow; sync

[ ! -x $I/S99fpvnow ] || $I/S99fpvnow stop
if [ -x $I/S99waybeam_hub ]; then # (it has the screen and the radio)
	$I/S99waybeam_hub stop || true; mv $I/S99waybeam_hub $I/off.S99waybeam_hub; say "waybeam-hub does not start with the board any more (--uninstall brings it back)"
fi
rm -rf $D.old; [ ! -e $D ] || mv $D $D.old; mv $D.new $D; mv $I/.fpvnow $I/S99fpvnow; sync; rm -rf $D.old
say "$(cat $D/VERSION) is in $D"
$I/S99fpvnow start
