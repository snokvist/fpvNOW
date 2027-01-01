#!/bin/bash
# fpvNOW's installer, for a PC and the Steam Deck. INSTALL.md says what each step is for.
#
#   ./install.sh --gui        the steps below from a window, as the icon "Install fpvNOW" does
#   ./install.sh              copy the program and add it to the menu; no root
#   ./install.sh --system     access to the USB adapters (asks for the sudo password)
#   ./install.sh --card       the Steam Deck LCD's built-in RTL8822CE (asks for the sudo password; read INSTALL.md first)
#   ./install.sh --steam      add fpvNOW to the Steam library (SteamOS, with Steam running)
#   ./install.sh --check      look and report; changes nothing
#   ./install.sh --uninstall  take it all away again, except your settings and videos
#
# FPVNOW_DIR=/some/folder installs elsewhere (give it to every step).
set -u
SRC=$(cd "$(dirname "$(readlink -f "$0")")" && pwd)
PRODUCT=$(cat /sys/class/dmi/id/product_name 2>/dev/null)
STEAMOS=; grep -qs '^ID=steamos' /etc/os-release && STEAMOS=1
if [ -n "$STEAMOS" ]; then DIR=${FPVNOW_DIR:-$HOME/Applications/fpvNOW}; else DIR=${FPVNOW_DIR:-$HOME/.local/opt/fpvnow}; fi
MENU=${XDG_DATA_HOME:-$HOME/.local/share}/applications/fpvnow.desktop
RULES=/etc/udev/rules.d/70-fpvnow.rules
BLACKLIST=/etc/modprobe.d/fpvnow-8822bu.conf
KEEP=/etc/atomic-update.conf.d/fpvnow.conf
SUDOERS=/etc/sudoers.d/zz-fpvnow
PROGRAMS="fpvnow fpvnow-v3 now_link pci_rx pcie_direct_run.py mt_link.sh mt7921_run.sh pcie_vfio_bind.sh fpvnow.sh install.sh VERSION"

ok() { echo "OK    $*"; }
note() { echo "NOTE  $*"; }
bad() { echo "FIX   $*"; BAD=1; }
die() { echo "fpvNOW: $*" >&2; exit 1; }
GUI=
root() { if [ -n "$GUI" ]; then sudo -A "$@"; else sudo "$@"; fi; }
running() { pgrep -x 'fpvnow|now_link|pci_rx|fpvnow-sim' >/dev/null; }
not_root() { [ "$(id -u)" != 0 ] || die "run this as yourself, not with sudo: it asks for the password itself where it needs it"; }

