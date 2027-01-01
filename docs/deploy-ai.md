# Deploying fpvNOW to a Steam Deck with an AI agent

For an AI agent that sets up fpvNOW on somebody's Steam Deck, on the Deck itself or over SSH from another computer. For the owner: give your agent
this file and say "deploy fpvNOW to my Steam Deck by this guide". INSTALL.md (`docs/install.md` in the repository) has the background to every step.

## Rules for the agent

1. **Never ask for, read, store or pass on a password or the camera's passphrase.** The owner types them, on the Deck. No `sudo -S`, no password in a command,
   a file or the chat. Do not read `camera_key`.
2. **Ask the owner first, each time, and wait for a clear yes, before:** any `sudo` step, switching SSH on, allowing the built-in card (step 5), taking it for
   the first time (step 6), and a restart. Say what it does and how it is undone.
3. **Anything digital transmits**, unless Retransmission is off. Ask which channel and power are allowed where the owner is. Do not choose for them.
4. **Change nothing else.** No `steamos-readonly disable`, no pacman packages, no `setcap`, no kernel options, no sleep or power settings, no
   other sudo rules. If a step seems to need one, stop and tell the owner.
5. **Do not start, stop or replace fpvNOW while it may be in use.** `pgrep -x 'fpvnow|now_link|pci_rx'` must print nothing, and the owner must not be flying.
6. **Report what you saw, not what should be.** A step counts as done when its check has passed.

## 1. Look (changes nothing)

```
cat /sys/class/dmi/id/product_name                    # Jupiter: Deck LCD. Galileo: Deck OLED
. /etc/os-release; echo "$ID $VERSION_ID"             # steamos 3.9 or newer
passwd -S "$USER" | awk '{print $2}'                  # P: there is an admin password. NP: none yet
sudo -kn true 2>/dev/null && echo 'no password asked'  # somebody set sudo up that way
lspci -nn | grep -i 10ec:c822                         # the built-in RTL8822CE; nothing on an OLED
lsusb | grep -iE '0bda:(b812|8812|c812|a81a)|2357:(012d|0138|0115|0116)|0411:03d0|0b05:19aa|13b1:0045|0e8d:(7612|7961)'     # USB adapters fpvNOW knows
df -h ~ | tail -1; pgrep -ax 'fpvnow|now_link|pci_rx'
ls ~/Applications/fpvNOW 2>/dev/null                  # an fpvNOW from before. With install.sh in it: this is an update. Without: see below
```

**Stop and tell the owner if** it is not SteamOS, the version is older than 3.9, or it is an OLED with no USB adapter (nothing to receive with).

**No admin password (NP):** the owner opens Konsole on the Deck (Desktop Mode), runs `passwd`, and types one of their own.

**sudo asks for no password:** you can then run the `sudo` steps yourself, each one still only after the owner's yes (rule 2). Leave that setup as it
is, but tell the owner: a SteamOS update can take it away, and with it whatever relies on it. fpvNOW's own files (steps 3 and 5) are kept.

**An fpvNOW that was put there by hand** (no `install.sh` in its folder): replace it, after the owner's yes.

1. Look at what is in the folder. Anything that is not fpvNOW's (videos, notes): ask.
2. The owner takes its entry out of the Steam library: its page, the gear, **Manage**, **Remove non-Steam game**. While it is there, step 4
   takes it for the new one and adds nothing. Do not edit Steam's `shortcuts.vdf` while Steam runs: Steam writes over it.
3. `mv ~/Applications/fpvNOW ~/Applications/fpvNOW-old`, then step 2 below.
4. Copy the settings back, without reading the key: `mkdir -p ~/Applications/fpvNOW/config/fpvnow && cp -p
   ~/Applications/fpvNOW-old/config/fpvnow/{settings.json,camera_key} ~/Applications/fpvNOW/config/fpvnow/`. (They can also be in `~/.config/fpvnow`: then
   they stay where they are.)
5. Remove `fpvNOW-old` when everything below has passed, and only then.

**Working over SSH:** it is off on a new Deck. The owner runs `sudo systemctl enable --now sshd` in Konsole, and should know that this lets anybody on
the network try the password. To undo it: `sudo systemctl disable --now sshd`.

## 2. Install the program (no root)

From the newest release, or a file the owner gives you:

```
mkdir -p ~/Downloads/fpvnow && cd ~/Downloads/fpvnow
U=https://github.com/snokvist/fpvNOW/releases/latest/download
curl -fLO $U/fpvnow-linux-x86_64.tar.gz && curl -fLO $U/sha256sums.txt
grep ' fpvnow-linux-x86_64.tar.gz$' sha256sums.txt | sha256sum -c          # must say OK
tar xzf fpvnow-linux-x86_64.tar.gz && cd fpvnow-*/ && ./install.sh
```

It goes to `~/Applications/fpvNOW`. An update keeps the settings, and the programs from before in `previous/`.

## 3. Access to the USB adapters (root, ask first)

**The owner** runs this in Konsole on the Deck, since it asks for the password (if sudo asks for none: you, after a yes):

```
~/Applications/fpvNOW/install.sh --system
```

It writes three files: `/etc/udev/rules.d/70-fpvnow.rules` (access), `/etc/modprobe.d/fpvnow-8822bu.conf` (SteamOS leaves the 8812BU alone) and
`/etc/atomic-update.conf.d/fpvnow.conf` (keeps them over SteamOS updates, which otherwise reset `/etc`). Then: **unplug the adapter and plug it in again.**

Check:

