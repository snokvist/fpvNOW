<h1 align="center"><img alt="fpvNOW" src="docs/images/logo.svg" width="460"></h1>
<p align="center">Low-latency FPV video for the PC and the Steam Deck, analog and digital.</p>
<p align="center">
    <a href="LICENSE"><img alt="License: GPL-2.0-only" src="https://img.shields.io/badge/license-GPL--2.0--only-ff5a1f"></a>
    <a href="https://github.com/snokvist/fpvNOW/releases"><img alt="GitHub release" src="https://img.shields.io/github/v/release/snokvist/fpvNOW?logo=github&color=ff5a1f"></a>
</p>

<p align="center"><img alt="fpvNOW full screen, its figures on two orange panels that lean with the sticks, then its menu opened over the picture, a scan for cameras on every channel, another tab, and closed again" src="docs/images/demo.webp" width="864"></p>
<p align="center"><sub>The app itself. The flight is drawn and the figures are made up, here and in the pictures below.</sub></p>

FPV goggles show one kind of video. fpvNOW turns a cheap USB Wi-Fi adapter into a receiver for two: **analog** video from any 5.8 GHz PAL or NTSC
transmitter, and **digital** H.265 video from a waybeam-now camera. The picture is drawn as soon as it is decoded, line by line.

Two adapters give one better picture: analog ones are merged line by line, digital ones fill each other's gaps. On the Steam Deck LCD the built-in
Wi-Fi card can be a receiver too, so it works with nothing plugged in.

