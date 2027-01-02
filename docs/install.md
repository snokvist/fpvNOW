# Installing fpvNOW

fpvNOW shows analog and digital (waybeam-now) FPV video with little delay. This one package is for a PC and for the Steam Deck.

## What you need

- **A computer:** 64-bit Intel or AMD, with Ubuntu 24.04, SteamOS 3.9 or anything newer (glibc 2.38).
- **A USB Wi-Fi adapter:**

  | Adapter | Analog | Digital | ExpressLRS |
  |---|---|---|---|
  | RTL8812BU (such as TP-Link Archer T3U, T3U Plus) | yes, at USB 3 | yes | yes, at USB 3 |
  | RTL8812CU | no | yes | yes, at USB 2 too |
  | MT7921AU (USB ID `0e8d:7961`, such as EDUP AX3000) | yes, at USB 3, one of them at a time; not tried with fpvNOW yet | no | in Analog only, beside an RTL8812BU; not tried |
  | RTL8812EU | no | yes | no |
  | RTL8812AU, MT7612U | no | yes; not tried here | no |

- **Or a built-in card:** the Steam Deck **LCD**'s RTL8822CE works without a USB adapter, after an extra step (below). The Deck **OLED**
  has another card, which fpvNOW cannot use. A PC's MT7922 or MT7921 shows digital video where the IOMMU is on; for analog and ExpressLRS it needs a driver built for that very computer (all of it: [Building from source](https://github.com/snokvist/fpvNOW/blob/main/docs/build.md#a-mediatek-card)).

