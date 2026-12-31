#!/bin/bash
# release/build.sh VERSION [OUTDIR]: the release, one package for a PC and the Steam Deck, and its source.
# GAME=/folder: with the simulator, as fpvnow-sim's release/build.sh made it (its source is not in this one's).
#
# Built in an Ubuntu 24.04 folder (glibc 2.39), so that it runs on that and everything newer. No root and no Docker: bwrap.
# The folder is made once in ~/.cache/fpvnow-release (about 2 GB). The checkout's committed state is what is built.
set -euo pipefail
V=${1:?usage: release/build.sh VERSION [OUTDIR]}; TOP=$(git -C "$(dirname "$0")" rev-parse --show-toplevel); OUT=$(realpath -m "${2:-$TOP/build/release}")
C=${XDG_CACHE_HOME:-$HOME/.cache}/fpvnow-release; R=$C/root; NAME=fpvnow-$V ASSET=fpvnow-linux-x86_64 # (the files' names without the version: a link to the newest release stays the same)
BASE=ubuntu-base-24.04.5-base-amd64.tar.gz BASE_SUM=e77b6f10c2590cef872b33ee9f635a0e3fd1f57fb074c0e52b5c7f56147a0c86
# SteamOS has GStreamer without its VA plugin: Arch's, of the same version as the Deck's GStreamer (SteamOS 3.9: 1.28.5)
VA=gst-plugin-va-1.28.5-2-x86_64.pkg.tar.zst VA_SUM=59c6ab7c52277714ba9ce005690ab43b74b6c883dded2f4514d47df8f752f457
PACKAGES="g++-14 gcc-14 cmake make pkg-config libwayland-bin libwayland-dev wayland-protocols libegl-dev libgles-dev libusb-1.0-0-dev
 libfreetype-dev libfontconfig-dev libfftw3-dev libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev nlohmann-json3-dev
 libxkbcommon-dev libx11-dev binutils-mipsel-linux-gnu xxd python3"

[ -z "$(git -C "$TOP" status --porcelain)" ] || { echo "there are changes that are not committed: a release is built from a commit" >&2; exit 1; }
[[ $V =~ ^[0-9A-Za-z.+-]+$ ]] || { echo "a version like 0.1.0" >&2; exit 1; }
[ -z "${GAME:-}" ] || { [ -x "$GAME/fpvnow-sim" ] && [ -f "$GAME/libfpvnow_link.so" ]; } || { echo "no fpvnow-sim with its libfpvnow_link.so in $GAME" >&2; exit 1; }

in_root() { # [bwrap options] -- COMMAND...
  local o=(); while [ "$1" != -- ]; do o+=("$1"); shift; done; shift
  bwrap --unshare-user --uid 0 --gid 0 --unshare-pid --die-with-parent --bind "$R" / --dev /dev --proc /proc --tmpfs /tmp \
    --ro-bind /etc/resolv.conf /etc/resolv.conf "${o[@]}" --clearenv --setenv PATH /usr/sbin:/usr/bin --setenv HOME /root --setenv LC_ALL C.UTF-8 "$@"
}
fetch() { # URL SHA256
  local f=$C/dl/${1##*/}; mkdir -p "$C/dl"; [ -f "$f" ] || { curl -fsSL "$1" -o "$f.part" && mv "$f.part" "$f"; }
  echo "$2  $f" | sha256sum -c --quiet
}

fetch "https://archive.archlinux.org/packages/g/gst-plugin-va/$VA" $VA_SUM
if [ "$(cat "$C/packages" 2>/dev/null)" != "$BASE $PACKAGES" ]; then
  fetch "https://cdimage.ubuntu.com/ubuntu-base/releases/24.04/release/$BASE" $BASE_SUM
  rm -rf "$R"; mkdir -p "$R" "$C/debs"; tar xzf "$C/dl/$BASE" -C "$R" --no-same-owner; rm -f "$R/etc/resolv.conf"; : > "$R/etc/resolv.conf"
  # shellcheck disable=SC2086
  in_root --bind "$C/debs" /var/cache/apt/archives -- bash -ec "mkdir -p /var/cache/apt/archives/partial; apt-get -qq -o APT::Sandbox::User=root update
    apt-get -qq -y -o APT::Sandbox::User=root --no-install-recommends --download-only install $(echo $PACKAGES)
    cd /var/cache/apt/archives; for d in *.deb; do dpkg-deb --fsys-tarfile \$d | tar x --no-same-owner --no-same-permissions --keep-directory-symlink -C /; done; ldconfig"
  echo "$BASE $PACKAGES" > "$C/packages"
fi

# The committed files, this repository's and its submodules' (not the vendor drivers under devourer, which are not built)
rm -rf "$C/src" "$C/build" "$C/build-v3" "$C/pack"; mkdir -p "$C/src/$NAME-source" "$C/build" "$C/build-v3" "$C/pack/$NAME"/{gst,system,licenses,art} "$OUT"
export_tree() { mkdir -p "$C/src/$NAME-source/$2"; git -C "$TOP/$1" archive HEAD | tar x -C "$C/src/$NAME-source/$2"; }
export_tree . .
for m in external/waybeam-sdr external/waybeam-sdr/external/devourer external/waybeam-now; do export_tree $m $m; done
SRC=$C/src/$NAME-source
echo "$V ($(git -C "$TOP" rev-parse --short HEAD))" > "$SRC/VERSION"

in_root --ro-bind "$SRC" /src --bind "$C/build" /build -- bash -ec "
  cmake -S /src -B /build -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=gcc-14 -DCMAKE_CXX_COMPILER=g++-14 \
    -DCMAKE_EXE_LINKER_FLAGS='-static-libstdc++ -static-libgcc' -DFPVNOW_MT_SDR:STRING=waybeam-sdr/mediatek
  nice cmake --build /build -j $(nproc)" > "$C/build.log" 2>&1 || { tail -30 "$C/build.log"; exit 1; }
# fpvnow once more for processors with AVX2 and FMA (fpvnow.sh takes the one or the other), with the tests: they are compiled the same way
in_root --ro-bind "$SRC" /src --bind "$C/build-v3" /build -- bash -ec "
  cmake -S /src -B /build -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=gcc-14 -DCMAKE_CXX_COMPILER=g++-14 -DCMAKE_C_FLAGS=-march=x86-64-v3 -DCMAKE_CXX_FLAGS=-march=x86-64-v3 \
    -DCMAKE_EXE_LINKER_FLAGS='-static-libstdc++ -static-libgcc' -DFPVNOW_MT_SDR:STRING=waybeam-sdr/mediatek
  nice cmake --build /build -j $(nproc) --target fpvnow \$(cd /src/tests && for t in *_test.cpp; do echo \${t%.cpp}; done)" > "$C/build-v3.log" 2>&1 || { tail -30 "$C/build-v3.log"; exit 1; }
for b in build build-v3; do # (77: skipped)
  for t in "$C/$b"/*_test; do "$t" > "$C/test.log" 2>&1 || [ $? = 77 ] || { tail -5 "$C/test.log"; echo "test ${t##*/} failed ($b)"; exit 1; }; done