Built on [fpvDROID](https://github.com/Auburn/fpvDROID)'s decoder and look, and [devourer](https://github.com/OpenIPC/devourer), the driver that
runs the adapters without the kernel.

> [!WARNING]
> This is early software, built with a lot of help from AI. Its range has not been measured. Do not fly by it alone: keep your drone in sight, and have a spotter.

## Install

| | How |
|---|---|
| **Steam Deck** | In Desktop Mode, download [`fpvnow_installer.desktop`](https://github.com/snokvist/fpvNOW/releases/latest/download/fpvnow_installer.desktop), and double-click it on the desktop |
| **PC**, Ubuntu 24.04 or newer | Unpack [`fpvnow-linux-x86_64.tar.gz`](https://github.com/snokvist/fpvNOW/releases/latest/download/fpvnow-linux-x86_64.tar.gz), and run `./install.sh`, then `./install.sh --system` |
| **Radxa Zero 3W**, also inside the Eachine VRX | Write the [ready-made image](https://github.com/snokvist/waybeam-sbc/releases/latest) (the `.img.xz`) to an SD card, which erases it, and start the board with it: fpvNOW is on its HDMI screen |
| **With an AI agent** | Give it the [deploy guide](docs/deploy-ai.md) for a Steam Deck |
| **From source** | [Building from source](docs/build.md) |

[Install](docs/install.md) has each step, what the built-in card needs, and what to do when something is wrong.

**Which adapter:** an **RTL8812BU** does everything, for example TP-Link's Archer T3U or T3U Plus. Others do only digital, or only analog: [the list](docs/install.md#what-you-need).

## Quick start

1. Plug the adapter in, on a USB 3 port, and start **fpvNOW**.
2. Click the picture, or press **M**: the menu.
3. **Analog:** Channel, then yours: with no picture it looks for transmitters by itself, else press **Update**. **Digital:** Channel, then your camera once it is found. **Sim:** the game starts by itself. Take the battery out of your real quad first, then pick under **Radio** where fpvNOW hears yours.

| Analog: channels | Digital: channels |
|---|---|
| ![The menu on Analog, Channel, after a scan: three transmitters found, each with how strong it is](docs/images/menu-analog.webp) | ![The menu on Digital, Channel, after a scan: two cameras found, one of them at 10 MHz, and how busy each channel is](docs/images/menu-digital.webp) |

| Action | Mouse or touch | Key | Gamepad |
|---|---|---|---|
| Open the menu | click the picture | `M`, `Enter`, `Space` | Start, A |
| Close the menu | click the small picture | `Esc` | Start |
| Next or previous tab | click it | `Tab`, `Shift+Tab` | |
| Move through the menu, change, go back | click it | `↑` `↓`, `→` or `Enter`, `←` | D-pad up, down; A; B |
| Full screen on or off | double-click the picture | `F`, `F11` | |
| Start or stop a recording | **REC** | `R` | |
| Quit | **EXIT** | `Q` | |

### With your radio's sticks

<img alt="The menu's ELRS tab: the source, here a receiver on UART, and Stick control with a small drawing of the sticks for each step" src="docs/images/menu-elrs.webp" width="720">

An ExpressLRS radio's sticks can open the menu and move through it. Set it up once with a mouse or keys, in the **ELRS** tab: pick where fpvNOW hears the
radio, over the air also click your link, then switch on **Stick control**.

| Source | What it needs |
|---|---|
| **UART** | An ExpressLRS receiver of your own on a USB serial adapter; any ExpressLRS, 900 MHz too. Bind it with your phrase and **turn its telemetry off**, or it answers together with your quad's |
| **RX2** or **USB** | A second **RTL8812BU**, which then does not help the video, or an **RTL8812CU**, also on USB 2. ExpressLRS on 2.4 GHz only, not F500 or F1000 |
| **Built-in** | The Steam Deck LCD's own card (not the OLED's), after [an extra step](docs/install.md#the-built-in-card-lcd-only), and a USB adapter for the video. Same ExpressLRS as RX2. It hears the sticks; moving the menu with it is untried. On a PC, [only with a driver built for that very card](docs/build.md#a-mediatek-card) |

> [!IMPORTANT]
> **Channel 5 must be your arm switch.** By it fpvNOW knows that the quad is disarmed: only then, and with the throttle low, do the sticks move the menu.
> Arming closes the menu while the radio is heard; on UART this has not been tried with a real radio yet. Try it with the props off first.

[How it works, and its limits](docs/using.md#analog)

**Sim** takes your sticks from the same sources, under **Radio** in its own tab. One adapter is enough there, an RTL8812BU or an RTL8812CU, as the game needs none for its picture. [More about it](docs/simulator.md#the-sticks)

## Features

- **[Analog](docs/using.md#analog):** all 48 channels, a scan, sound, weak signal recovery, and cleaner lines and colours.
- **[Digital](docs/using.md#digital):** H.265 decoded by the graphics chip, lost video sent again, the camera's settings and channel from the menu. A [10 MHz mode](docs/using.md#digital) is meant for range, at 1.5 Mbit/s and 30 fps; how much further it reaches has not been measured.
- **[Several receivers](docs/how-it-works.md):** two adapters, or one and the built-in card, make one picture.
- **[ELRS](docs/using.md#analog):** an ExpressLRS link's figures and sticks over the video, heard over the air or from a receiver on USB.
- **[Sim](docs/simulator.md):** a race game in the package, flown with your own ExpressLRS radio, heard over the air or by a receiver on USB. It sends its camera's picture as analog video, so it breaks up as a real one does. One of these is enough: an adapter, the Steam Deck LCD's own card, or a receiver on USB.
- **Without a mouse:** a keyboard, a gamepad, the Steam Deck's own controls or your radio's sticks move the menu too.
- **[Recording](docs/using.md#the-menu):** to an MKV file, with sound; by itself while your quad is armed, if you like.
- **[Low latency](docs/measurements.md):** measured, with how it was measured.

| ELRS over the picture | When something is wrong |
|---|---|
| ![Full screen: an ExpressLRS link's battery, quality, signal and flight mode on an orange panel at the bottom left, the video's signal on one at the bottom right, the sticks between them](docs/images/hud.webp) | ![Full screen: a turning propeller and the words PICTURE FROZEN 2 s: No video from the camera on channel 36](docs/images/notice.webp) |
| A second adapter, the built-in card or a receiver on USB listens to the radio link. | It says so over the picture, for as long as it lasts. |

**Digital transmits:** the camera is asked to send lost video again. Which channels and how much power are allowed depends on where you are. Retransmission can be turned off.

## Documentation

Everything is in [`docs/`](docs/README.md).

## License

GPL-2.0-only. The parts by others, with their origin: [fpvDROID](third_party/fpvdroid/README.md), [wsdr-studio](third_party/wsdr-studio/README.md),
[the OSD font](third_party/fpvdroid-osd/README.md), [the HUD's font](third_party/chakra-petch/README.md). The package's game is [fpvnow-sim](https://github.com/snokvist/fpvnow-sim), made with the Godot engine (MIT).