**ExpressLRS** is optional: your radio's sticks and your link's figures over the video, and the radio for Sim. One adapter does one thing at a time, so beside the video it
takes a second one, or a built-in card (the Deck LCD's too); in Sim one is enough. Over the air it is read on 2.4 GHz only, and not at every rate:
[which](https://github.com/snokvist/fpvNOW/blob/main/docs/using.md#analog). A receiver of your own on a USB serial adapter needs no Wi-Fi adapter for it, and works with any ExpressLRS, 900 MHz too.

**Transmitting:** digital video uses the adapter as a transmitter too (Retransmission, on by default). Which channels and how much
power are allowed depends on your country, and is up to you. With Retransmission off nothing is sent.

## Steam Deck

The same way as Decky Loader and EmuDeck. A mouse and keyboard help; without them the right trackpad is the mouse, and STEAM + X opens
the keyboard.

1. **STEAM button, Power, Switch to Desktop.**
2. In a browser, download `fpvnow_installer.desktop` from the newest release. (Firefox adds `.download` to its name: take that off.)
3. Drag it to the desktop and double-click it. If it asks, choose **Execute** or **Continue**.
4. Choose what to do. For a first install leave it as it is: program, USB adapters, Steam library.
   - It asks for your admin password. A new Deck has none: you then choose one, in the terminal window. Keep it.
5. **Unplug the adapter and plug it in again.**
6. The report at the end should say **Nothing to fix.**
7. Double-click **Return to Gaming Mode** on the desktop. fpvNOW is in the library, under Non-Steam.

**Without internet:** copy `fpvnow-linux-x86_64.tar.gz` to the Deck, right-click it, **Extract**, and double-click **Install fpvNOW** in the folder.

**To update or uninstall:** double-click the same icon again.

**No picture on its tile in Steam?** Tick **Add fpvNOW to the Steam library** (it is off for an update), then restart the Deck.

### The built-in card (LCD only)

It can be the only receiver, or help a USB adapter. In digital it can also transmit.

**Read this before you allow it:**
- **There is no Wi-Fi while fpvNOW uses it,** so no SSH, streaming or downloads. It comes back when fpvNOW ends.
- **The Deck does not go to sleep** meanwhile.
- **Nothing limits which memory the card writes to.** fpvNOW hands it one block of memory and checks it after, but a fault could still crash the
  Deck. Save your work in other programs first.
- **It needs root without a password.** Any program that runs as you could then become root by way of fpvNOW's files. If that is not fine on this
  Deck, use a USB adapter.
- **If the menu says it could not be given back to Wi-Fi, restart the Deck.** Nothing else helps, and nothing is broken.

To allow it, start the installer again and tick **Built-in Wi-Fi card**. In fpvNOW it is then a row of its own in the **Signal** tab.
To take it back: `sudo rm /etc/sudoers.d/zz-fpvnow`.

## PC

```
tar xzf fpvnow-linux-x86_64.tar.gz && cd fpvnow-*/
./install.sh              # to ~/.local/opt/fpvnow, with a menu entry
./install.sh --system     # lets you open the USB adapters, and an ELRS receiver on a USB serial port; asks for your password. Then plug the adapter in again
./install.sh --check      # looks at everything, changes nothing
```

**Libraries:** a desktop has most of them. If `--check` finds some missing, on Ubuntu:

```
sudo apt install libfftw3-single3 libusb-1.0-0 gstreamer1.0-plugins-base gstreamer1.0-plugins-good gstreamer1.0-plugins-bad
```

## First start

- **Analog:** open the menu (click the picture, or press M), **Channel**, and pick yours. With no picture it looks for transmitters by itself; **Update** looks again.
- **Digital:** choose **Digital** at the top of the menu, then **Channel**, and click your camera once it is found. For its settings, enter its passphrase
  as the **Camera key** (Camera settings).
- Try everything on the ground first. Changing the TX adapter, the camera's channel or its link mode stops the picture for some seconds.

## When something is wrong

Start with `./install.sh --check` in fpvNOW's folder (Deck: `~/Applications/fpvNOW`, PC: `~/.local/opt/fpvnow`).

| What you see | Why, and what to do |
|---|---|
| No adapter found, or it "may not be opened" | The USB step was not done, or the adapter was not plugged in again after it. |
| **UART says: No permission to open ttyACM0** | Run **USB adapters and receivers** in the installer (`./install.sh --system`), then plug the receiver in again. |
| **It worked, and stopped after a SteamOS update** | An update resets `/etc`. The installer puts its files on SteamOS's keep list; run **USB adapters and receivers** again if they went anyway. |
| Analog: no picture, "USB 2" in the log | Analog needs USB 3. Use a USB 3 port and cable or hub: a USB 2 one works for digital only. |
| Digital: "no H.265 decoder" | **Digital video**, below. |
| Two 8812BUs, one is starved | Put them on USB ports of their own, not behind one hub. |
| Two 8812BUs, "RX2 not open" | Another program has it, or it did not start: Signal says which. The other one goes on alone, and fpvNOW tries it again by itself, at least every 30 s. |
| Camera found, but "One-way" | The camera does not hear you: check that this adapter transmits (Signal, Retransmission, TX adapter). |
| Built-in card: "no huge page below 4 GiB found" | Memory is too full or broken up: close games, or restart the Deck. |
| Built-in card: "could not be given back" | Restart the Deck. |
| The Deck sleeps in the middle | fpvNOW does not keep it awake, except while it uses the built-in card. Set the sleep time in Steam's settings, or keep it on the charger. |

**Digital video** is decoded by the graphics chip (VA-API). SteamOS comes without the plugin for that, so fpvNOW brings it, in `gst/`. It must fit
SteamOS's GStreamer: this one is for version 1.28. If `--check` says it does not fit, look for a newer fpvNOW. A PC uses its own.

The log is `fpvnow.log` in fpvNOW's folder. **Settings** are in `~/.config/fpvnow`, or in `config/` beside the program if there is such a folder.
`camera_key` there is a secret: leave it out when you send files to somebody.

**Back to the version before:** end fpvNOW, then in its folder `cp -a previous/. .`

## Lessons learned

- **Do not give `fpvnow` a file capability on the Deck** (`setcap`, for more priority): Game Mode's performance overlay then crashes again and again, and
  the screen stalls each time. The Deck keeps up without.
- **Do not block the Deck's sleep** with another tool: a refused sleep has frozen Steam's interface.
- **Start with a USB adapter** and add the built-in card later. It is easier to see what is wrong.
- **Too close is as bad as too far:** within a metre or two the transmitter overloads the receiver, and the picture gets waves and lines.
- **An 8812BU is reserved for fpvNOW on the Deck:** the installer stops SteamOS from using it for ordinary Wi-Fi.
- **An MT7921AU that is the computer's Wi-Fi is taken for analog video:** as RX1, or as RX2 beside one 8812BU. Its network is gone until fpvNOW ends.
  Unplug it first, or start with `fpvnow --adapters 1` beside an 8812BU.
- **One viewer transmits to a camera.** A second one watches with Retransmission off.

## What has not been tried

Range, above all with the built-in card as the transmitter. Three adapters at once. SteamOS versions other than 3.9, and other systems for the Deck.
The RTL8812AU and MT7612U; an RTL8812EU on a PC (it runs on a Radxa Zero 3W); ExpressLRS by an MT7921AU.