# The built-in RTL8822CE's PCI address
card() { local d; for d in /sys/bus/pci/devices/*; do [ "$(cat "$d/vendor" "$d/device" 2>/dev/null | tr -d '\n')" = 0x10ec0xc822 ] && basename "$d" && return; done; return 1; }

keep() { # (SteamOS: a system update resets /etc, except for what such a file lists)
  [ -n "$STEAMOS" ] || return 0
  printf '%s\n' "$RULES" "$BLACKLIST" "$SUDOERS" | root tee "$KEEP" >/dev/null && echo "kept over SteamOS updates: $KEEP"
}

install_files() {
  not_root
  running && die "fpvNOW is running: end it first"
  [ -x "$SRC/fpvnow" ] || die "there is no fpvnow beside this script"
  mkdir -p "$DIR" || exit 1
  if [ "$SRC" != "$(readlink -f "$DIR")" ]; then
    if [ -d "$SRC/game" ]; then # the simulator, in a package that has it (the largest: first, before anything is replaced)
      rm -rf "$DIR/game.new"; cp -r "$SRC/game" "$DIR/game.new" || { rm -rf "$DIR/game.new"; die "could not write $DIR/game"; }
    elif [ -d "$DIR/game" ]; then echo "this package has no simulator: the one that is there stays"; fi
    if [ -e "$DIR/fpvnow" ]; then # the version before, to go back to
      rm -rf "$DIR/previous"; mkdir -p "$DIR/previous"
      for f in $PROGRAMS gst game; do [ -e "$DIR/$f" ] && cp -a "$DIR/$f" "$DIR/previous/"; done
      echo "the version before is in $DIR/previous"
    fi
    for f in $PROGRAMS; do cp "$SRC/$f" "$DIR/.new" && mv "$DIR/.new" "$DIR/$f" || die "could not write $DIR/$f"; done
    [ ! -d "$DIR/game.new" ] || { rm -rf "$DIR/game" && mv "$DIR/game.new" "$DIR/game"; } || die "could not write $DIR/game"
    mkdir -p "$DIR/gst" "$DIR/system" "$DIR/art" && cp "$SRC"/gst/* "$DIR/gst/" && cp "$SRC"/art/* "$DIR/art/" && cp "$SRC"/system/* "$DIR/system/" && cp -r "$SRC"/*.md "$SRC/licenses" "$DIR/" || die "could not write to $DIR"
  fi
  mkdir -p "$(dirname "$MENU")"
  { echo "[Desktop Entry]"; echo "Type=Application"; echo "Name=fpvNOW"; echo "Comment=Low-latency FPV video, analog and digital"
    echo "Exec=\"$DIR/fpvnow.sh\"$([ -z "$STEAMOS" ] && echo " --window")"
    echo "Icon=$DIR/art/fpvnow.png"; echo "Terminal=false"; echo "Categories=AudioVideo;Video;"; echo "StartupWMClass=fpvnow"; } > "$MENU"
  echo "installed $(cat "$DIR/VERSION") in $DIR, menu entry $MENU"
  echo; echo "Next: $DIR/install.sh --check"
}

system() {
  not_root
  root install -m 644 "$SRC/system/70-fpvnow.rules" "$RULES" || die "not installed"
  echo "installed $RULES"
  if [ -n "$STEAMOS" ]; then # (the kernel's driver would take an 8812BU first)
    echo "blacklist rtw88_8822bu" | root tee "$BLACKLIST" >/dev/null && echo "installed $BLACKLIST"
    keep
  fi
  root udevadm control --reload && root udevadm trigger --subsystem-match=usb --action=add
  root udevadm trigger --subsystem-match=tty --sysname-match='ttyACM*' --sysname-match='ttyUSB*' --action=add
  echo "Now unplug the adapter and plug it in again."
}

card_access() {
  not_root
  local c; c=$(card) || die "this computer has no RTL8822CE$([ "$PRODUCT" = Galileo ] && echo ": the Steam Deck OLED has another Wi-Fi card, which fpvNOW cannot use")"
  [ -x "$DIR/pci_rx" ] || die "install fpvNOW first: ./install.sh"
  case $DIR in *[!A-Za-z0-9/._-]*) die "the folder's name $DIR has characters this step cannot take" ;; esac
  python3 -B "$DIR/pcie_direct_run.py" check "$c" | grep -E 'NOT an|no bus reset|IOMMU|cgroup|Xen|memory encryption|shares its bus' && die "the card cannot be used directly here (above)"
  local text="This lets fpvNOW take the built-in Wi-Fi card ($c) without asking for a password.

  - Every program that runs as $USER can then become root without a password, by way of fpvNOW's files.
  - While fpvNOW uses the card there is no Wi-Fi, and nothing limits which memory the card writes to.
  - If it ever cannot be given back, restart the computer."
  if [ -n "$GUI" ]; then ask "$text"$'\n\n'"Allow it?" || { echo "the built-in card: nothing changed"; return 0; }
  else echo; echo "$text"; echo; local a; read -r -p "Type yes to go on: " a; [ "$a" = yes ] || die "nothing changed"; fi
  local t; t=$(mktemp) || exit 1
  echo "$USER ALL=(root) NOPASSWD: /usr/bin/python3 -B $DIR/pcie_direct_run.py run *" > "$t"
  root visudo -cqf "$t" && root install -m 440 -o root -g root "$t" "$SUDOERS"; local r=$?
  rm -f "$t"; [ $r = 0 ] || die "not installed"
  echo "installed $SUDOERS"; keep
}

check() {
  BAD=
  local here=$DIR; [ -x "$here/fpvnow" ] || here=$SRC
  echo "fpvNOW $(cat "$here/VERSION" 2>/dev/null) in $here; $(. /etc/os-release; echo "$PRETTY_NAME ${VERSION_ID:-}"); ${PRODUCT:-unknown computer}"
  [ "$here" = "$DIR" ] || note "not installed yet: ./install.sh"
  local miss; miss=$(for f in fpvnow fpvnow-v3 now_link pci_rx; do ldd "$here/$f" 2>&1; done | grep -E 'not found' | sort -u)
  [ -z "$miss" ] && ok "every library is there" || bad "libraries missing (INSTALL.md, Libraries):"$'\n'"$miss"
  if command -v gst-inspect-1.0 >/dev/null; then
    if gst-inspect-1.0 vah265dec >/dev/null 2>&1; then ok "H.265 is decoded by the graphics chip (the system's plugin)"
    elif GST_PLUGIN_PATH=$here/gst GST_REGISTRY=$(mktemp -u) gst-inspect-1.0 vah265dec >/dev/null 2>&1; then ok "H.265 is decoded by the graphics chip (fpvNOW's own plugin)"
    else bad "no H.265 decoder: digital video will not show (INSTALL.md, Digital video). GStreamer here: $(gst-inspect-1.0 --version | sed -n 's/^GStreamer //p')"; fi
  else note "gst-inspect-1.0 is not there: H.265 decoding not checked"; fi
  local d id n=0 dev
  for d in /sys/bus/usb/devices/*; do
    [ -r "$d/idVendor" ] || continue; id=$(cat "$d/idVendor"):$(cat "$d/idProduct")
    case $id in
      0bda:b812 | 2357:012d | 2357:0138 | 2357:0115 | 2357:0116 | 0411:03d0 | 0b05:19aa | 13b1:0045) t="RTL8812BU: analog and digital" ;;
      0e8d:7961) t="MT7921AU: analog only, at USB 3" ;;
      0bda:8812 | 0bda:c812 | 0bda:a81a | 0e8d:7612) t="digital only" ;;
      0bda:f72b) note "adapter $id at $(basename "$d"): an RTL8733BU is for the camera only, fpvNOW cannot use it"; continue ;;
      *) continue ;;
    esac
    n=$((n + 1)); dev=$(printf '/dev/bus/usb/%03d/%03d' "$(cat "$d/busnum")" "$(cat "$d/devnum")")
    [ -w "$dev" ] && ok "adapter $id at $(basename "$d") ($t), $(cat "$d/speed") Mbit/s$([ "$(cat "$d/speed")" -lt 5000 ] && [ "${t#RTL8812BU}" != "$t" ] && echo ", USB 2 for now: fpvNOW switches it to USB 3 when it starts")" || bad "adapter $id at $(basename "$d") ($t) may not be opened: ./install.sh --system, then plug it in again"
  done
  [ ! -e "$RULES" ] || cmp -s "$SRC/system/70-fpvnow.rules" "$RULES" || note "the access rules are another version's: ./install.sh --system"
  for d in /dev/ttyACM* /dev/ttyUSB*; do [ ! -e "$d" ] || [ -r "$d" ] || note "$d may not be opened (only for an ELRS receiver there): ./install.sh --system, then plug it in again"; done
  [ $n = 0 ] && note "no USB adapter that fpvNOW can use is plugged in"
  [ -n "$STEAMOS" ] && { [ -e "$KEEP" ] && ok "fpvNOW's system files are kept over SteamOS updates" || note "a SteamOS update will take the system files away: ./install.sh --system adds them to the keep list"; }
  local c; if c=$(card); then
    [ -e /run/devourer-direct.json ] && bad "the built-in RTL8822CE is in use, or was not given back: end fpvNOW, else restart the computer"
    [ -e "/sys/bus/pci/devices/$c/iommu_group" ] && note "built-in RTL8822CE $c: there is an IOMMU, so fpvNOW does not offer it"
    if sudo -n -l /usr/bin/python3 -B "$here/pcie_direct_run.py" run "$c" >/dev/null 2>&1; then ok "built-in RTL8822CE $c: fpvNOW may use it"
    else note "built-in RTL8822CE $c: not allowed yet (optional): ./install.sh --card"; fi
  elif [ "$PRODUCT" = Galileo ]; then note "Steam Deck OLED: its built-in Wi-Fi card cannot be used by fpvNOW; a USB adapter is needed"; fi
  [ -z "$BAD" ] && echo "Nothing to fix." || echo "See the lines with FIX."
  [ -z "$BAD" ]
}

steam() { # (Valve's own script; Steam keeps the entry by the path of fpvnow.sh, so an update does not need this again)
  not_root
  [ -x "$DIR/fpvnow.sh" ] || die "install fpvNOW first: ./install.sh"
  command -v steamos-add-to-steam >/dev/null || die "only on SteamOS. Elsewhere: Steam, Games, Add a Non-Steam Game, $DIR/fpvnow.sh"
  if [ -n "$(steam_ids)" ]; then echo "fpvNOW is in the Steam library already"
  else steamos-add-to-steam "$MENU" && echo "added to Steam: fpvNOW" || die "Steam did not take it. By hand: Add a Non-Steam Game, $DIR/fpvnow.sh"; fi
  for _ in 1 2 3 4 5 6 7 8; do [ -n "$(steam_ids)" ] && break; sleep 1; done
  local dir id n=0
  while read -r dir id; do # (pictures you chose yourself stay)
    mkdir -p "$dir/grid"
    [ -e "$dir/grid/${id}p.png" ] || [ -e "$dir/grid/${id}p.jpg" ] || { cp "$DIR/art/steam-cover.png" "$dir/grid/${id}p.png"; cp "$DIR/art/steam-wide.png" "$dir/grid/$id.png"
      cp "$DIR/art/steam-hero.png" "$dir/grid/${id}_hero.png"; cp "$DIR/art/steam-logo.png" "$dir/grid/${id}_logo.png"; n=$((n + 1)); }
  done < <(steam_ids)
  [ $n = 0 ] || echo "its pictures are in place; Steam shows them after it starts again"
}

# fpvNOW's entries in the Steam library: the user's config folder and the entry's number. Only reads Steam's file
steam_ids() {
  python3 -I - "$DIR/" "${FPVNOW_STEAM:-$HOME/.local/share/Steam}" <<'P'
import glob, re, struct, sys
for f in glob.glob(sys.argv[2] + "/userdata/*/config/shortcuts.vdf"):
    for m in re.finditer(rb"\x02appid\0(.{4})\x01AppName\0[^\0]*\0\x01Exe\0([^\0]*)\0", open(f, "rb").read(), re.S | re.I):
        if sys.argv[1].encode() in m[2]:
            print(f.rsplit("/", 1)[0], struct.unpack("<I", m[1])[0])
P
}