```
~/Applications/fpvNOW/install.sh --check              # ends with "Nothing to fix.", exit code 0
```

Over SSH an adapter can show as FIX although it is right: access goes to whoever is logged in at the Deck's screen. The Deck must be awake and
past its login; `getfacl /dev/bus/usb/BUS/DEVICE` should list `user:deck:rw-`.

## 4. Steam library, and the first picture

Steam must be running. In Desktop Mode, on the Deck: `~/Applications/fpvNOW/install.sh --steam`. It also works in Game Mode, over SSH:

```
. /run/user/1000/gamescope-environment; export DISPLAY=${DISPLAY:-:0}; ~/Applications/fpvNOW/install.sh --steam
```

It should say `added to Steam: fpvNOW`. Or by hand: Steam, Add a Non-Steam Game, `~/Applications/fpvNOW/fpvnow.sh`.

**Its pictures show after Steam has started again.** From Desktop Mode, **Return to Gaming Mode** does that. In Game Mode the owner restarts the Deck, or,
over SSH and after a yes, since the screen goes dark for some seconds and a running game would end:

```
pgrep -af 'reaper SteamLaunch' | grep -v pgrep        # must print nothing: no game is running
sudo systemctl stop sddm; sleep 5; sudo systemctl start sddm
```

Ask the owner to switch the video transmitter or camera on, start fpvNOW and pick the channel. The log says how it went:

```
grep -E 'adapter [0-9]:|link:|no H.265|USB 2' ~/Applications/fpvNOW/fpvnow.log | tail
```

- **Analog is good:** `locked`, and over 90 % of lines locked.
- **Digital is good:** `both ways`, 0 fps only in the first line, lost close to 0 %.
- **`nothing heard`, or `searching` with 0 % of lines locked:** the transmitter or camera is off, on another channel, or is another camera. That is not a fault of the installation.

**The USB adapter should work before you go on.** With none, go on to step 5.

## 5. The built-in RTL8822CE (LCD only, optional, root, ask first)

Tell the owner all of this, in your own words, and ask:

- fpvNOW then takes the Wi-Fi card from SteamOS while it is used for video. **There is no Wi-Fi meanwhile.**
- Every program that runs as `deck` can then become root without a password. fpvNOW's files are the owner's, so no narrower sudo rule changes that.
- Nothing limits which memory the card writes to. A fault could crash the Deck.
- If it cannot be given back, only a restart brings Wi-Fi back.

First, see if it can work here (no root, changes nothing):

```
D=$(basename $(dirname $(grep -lx 0xc822 /sys/bus/pci/devices/*/device)))
python3 -B ~/Applications/fpvNOW/pcie_direct_run.py check $D
```

`other default routes: NONE` and `the only network is this card` are normal on a Deck. **Stop** at any of `there is an IOMMU`, `no bus reset`,
`shares its bus`, `no cgroup v2`, `memory encryption may be active`. SteamOS has the IOMMU off by itself. If it is on, somebody changed that: do not
change it back yourself.

After a yes, **the owner** runs `~/Applications/fpvNOW/install.sh --card` in Konsole and answers its question (if sudo asks for no password, you can:
`echo yes | ~/Applications/fpvNOW/install.sh --card`, for this one yes). It writes `/etc/sudoers.d/zz-fpvnow`, for the
runner alone, and puts it on the keep list. `--check` then says `built-in RTL8822CE ...: fpvNOW may use it`.

## 6. First use of the built-in card

**You lose the connection here.** The Deck's Wi-Fi goes: over SSH you are cut off, and an agent on the Deck cannot reach its model. So:

- Tell the owner before, and that it comes back by itself when fpvNOW ends.
- Start a run that ends by itself and is no child of your session. Then wait, connect again, and read.

With the owner's settings (they choose analog or digital, and the channel, before, in the menu):

```
systemd-run --user --unit=fpvnow-try --collect bash -c '
  . /run/user/1000/gamescope-environment 2>/dev/null; export DISPLAY=${DISPLAY:-:1}
  exec ~/Applications/fpvNOW/fpvnow.sh --seconds 20'
sleep 60                                              # taking the card, 20 s of video, giving it back
tail -40 ~/Applications/fpvNOW/fpvnow.log
ls /run/devourer-direct.json 2>&1                     # must be gone: the card is given back
ip -br link show wlan0; systemctl is-active devourer-direct     # wlan0 is there; "inactive"
```

The card is only used if its row in fpvNOW's **Signal** tab says **Video**. In the log: `RTL8822CE: ... kernel driver off`, then figures for it, and at the end
`RTL8822CE: ... restored`.

**If Wi-Fi is not back after two minutes**, the owner restarts the Deck. Do not try to reset the card, load drivers or delete
`/run/devourer-direct.json`: while that file is there the card may still write to memory.

## 7. Report to the owner

- What was installed, where, and which version (`cat ~/Applications/fpvNOW/VERSION`).
- Which system files were written, and that `install.sh --uninstall` takes them away.
- What you saw working, with the figures, and what was not tried.
- After the next SteamOS update, `install.sh --check` should still say `Nothing to fix.`
- What stays open: the admin password (theirs), SSH if it was switched on for this, the built-in card's sudo rule.

## Undo

| What | How |
|---|---|
| Only the built-in card's permission | `sudo rm /etc/sudoers.d/zz-fpvnow` |
| The version before | `cd ~/Applications/fpvNOW && cp -a previous/. .` |
| Everything, except settings and videos | `~/Applications/fpvNOW/install.sh --uninstall` |
| SSH, if it was switched on for this | `sudo systemctl disable --now sshd` |
