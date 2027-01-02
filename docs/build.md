# Building from source

```
git submodule update --init
git -C external/waybeam-sdr submodule update --init external/devourer
cmake -S . -B build && cmake --build build -j
```

Both `git` commands again after each pull: the first alone leaves devourer, the adapters' driver, at its old commit. (Not
`--recursive`: that also fetches the vendor drivers devourer was written from, some 470 MB that are not built.)

A clone from before 2026-12-26 has `external/wifi-sdr` and `external/mt-wifi-sdr`, which `external/waybeam-sdr` replaces. Git leaves both
folders: delete them (`release/build.sh` refuses while they are there). With a MediaTek card, build its driver again in the new folder, and
change a sudoers rule that names the old scripts.

Needs libusb-1.0, FFTW 3 (float), wayland-client, wayland-egl, wayland-protocols, libX11, EGL, GLES 3, FreeType,
fontconfig and GStreamer (base, good and bad).

Digital video (H.265, `src/h265.h`) is decoded by the graphics chip through GStreamer's VA-API plugin. SteamOS has the
rest of GStreamer but not that plugin: there its package's `libgstva.so` (`gst-plugin-va`, of the same version as the
Deck's GStreamer) goes into `gst/` beside `fpvnow`. The build also makes `now_link`, waybeam-now's link program: it
goes beside `fpvnow` too.

On a Rockchip board (RK3566: a Radxa Zero 3W) the board's own video decoder does it instead, where `/dev/mpp_service` and Rockchip's library `librockchip_mpp.so.1`
are there (`src/mpp.h`; `-DFPVNOW_MPP=ON`, which `-DFPVNOW_KMS=ON` brings along). Nothing of it is needed to build, and without it fpvNOW starts all the same. Its
pictures go to a layer of the display, which only the window straight on the screen has (`-DFPVNOW_KMS=ON`). A recording needs GStreamer's `h265parse` there;
analog video and Sim's picture are encoded by the board's own encoder, through the same library (`tests/record_board.cpp`, by hand, tries it with made-up pictures).

For a processor with AVX2 and FMA (x86-64-v3, since about 2015; the Steam Deck has them), `-DCMAKE_CXX_FLAGS=-march=x86-64-v3` makes a program that needs about
a fifth less of it to decode analog video (an eighth less in all), and ends with an illegal instruction on an older one. The package has both, `fpvnow` and `fpvnow-v3`, and `fpvnow.sh` takes the right one.

For another processor: `-DCMAKE_TOOLCHAIN_FILE=...`, which `now_link` and `pci_rx` get too (g++ 14 for arm64 with `-march=armv8.2-a+fp16` is what was tried,
the tests in an emulator). `-DFPVNOW_WAYLAND=OFF` and `-DFPVNOW_X11=OFF` leave out the window on Wayland or X11, and what each needs; with both off fpvNOW has
no window and does not start, unless `-DFPVNOW_KMS=ON` is there: the whole screen of a small board with no desktop (libdrm and libgbm; root, and no other
program on the screen). It is what fpvNOW takes with neither `WAYLAND_DISPLAY` nor `DISPLAY` set.
A system without any font: a `font/` folder beside `fpvnow` with `regular.ttf` and `bold.ttf` is what the menu then takes (Noto Sans is what it has on a PC and
the Deck). Without PulseAudio or PipeWire the sound goes to the first sound card, through ALSA.

## A MediaTek card

