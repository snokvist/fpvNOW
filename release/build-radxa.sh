#!/bin/bash
# release/build-radxa.sh VERSION [OUTDIR]: the package for a small board with no desktop (Radxa Zero 3W: arm64, glibc 2.39, Mesa, Rockchip's MPP).
# GAME=/folder: with the simulator, as fpvnow-sim's release/radxa/build.sh made it.
# AIC=/folder: with the board's own Wi-Fi as a receiver: the build/ that waybeam-sdr's aic8800/driver/build.sh left, for exactly the board's kernel: its two
#   modules, and their source (the vendor's, GPL-2.0), which goes into fpvnow-radxa-source.tar.gz. Hand the package on only with that file beside it.
#   The chip's firmware is AICSemi's, under terms of its own, and in neither: on the board aic8800/fetch-firmware.sh gets it from Radxa, once.
#
# Built on a PC in an Ubuntu 24.04 folder, with Ubuntu's compiler and libraries for arm64. No root and no Docker: bwrap.
# The folder is made once in ~/.cache/fpvnow-release-radxa (about 2 GB). The checkout's committed state is what is built.
# SHADERS=/folder: a .cache/ from the board; its mesa_shader_cache_db/ is taken, Mesa's shaders of the simulator: without it Sim's first start takes 12 s, not 4.4 (MEASURED).
#   Take it after a first start of a freshly unpacked package (else the game's own cache has a part of them), and anew when the game's shaders change.
#   They are for that Mesa and that chip; any other makes its own.
set -euo pipefail
V=${1:?usage: release/build-radxa.sh VERSION [OUTDIR]}; TOP=$(git -C "$(dirname "$0")" rev-parse --show-toplevel); OUT=$(realpath -m "${2:-$TOP/build/release-radxa}")
C=${XDG_CACHE_HOME:-$HOME/.cache}/fpvnow-release-radxa; R=$C/root; NAME=fpvnow-$V ASSET=fpvnow-radxa-zero3w
BASE=ubuntu-base-24.04.5-base-amd64.tar.gz BASE_SUM=e77b6f10c2590cef872b33ee9f635a0e3fd1f57fb074c0e52b5c7f56147a0c86
PACKAGES="g++-14-aarch64-linux-gnu gcc-14-aarch64-linux-gnu g++ cmake make pkg-config scons python3 binutils-mipsel-linux-gnu xxd qemu-user-static nlohmann-json3-dev fonts-noto-core fonts-dejavu-mono"
ARM="libc6-dev libegl-dev libgles-dev libgbm-dev libdrm-dev libusb-1.0-0-dev libfreetype-dev libfontconfig-dev libfftw3-dev libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev"
LIBS="libfftw3f.so.3 libfontconfig.so.1 libfreetype.so.6 libexpat.so.1 libpng16.so.16 libz.so.1 libbz2.so.1.0 libbrotlidec.so.1 libbrotlicommon.so.1" # (the board has the others)
LIBS_OF="libfftw3-single3 libfontconfig1 libfreetype6 libexpat1 libpng16-16t64 zlib1g libbz2-1.0 libbrotli1"

[ -z "$(git -C "$TOP" status --porcelain)" ] || { echo "there are changes that are not committed: a release is built from a commit" >&2; exit 1; }
[[ $V =~ ^[0-9A-Za-z.+-]+$ ]] || { echo "a version like 0.1.0" >&2; exit 1; }
[ -z "${SHADERS:-}" ] || [ -d "$SHADERS/mesa_shader_cache_db" ] || { echo "no mesa_shader_cache_db in $SHADERS" >&2; exit 1; }
[ -z "${GAME:-}" ] || { [ -x "$GAME/fpvnow-sim" ] && [ -f "$GAME/libfpvnow_link.arm64.so" ]; } || { echo "no fpvnow-sim with its libfpvnow_link.arm64.so in $GAME" >&2; exit 1; }

[ -z "${AIC:-}" ] || { [ -f "$AIC/aic8800_fdrv.ko" ] && [ -f "$AIC/src/aic8800_fdrv/aic_sdr.c" ]; } || { echo "no modules with their src/ in $AIC" >&2; exit 1; }