done

P=$C/pack/$NAME
for f in fpvnow now_link pci_rx; do strip -o "$P/$f" "$C/build/$f"; done
strip -o "$P/fpvnow-v3" "$C/build-v3/fpvnow"
cp "$C"/build/{pcie_direct_run.py,mt_link.sh,mt7921_run.sh,pcie_vfio_bind.sh} "$SRC/VERSION" "$SRC"/release/{install.sh,fpvnow.sh} "$P/"
cp "$SRC/docs/install.md" "$P/INSTALL.md"; cp "$SRC/docs/deploy-ai.md" "$P/DEPLOY-AI.md"; cp "$SRC"/art/*.png "$P/art/"
cp "$SRC/release/70-fpvnow.rules" "$P/system/"
tar --zstd -xOf "$C/dl/$VA" usr/lib/gstreamer-1.0/libgstva.so > "$P/gst/libgstva.so"
cp "$SRC/LICENSE" "$P/licenses/fpvNOW-GPL-2.0.txt"; cp "$SRC/third_party/fpvdroid/LICENSE" "$P/licenses/fpvDROID.txt"
cp "$SRC/external/waybeam-sdr/external/devourer/src/mt7921/LICENSE-mt76" "$P/licenses/mt76.txt"; cp "$SRC/external/waybeam-sdr/external/devourer/src/mt7921u/LICENSE-birriasdr" "$P/licenses/BirriaSDR.txt"
cp "$SRC/external/waybeam-sdr/mediatek/LICENSES/BSD-3-Clause-Clear" "$P/licenses/BSD-3-Clause-Clear.txt"; cp "$SRC/external/waybeam-sdr/external/devourer/LICENSE" "$P/licenses/devourer.txt"; cp "$SRC/third_party/fpvdroid-osd/README.md" "$P/licenses/HDZero-font.md"
cp "$SRC/third_party/chakra-petch/OFL.txt" "$P/licenses/ChakraPetch-OFL.txt"
cp "$SRC/release/licenses-README.md" "$P/licenses/README.md"
cp "$SRC/release/Install fpvNOW.desktop" "$P/"
[ -z "${GAME:-}" ] || cp -rL "$GAME" "$P/game"
chmod 755 "$P/Install fpvNOW.desktop" "$P"/{fpvnow,fpvnow-v3,now_link,pci_rx,pcie_direct_run.py,install.sh,fpvnow.sh}

# Each adapter the program knows (waybeam-now's list, for digital; waybeam-sdr's of other makers' names, for analog too) is in the rule that opens it
for list in waybeam-now/src/capabilities.h waybeam-sdr/src/session.h; do
  ids=$(grep -oE '\{0x[0-9a-f]{4}, 0x[0-9a-f]{4}, ("|kPid)' "$SRC/external/$list" | grep -oE '0x[0-9a-f]{4}' | paste -d: - -) || { echo "no adapters found in $list"; exit 1; }
  for id in $ids; do
    grep -E "idVendor}==\"${id:2:4}\"" "$P/system/70-fpvnow.rules" | grep -q "${id: -4}" || { echo "not in 70-fpvnow.rules: $id ($list)"; exit 1; }
  done
done
for f in fpvnow fpvnow-v3 now_link pci_rx; do
  need=$(objdump -T "$P/$f" | grep -oE 'GLIBC_[0-9.]+' | sort -uV | tail -1); echo "$f needs $need"
  [ "$(printf '%s\n' GLIBC_2.39 "$need" | sort -V | tail -1)" = GLIBC_2.39 ] || { echo "$f would not run on Ubuntu 24.04"; exit 1; }
done
! grep -rlF "$HOME" "$P" || { echo "a path of this computer is in the package"; exit 1; }
T=$(git -C "$TOP" log -1 --format=%ct)
pack() { tar --sort=name --owner=0 --group=0 --numeric-owner --mtime="@$T" -C "$1" -c "$2" | gzip -n9 > "$OUT/$3"; }
pack "$C/pack" "$NAME" $ASSET.tar.gz; pack "$C/src" "$NAME-source" fpvnow-source.tar.gz
cp "$SRC"/release/{get.sh,fpvnow_installer.desktop} "$OUT/"
(cd "$OUT" && sha256sum $ASSET.tar.gz fpvnow-source.tar.gz > sha256sums.txt && ls -l | awk 'NR > 1 {print $5, $9}')