A MediaTek card (MT7922 or MT7921), on a workstation built for it: its SDR driver is waybeam-sdr's (its folder
`external/waybeam-sdr/mediatek`), built there for the running kernel. It needs the kernel headers, the mt76 source of that
kernel and an NDS32 assembler (that folder's README); on Ubuntu's 7.0 kernels:

```
cd external/waybeam-sdr/mediatek
NDS32_CROSS=/path/to/nds32le-elf- MT76_PATCH=$PWD/driver/mt76-sdr-ubuntu-7.0.patch tools/build.sh /path/to/mt76
```

That driver is for analog video and ExpressLRS. Digital video needs none of it: `now_link` takes the card by the kernel's own vfio-pci, for which
the computer's IOMMU has to be on. `mt_link.sh`, `mt7921_run.sh` and `pcie_vfio_bind.sh` from the build go beside `fpvnow`, and fpvNOW has to be
allowed `sudo` without a password for `/bin/bash .../mt_link.sh`. The card's firmware is the system's (`/lib/firmware/mediatek`; `zstd` or `xz` unpacks it).

The RTL8822CE needs nothing built for the kernel: `pci_rx`, `pcie_direct_run.py` and `now_link` from the build go beside `fpvnow`.

### An AIC8800D80 (Radxa Zero 3W)

The board's own Wi-Fi as a receiver for analog video, in progress ([radxa/](../radxa/README.md)). In the menu it is the built-in Wi-Fi. A folder `aic8800/` beside `fpvnow` has what
switches it: `sdr-up.sh`, `sdr-down.sh`, `chip.sh`, `fetch-firmware.sh` and `firmware.sha256` from waybeam-sdr's `aic8800/tools`, the two modules, built for exactly the
kernel that runs (`aic8800/driver/build.sh`), and `firmware/`, which `fetch-firmware.sh` gets. fpvNOW has to run as root. There is no Wi-Fi while it receives; the end of fpvNOW gives it back. For ExpressLRS by it, run the screen at 1920x1080 with 50, 60 or 100 Hz where you can (not 75): at 1280x720 the board's own HDMI output sends a line at 2450 MHz, and little or nothing is heard beside it (which mode disturbs what: waybeam-sdr's `aic8800/HDMI.md`).

### The package for the Radxa

On a PC: `release/build-radxa.sh VERSION` makes its build folder (Ubuntu 24.04 with its compiler and libraries for arm64) and the package. With the simulator: fpvnow-sim's
`release/radxa/build.sh OUTDIR` after that, and the package again with `GAME=OUTDIR`. With the built-in receiver: `AIC=/folder`, the `build/` that waybeam-sdr's
`aic8800/driver/build.sh` left: the two modules, and their source for `fpvnow-radxa-source.tar.gz`, which has to be handed on beside the package. On the board: unpack it, with the built-in receiver run
`aic8800/fetch-firmware.sh` once (it needs the internet, for some 600 kB from Radxa), and `fpvnow.sh` starts it;
what it has to say is in `fpvnow.log` beside it.

**To have it start with the board:** `./install-board.sh` in the unpacked folder, as root. It goes to `/opt/fpvnow`, fetches the firmware itself, and starts now and at each
power-on, and again when it ends; `/etc/init.d/S99fpvnow stop` ends it. A newer package's `install-board.sh` updates it and keeps settings and laps; `--uninstall` takes it away. waybeam-hub,
where it is there, no longer starts then: both want the screen and the radio. With the built-in receiver the board's own Wi-Fi is off while fpvNOW runs. What fpvNOW has to say is then in `/tmp/fpvnow/fpvnow.log`. After three starts in a row that did not last
30 s it is left out once, so that the board can be reached.

Without installing: settings, the camera's key and the simulator's laps are in the unpacked folder (`cfg/`, `.local/`): copy both to the new one at an update, and never hand on a folder that was used.

The modules fit one kernel image only. The board they were tried on runs 6.1.84 from github.com/radxa/kernel at 8b0634cfd2bc with sbc-groundstations' `configs/eachine_vrx_defconfig`,
with `CONFIG_MODVERSIONS`: its `Module.symvers` has to be that image's own.

### After an update

The MediaTek driver: again after each kernel update, and after each pull that moves `external/waybeam-sdr` (an older one goes on
working, without what the newer brings). It only runs on the card its radio tables were read from (waybeam-sdr's
identity gate).