in_root() { # [bwrap options] -- COMMAND...
  local o=(); while [ "$1" != -- ]; do o+=("$1"); shift; done; shift
  bwrap --unshare-user --uid 0 --gid 0 --unshare-pid --die-with-parent --bind "$R" / --dev /dev --proc /proc --tmpfs /tmp \
    --ro-bind /etc/resolv.conf /etc/resolv.conf "${o[@]}" --clearenv --setenv PATH /usr/sbin:/usr/bin --setenv HOME /root --setenv LC_ALL C.UTF-8 "$@"
}

if [ "$(cat "$C/packages" 2>/dev/null)" != "$BASE $PACKAGES $ARM" ]; then
  mkdir -p "$C/dl" "$C/debs"; f=$C/dl/$BASE
  [ -f "$f" ] || { curl -fsSL "https://cdimage.ubuntu.com/ubuntu-base/releases/24.04/release/$BASE" -o "$f.part" && mv "$f.part" "$f"; }
  echo "$BASE_SUM  $f" | sha256sum -c --quiet
  rm -rf "$R"; mkdir -p "$R"; tar xzf "$f" -C "$R" --no-same-owner; rm -f "$R/etc/resolv.conf"; : > "$R/etc/resolv.conf"
  S=$R/etc/apt/sources.list.d; sed -i 's/^Types: deb$/&\nArchitectures: amd64/' "$S/ubuntu.sources"
  printf 'Types: deb\nArchitectures: arm64\nURIs: http://ports.ubuntu.com/ubuntu-ports/\nSuites: noble noble-updates noble-security\nComponents: main universe\nSigned-By: /usr/share/keyrings/ubuntu-archive-keyring.gpg\n' > "$S/arm64.sources"
  # The packages for arm64 give libraries and headers only: their programs would take the place of this PC's
  in_root --bind "$C/debs" /var/cache/apt/archives -- bash -ec "rm -f /var/cache/apt/archives/*.deb; mkdir -p /var/cache/apt/archives/partial; dpkg --add-architecture arm64; A='-qq -o APT::Sandbox::User=root'; apt-get \$A update
    apt-get \$A -y --no-install-recommends --download-only install $PACKAGES $(printf '%s:arm64 ' $ARM)
    cd /var/cache/apt/archives; for d in *.deb; do case \$d in *_arm64.deb) no='--exclude=./usr/bin --exclude=./bin --exclude=./usr/sbin --exclude=./sbin --exclude=./usr/libexec';; *) no=;; esac
      dpkg-deb --fsys-tarfile \$d | tar x --no-same-owner --no-same-permissions --keep-directory-symlink \$no -C /; done; ldconfig"
  echo "$BASE $PACKAGES $ARM" > "$C/packages"
fi
cat > "$R/arm64.cmake" <<'END'
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_C_COMPILER aarch64-linux-gnu-gcc-14)
set(CMAKE_CXX_COMPILER aarch64-linux-gnu-g++-14)
set(CMAKE_LIBRARY_ARCHITECTURE aarch64-linux-gnu)
set(CMAKE_C_FLAGS_INIT "-march=armv8.2-a+fp16 -mtune=cortex-a55")
set(CMAKE_CXX_FLAGS_INIT "-march=armv8.2-a+fp16 -mtune=cortex-a55")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-static-libstdc++ -static-libgcc")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-static-libstdc++ -static-libgcc")
set(ENV{PKG_CONFIG_LIBDIR} /usr/lib/aarch64-linux-gnu/pkgconfig:/usr/share/pkgconfig)
set(CMAKE_CROSSCOMPILING_EMULATOR qemu-aarch64-static)
END