zen() { zenity --title="fpvNOW" --width=640 "$@" 2>/dev/null; }
ask() { zen --question --no-markup --ok-label="Allow" --cancel-label="Skip" --text="$1"; }

gui() { # (in a terminal of its own, which shows what is done)
  not_root
  command -v zenity >/dev/null || die "zenity is not there; the steps by hand: $0 --help"
  GUI=1
  local had="" opts=(); [ -x "$DIR/fpvnow" ] && had=1
  opts=(TRUE files "$([ -n "$had" ] && echo "Update fpvNOW to $(cat "$SRC/VERSION")" || echo "Install fpvNOW $(cat "$SRC/VERSION")")"
        "$(cmp -s "$SRC/system/70-fpvnow.rules" "$RULES" && echo FALSE || echo TRUE)" system "USB adapters and receivers: let fpvNOW open them (needs your sudo password)")
  [ -n "$STEAMOS" ] && opts+=("$([ -n "$had" ] && echo FALSE || echo TRUE)" steam "Add fpvNOW to the Steam library")
  card >/dev/null && opts+=(FALSE card "Built-in Wi-Fi card (RTL8822CE) as a receiver too: optional, read what it asks")
  [ -n "$had" ] && opts+=(FALSE uninstall "Uninstall fpvNOW (your settings and videos stay)")
  local pick; pick=$(zen --list --checklist --height=380 --text="What should be done?" --hide-header --column=x --column=id --column=what --hide-column=2 --print-column=2 --separator=" " "${opts[@]}") || exit 1
  case " $pick " in *" uninstall "* | *" system "* | *" card "*)
    if [ "$(passwd -S "$USER" 2>/dev/null | awk '{print $2}')" = NP ]; then # (a new Deck has none, and sudo then takes none)
      zen --info --no-markup --text="This computer has no admin (sudo) password yet. Choose one now, in the terminal window behind this one: type it twice. Nothing shows while you type. Keep it: system changes ask for it."
      passwd || die "no password was set"
    fi
    HELPER=$(mktemp) || exit 1; trap 'rm -f "$HELPER"' EXIT # (asks for the password: sudo's, never kept)
    printf '#!/bin/sh\nexec zenity --password --title="fpvNOW: your sudo password" 2>/dev/null\n' > "$HELPER"; chmod 700 "$HELPER"; export SUDO_ASKPASS=$HELPER ;;
  esac
  local log s r=0; log=$(mktemp)
  case " $pick " in *" uninstall "*) pick=uninstall ;; esac
  for s in $pick; do
    echo "== $s"
    case $s in files) (install_files) ;; system) (system) ;; steam) (steam) ;; card) (card_access) ;; uninstall) (uninstall) ;; esac 2>&1 | tee -a "$log"
    [ "${PIPESTATUS[0]}" = 0 ] || { r=1; break; }
  done
  [ "$pick" = uninstall ] || (check) 2>&1 | tee -a "$log"
  zen --text-info --height=460 --filename="$log" --title="fpvNOW: $([ $r = 0 ] && echo "done" || echo "a step failed")"; rm -f "$log"
  return $r
}

uninstall() {
  not_root
  running && die "fpvNOW is running: end it first"
  [ -e /run/devourer-direct.json ] && die "the built-in card is not given back yet: restart the computer first"
  local f there=; for f in "$RULES" "$BLACKLIST" "$SUDOERS" "$KEEP"; do [ -e "$f" ] && there="$there $f"; done
  # (sudoers.d can be closed to us: asked for by name all the same)
  [ -n "$there" ] || [ -n "$STEAMOS" ] && { root rm -fv "$RULES" "$BLACKLIST" "$SUDOERS" "$KEEP" && root udevadm control --reload; }
  for f in $PROGRAMS; do rm -f "$DIR/$f"; done
  rm -rf "$DIR/gst" "$DIR/game" "$DIR/game.new" "$DIR/system" "$DIR/art" "$DIR/licenses" "$DIR/previous"; rm -f "$DIR"/{INSTALL,DEPLOY-AI}.md "$DIR"/fpvnow.log{,.old} "$MENU"
  rmdir "$DIR" 2>/dev/null
  echo "gone. Left: your settings (${XDG_CONFIG_HOME:-$HOME/.config}/fpvnow$([ -d "$DIR" ] && echo ", $DIR")) and Videos/fpvNOW."
}

case ${1:-} in
  "") install_files ;;
  --system) system ;;
  --card) card_access ;;
  --steam) steam ;;
  --gui) gui ;;
  --check) check ;;
  --uninstall) uninstall ;;
  *) sed -n '2,12s/^# \{0,1\}//p' "$0"; exit 2 ;;
esac