# The committed files, this repository's and its submodules' (not the vendor drivers under devourer, which are not built)
rm -rf "$C/src" "$C/build" "$C/pack"; mkdir -p "$C/src/$NAME-source" "$C/build" "$C/pack/$NAME"/{lib,font,licenses} "$OUT"
for m in . external/waybeam-sdr external/waybeam-sdr/external/devourer external/waybeam-now; do mkdir -p "$C/src/$NAME-source/$m"; git -C "$TOP/$m" archive HEAD | tar x -C "$C/src/$NAME-source/$m"; done
SRC=$C/src/$NAME-source
if [ -n "${AIC:-}" ]; then # the modules' source as the vendor has it: what they were built from, with our patch taken off again, where driver/build.sh looks for it
  S=$SRC/external/aic8800/src/SDIO/driver_fw/driver/aic8800; mkdir -p "$S"; git -C "$TOP" show HEAD:LICENSE > "$SRC/external/aic8800/LICENSE"
  # (aicwf_firmware_array.c is firmware for other chips as text. It is not compiled, and not ours to hand on)
  (cd "$AIC/src" && find . -type f \( -name '*.[ch]' -o -name Makefile -o -name Kconfig \) ! -name '*.mod.c' ! -name aicwf_firmware_array.c -print0 | tar c --null -T -) | tar x -C "$S"
  (cd "$S" && patch -s -R -p1 < "$SRC/external/waybeam-sdr/aic8800/driver/aic8800-sdr.patch") || { echo "the modules were not built with this aic8800-sdr.patch" >&2; exit 1; }
fi
echo "$V ($(git -C "$TOP" rev-parse --short HEAD))" > "$SRC/VERSION"
in_root --ro-bind "$SRC" /src --bind "$C/build" /build -- bash -ec "
  cmake -S /src -B /build -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=/arm64.cmake -DFPVNOW_KMS=ON -DFPVNOW_WAYLAND=OFF -DFPVNOW_X11=OFF -DFPVNOW_MT_SDR:STRING=waybeam-sdr/mediatek
  nice cmake --build /build -j ${JOBS:-$(nproc)} --target fpvnow now_link" > "$C/build.log" 2>&1 || { tail -30 "$C/build.log"; exit 1; }

P=$C/pack/$NAME; L=$R/usr/lib/aarch64-linux-gnu
for f in fpvnow now_link; do in_root --bind "$C" /c -- aarch64-linux-gnu-strip -o "/c/pack/$NAME/$f" "/c/build/$f"; done
for l in $LIBS; do cp -L "$L/$l" "$P/lib/"; done; for p in $LIBS_OF; do cp "$R/usr/share/doc/$p/copyright" "$P/licenses/$p.txt"; done
for w in Regular Bold; do cp "$R/usr/share/fonts/truetype/noto/NotoSans-$w.ttf" "$P/font/${w,}.ttf"; done; cp "$R/usr/share/doc/fonts-noto-core/copyright" "$P/licenses/NotoSans-OFL.txt"
cp "$SRC/release/fpvnow-board.sh" "$P/fpvnow.sh"; cp "$SRC"/release/{install-board,fpvnow-init}.sh "$P/"; cp "$SRC/VERSION" "$P/"; D=$SRC/external/waybeam-sdr
cp "$SRC/LICENSE" "$P/licenses/fpvNOW-GPL-2.0.txt"; cp "$SRC/third_party/fpvdroid/LICENSE" "$P/licenses/fpvDROID.txt"; cp "$SRC/third_party/fpvdroid-osd/README.md" "$P/licenses/HDZero-font.md"
cp "$SRC/third_party/chakra-petch/OFL.txt" "$P/licenses/ChakraPetch-OFL.txt"; cp "$D/mediatek/LICENSES/BSD-3-Clause-Clear" "$P/licenses/BSD-3-Clause-Clear.txt"
cp "$D/external/devourer/src/mt7921/LICENSE-mt76" "$P/licenses/mt76.txt"; cp "$D/external/devourer/src/mt7921u/LICENSE-birriasdr" "$P/licenses/BirriaSDR.txt"; cp "$D/external/devourer/LICENSE" "$P/licenses/devourer.txt"
# (the PC's text, without the part about the VA plugin, which is not in this package)
awk 'BEGIN { RS = ""; ORS = "\n\n" } !/libgstva/' "$SRC/release/licenses-README.md" > "$P/licenses/README.md"
echo '`lib/` and `font/`: Ubuntu 24.04'"'"'s, unchanged, each with its licence here (`lib*.txt`, `zlib1g.txt`, `NotoSans-OFL.txt`); their sources: https://packages.ubuntu.com, in these versions:' >> "$P/licenses/README.md"
for p in $LIBS_OF fonts-noto-core; do f=$(ls "$C/debs/${p}"_*.deb | tail -1); f=${f##*/}; f=${f%_*}; echo "- ${f%%_*} ${f#*_}" | sed 's/%3a/:/'; done >> "$P/licenses/README.md"
[ -z "${GAME:-}" ] || cp -rL "$GAME" "$P/game"
# (fpvnow.sh: HOME is the package's folder. Only Mesa's: others keep the board's own paths in .cache/)
[ -z "${SHADERS:-}" ] || { mkdir "$P/.cache"; cp -r "$SHADERS/mesa_shader_cache_db" "$P/.cache/"; }
if [ -n "${AIC:-}" ]; then
  mkdir "$P/aic8800"; cp "$AIC"/aic8800_{bsp,fdrv}.ko "$D"/aic8800/tools/{sdr-up.sh,sdr-down.sh,chip.sh,fetch-firmware.sh,firmware.sha256} "$P/aic8800/"
  cat >> "$P/licenses/README.md" <<'EOF'

`aic8800/*.ko`: the AIC8800 Wi-Fi driver, (C) AICSemi and RivieraWaves, GPL-2.0 (`fpvNOW-GPL-2.0.txt`; https://github.com/radxa-pkg/aic8800/issues/54), changed by fpvNOW's
authors to hand over radio samples (2026-12-31 and 2027-01-01). Their whole source is in `fpvnow-radxa-source.tar.gz`, which is where you got this package: `external/aic8800`, the change
`external/waybeam-sdr/aic8800/driver/aic8800-sdr.patch`, and `build.sh` beside it, which makes the modules from both. The kernel they are for: `docs/build.md` there.
The chip's firmware is AICSemi's and not in this package: `aic8800/fetch-firmware.sh` gets it from Radxa.
EOF
fi
chmod 755 "$P"/{fpvnow,now_link,fpvnow.sh,install-board.sh,fpvnow-init.sh}

# What each needs is in lib/ or on the board
HAS=" ld-linux-aarch64.so.1 libc.so.6 libm.so.6 libmvec.so.1 libdrm.so.2 libgbm.so.1 libEGL.so.1 libGLESv2.so.2 libusb-1.0.so.0 libglib-2.0.so.0 libgobject-2.0.so.0 libgstreamer-1.0.so.0 libgstapp-1.0.so.0 libgstbase-1.0.so.0 libgstvideo-1.0.so.0 libgstallocators-1.0.so.0 "
while read -r f; do
  objdump -p "$f" > "$C/needs"; for l in $(awk '$1 == "NEEDED" {print $2}' "$C/needs"); do [ -f "$P/lib/$l" ] || [[ $HAS == *" $l "* ]] || { echo "${f#"$P"/} needs $l, which is not in the package" >&2; exit 1; }; done
  need=$(grep -oE 'GLIBC_[0-9.]+' "$C/needs" | sort -uV | tail -1)
  [ "$(printf '%s\n' GLIBC_2.39 "$need" | sort -V | tail -1)" = GLIBC_2.39 ] || { echo "${f#"$P"/} needs $need" >&2; exit 1; }
done < <(find "$P" -type f \( -name '*.so*' -o -name fpvnow -o -name now_link -o -name fpvnow-sim \))
help=$(in_root --ro-bind "$P" /p -- qemu-aarch64-static /p/fpvnow --help 2>&1 || true); [[ $help == "usage: fpvnow"* ]] || { echo "$help"; echo "fpvnow does not start" >&2; exit 1; }
! grep -rlF "$HOME" "$P" || { echo "a path of this computer is in the package" >&2; exit 1; }
T=$(git -C "$TOP" log -1 --format=%ct)
pack() { tar --sort=name --owner=0 --group=0 --numeric-owner --mtime="@$T" -C "$1" -c "$2" | gzip -n9 > "$OUT/$3"; }
pack "$C/pack" "$NAME" $ASSET.tar.gz; pack "$C/src" "$NAME-source" fpvnow-radxa-source.tar.gz
(cd "$OUT" && sha256sum $ASSET.tar.gz fpvnow-radxa-source.tar.gz > sha256sums-radxa.txt && ls -l | awk 'NR > 1 {print $5, $9}')
