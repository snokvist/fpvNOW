# Using fpvNOW

```
build/fpvnow [--mhz 5806] [--adapters 1|2] [--gain 20] [--vsync] [--window] [--menu TAB] [--scan] [--seconds S] [--log FILE.csv]
build/fpvnow --mhz 5806.2 --replay REC/bus2 --replay REC/bus8   # wsdr-studio two-antenna recordings, in real time (centre: PREFIX.json's)
build/fpvnow --camera 5742@36 [--view-only] [--tx-qdb -127..0]   # digital video from a waybeam-now camera: its link id and channel
build/fpvnow --video-in @NAME                                    # digital video from a socket (RTP H.265), no radio
build/fpvnow --sim --mhz 5806                                    # analog video from a simulator, no radio (docs/simulator.md)
```

## The screen

The screen is laid out as fpvDROID's with its menu closed: full screen, the picture filling the height, and the notice
at the top left while there is something to say, beside a turning propeller. With no picture for half a second, fpvDROID's NO SIGNAL card,
with the channel's name.

**The HUD** shows the figures on two orange panels in the bottom corners, turned away from you as fpvOS's are: the quad's
on the left (from the ExpressLRS link; none without one), the video's on the right, the sticks between them. A figure that
is not quite right is yellow; one that is badly off is white on a red block, the battery's at 20 % and 10 %. Where the flight
controller measures the current, the HUD also has the mAh used and the current now. After ARMED is how long the quad has been armed. It runs on while the link is lost, for up to a minute, as the quad may still fly, and after landing it says how
long the flight was (none for a quad that was armed when fpvNOW first heard it). What the quad itself says (battery, LQ, dBm, flight mode) goes once it has not answered for 15 s, as when its battery is out or its telemetry is off while armed; the radio's own packets, "heard", stay. This computer's own battery is said at the top right, at 20 % and under and only on battery. The panels lean with your sticks
(**HUD moves**), which needs an ExpressLRS link too. On an analog picture the panels cover what the quad's own OSD has in
those corners.

![The HUD: battery, link quality and flight mode on a panel at the bottom left, the video signal on one at the bottom right, the sticks between them](images/hud.webp)

**Characters** (**View**, Figure style) shows the figures as OSD characters instead, drawn as
the HDZero goggles draw a flight controller's (fpvDROID's OSD painter, the goggles' Betaflight font, their 50 x 18 grid
over the screen's 16:9 middle): the channel's up the bottom left (its name, frequency, PAL or NTSC, how old the picture
is on the screen), the link's up the bottom right (each adapter's lines' S/N and, merged, its share of the picture; the
lock; the gain), the Ground OSD down the top right. A figure that is badly off blinks. Figures and Ground OSD
say what is shown, in both styles.

![Characters: an ExpressLRS link's quality, signal, battery and flight mode at the top right, the video's figures at the bottom, the sticks between them](images/characters.webp)

## The menu

**The menu** (a click on the picture, or M, Enter, Space; Esc, M or a click on the small picture closes it) is
fpvDROID's: the tabs on a rail with the live picture at its foot, the tab's settings in a card, the status line
along the top with **REC** and **EXIT** at its right end; EXIT quits fpvNOW.
With keys, a gamepad or a radio's sticks, a line at the menu's foot says what each does now ("Watch R2"); it goes away when the mouse is used.
The logo's prop at its top left and the blade that marks the chosen tab move when it opens and when the tab changes.

**With a gamepad**, the Steam Deck's own controls too: up and down on the D-pad move (on and on while held), A (the lower button) selects, B (the right one) goes back,
Start opens and closes the menu; as the keys do. In a text field A or B ends it. Only while fpvNOW has the keyboard. Where Steam handles a gamepad, only those it handles
count. A radio plugged in as a USB joystick is not taken for one, unless it is set up as a gamepad with a hat.

**Recording:** REC (or the R key) starts and ends one; a red dot with its time is on the picture meanwhile. It goes to
`Videos/fpvNOW`, one MKV file with H.265 video and without fpvNOW's own figures. Digital video and its sound are saved as
they came (the camera's own OSD is in its picture); analog video is encoded on the graphics chip (`vah265enc`, about
8 Mbit/s), on the Radxa by the board's own encoder. It has sound if sound was coming when it began. A file that was cut off still plays.
Sim's picture is recorded too, with the game's sound (an older game sends none), as loud as the game makes it, whatever its volume is set to. On the Radxa all three go to `/media/fpvNOW`, the memory card.
On a card with FAT, which takes no larger file, a recording goes on in a new one at 4 GB.
Some 10 s after its start it says beside its time how long the disk has room for, and again all the time once that is under 5 minutes. With less than 200 MB free
it ends by itself, its file whole, or does not begin.

**Record on arm** (**View**, off by default) does it by itself: REC when your quad arms, until 3 s after it disarms. It needs an ExpressLRS link, yours picked in the
**ELRS** tab (or a receiver on UART), and channel 5 as your arm switch (ExpressLRS 4 at 100 or 333 Hz: with 8 channels only). While your arm switch is not heard, its row in **View** says so. If the radio is not heard any more it goes on for a minute. A recording you began yourself goes on after
you disarm, and one you end stays ended until you arm again. Not in Sim.

## Analog

The switch over the tabs: **Analog** or **Digital**, kept for the next start, or **Sim**, which is not ([a game's quad, as analog](simulator.md)). Analog's tabs:

- **Channel:** the band (R F A B E L), its eight channels (a click watches one), and **Update**, a scan: the first adapter on the picture, the
  built-in Wi-Fi too, retunes through fpvDROID's plan (5645-5945 MHz, then the low band, about 30 steps, some seconds), finds the
  signals and checks each for a picture; then it goes back to your channel, or to the strongest if you had picked none. Each it finds is there at once (a click on it ends the scan and watches it) and has
  signal bars on its channel's button, and is in the chart below: a column for each, as high as its bars, with its name (a click on it or its name
  watches it). A strong VTX's copy beside it is left out. The chart shows video only, not Wi-Fi or other noise.
  With no picture this page scans by itself, once each time the menu is opened; digital's does the same. It waits
  5 s for a picture first, and where there was one from the channel or camera chosen it does not: then press Update.
- **View:** aspect ratio (4:3, 16:9), the full-screen picture's figures (None, Minimal, Full) and their style (the HUD, or characters), full screen, **Record on arm** (above).
  **Sound** (on by default): the video transmitter's, from its carrier at 6.5 or 6.0 MHz (found by itself); short bursts of interference are bridged; silent where it has none or the signal is
  too weak for it. With two adapters, from the one that gives most of the picture.
- **Picture:** comb filter, smooth lines, fine lines (off by default: cleaner edges in motion, by the graphics chip,
  below), hide static rows (off, or for 1 or 2 frames at most: 1 brings the live picture back sooner, with more static in a dropout), weak signal recovery (each line's carrier followed by the lines before: twice the
  demodulator's work while the signal is weak), noise filter, sound filter (on by default: the transmitter's sound
  carrier taken out of the picture, below), auto levels (off by default), Vsync (off: drawn as decoded, in strips of about 32 lines, merged across adapters as they come).
- **Signal:** gain (Auto by default, on the OSD with each picture adapter's gain: set from each adapter's level once a second,
  to about -12 dBFS when above -7 dBFS (where the 8812BU starts to saturate: S/N 104 at 0 dB gain, 64 at 18 dB with
  a VTX on the desk) or below -22 dBFS; scans and ExpressLRS at the slider's gain; not the chip's own control, which
  pulls the gain down at every line's sync and streaks the picture; Manual: a slider; the 8812BUs'), and each adapter with its figures and its
  job: RX1 the video; RX2 too; the built-in Wi-Fi, a MediaTek card (MT7922 or MT7921), **Off** or **Video** (its own gain control);
  or **ELRS**, which is chosen in the ELRS tab. The
  card's jobs need SDR mode: given one, the card is switched to it, and back to Wi-Fi when its job is Off again or
  fpvNOW ends (if fpvNOW switched it). The switch is waybeam-sdr's own `mediatek/tools/sdr-up.sh` and `sdr-down.sh` from the
  submodule, run directly as root or by `sudo -n` (passwordless sudo; it never prompts). In SDR mode the PC has no
  Wi-Fi or Bluetooth. (Passwordless sudo for just these two scripts protects nothing: whoever can change them, in your
  checkout, has root.)
  An **RTL8822CE** (Steam Deck) has the same jobs. It scans channel by channel (36 steps), as it sees half as much at once. While it has the job there is no Wi-Fi and
  the computer does not sleep; it goes back to Wi-Fi at Off or when fpvNOW ends, also after a crash. Needs root or passwordless
  sudo. **Nothing limits which memory the card writes to.** If its row says that it could not be given back, restart the computer.
- **With no 8812BU** the card alone gives the picture: give it the job, and pick the channel. An 8812BU plugged in later is
  used once the card is Off, or at the next start.
- **ELRS** (with a second adapter, the computer's own card or a receiver on USB). **Source** offers what is there: **Off**; **Built-in**, the
  computer's own card (not while it carries the digital link; it goes back to Wi-Fi at Off); **RX2**, the second adapter, which then does not help the video; **USB** in its place when an **RTL8812CU** is plugged in: it does only this (a USB 2 port will do), and the 8812BUs stay on the video; **UART** (always offered), an ELRS receiver of your own on a USB serial
  adapter, or on a board that passes its UART on (CRSF at 420000 baud, only read). With UART no adapter is needed for ELRS, and every kind of
  ExpressLRS works, 900 MHz and F1000 too. Bind it with your phrase and **turn its telemetry off**, or it answers together with the quad's
  receiver. **It knows no battery and no flight mode**, so for stick control only channel 5 says that the quad is armed (off means right at its low end: one
  left in the middle counts as armed, and so does a channel 14 above it, where ExpressLRS 4 can say it), and the throttle low for 5 s that it stands: make channel 5 your arm switch. A receiver it has found is kept until
  it is unplugged; stick control goes for whichever is plugged in. While it is on UART, fpvNOW tries **every USB serial port** (not the Steam Deck's own controller) until it finds the receiver: do not
  use another serial device at the same time, and some boards restart when their port is opened. Your user must be allowed to open them: the
  installer sees to it ([install.md](install.md)). An adapter that cannot do 420000 baud is named (an older CP2102).
  An adapter shows the ExpressLRS 2.4 GHz links it hears (wsdr-studio's ELRS decoder):
  all of them hear the whole band, a MediaTek card as it is, the others folded into a sixteenth of the samples. **Of one link they read every packet at the moment it is due**: the one
  you picked, or the one heard most (when that one goes silent it is waited for, and another one is taken only after some 5 to 15 seconds: pick yours, and it stays yours). They need no binding phrase, but have to hear one of the link's sync packets and some of its hops first (some seconds). Its quad's answers are read the same way. The other links
  are read when they are strong enough to be seen by themselves, and with the Radxa's own chip a part of the time, unless this tab is open: so the list says how strong they are, not how much of them is heard, and "Not heard for a while" after 7 s. When
  your radio goes from ExpressLRS 3 to 4 or back, its link has another number: the one you picked goes along, once the old number is not heard any more. Folded, everything on the band lies under the link, so a strong 2.4 GHz Wi-Fi nearby costs packets. A
  click puts a link on the picture, with the **Ground OSD** on (its default; an analog quad's own OSD is in the video) (none chosen: the one heard best): its rate, its receiver's LQ and dBm, battery,
  flight mode, arm switch down the top right, and its sticks as two gimbals at the picture's foot (mode 2). About
  about a fifth of a core with both antennas (a third on an MT7921, or on an MT7922 with an SDR driver from before 2026-12-29); more with several links on the air. Your binding phrase (a click on its field, then type: ASCII, no spaces; Enter ends it) marks your link
  "yours" and picks it for the Ground OSD once it is found; it is kept until fpvNOW ends, never saved. With it that link is also followed sooner: the phrase says the
  order of its hops, so its first sync packet is enough, and no hops have to be heard first (that saves half a second with ExpressLRS 4, and with the Radxa's own chip one to three seconds at 150 and 50 Hz).
  It reads ExpressLRS 3 and 4 at 50, 100, 150, 250, 333 and 500 Hz (not F500, F1000, D250 and D500: the tab says so when it hears one; nor the dual-band ones), with any switch mode. A link has to be heard
  well once (about 9 dB over the noise). From then on it is followed further down: to about 0 dB at 250 Hz, -6 at 50 Hz, for up to a minute without a packet (some seconds only, if it was heard for less than about 10 s before). An RTL8812BU and an RTL8822CE listen with both antennas. **ExpressLRS 4**
  is followed the same way, a few hops later (its sync packets say less about the order of its hops), and differs in this: its sticks and switches come
  from every other packet (its receiver's answers look like packets with sticks, and only a packet with an odd number is surely the radio's: so 250 Hz gives
  new sticks 125 times a second); channel 5 is its "armed", and channel 14 too; no battery and no flight mode; at 100 and 333 Hz no LQ and dBm either, and
  channels only of a link with 8 of them (with 12 or 16 nothing, not its sticks in the list either: they would stand still at times. That it has 12 shows only once three packets with the other four have come that are surely the radio's, which can take some seconds; channels 9 to 12 are at rest until then. The same after 11 s and more in which nothing of it was heard. Set back to 8, it is there again after 11 to 16 s, with a sync packet). The packets' layout and the rule for the
  answers are elrs-pocket's, measured there with a radio on ExpressLRS 4.1.0; fpvNOW's own following of such a link was tried with a RadioMaster XR2 as a 4.1.0 transmitter, heard by the Radxa's own chip (2027-01-01): at 333 and 100 Hz armed and 500 Hz disarmed no stick, switch or "armed" was wrong; "wide" switches not yet. **With the radio's telemetry at "Disarmed" start fpvNOW before you arm:** an armed radio then sends no sync packet, and a link that was not known before cannot be followed without one (of ExpressLRS 3 only what comes by is read, of 4 nothing); it is found when you disarm. With ExpressLRS 4 the same after a change of the gain (not on the Radxa's own chip) or a fault of the adapter while armed. A link lost in flight for up to a minute is found again, if it was not very weak for minutes before.
- **Stick control** (ELRS tab, off by default): your radio's sticks move the menu, in Digital too. Pick your link (with UART there is only one), then switch it
  on: it is for that link, also when you look at another one later.

  | Sticks | |
  |---|---|
  | throttle, pitch and roll low, for 1 s (without telemetry, as with UART, 5 s) | opens the menu |
  | pitch | up and down |
  | roll right | goes in, or changes |
  | roll left | goes back; from the tabs it closes the menu |

  Down past the last tab is the small picture: roll right there shows it full again.

  Keep yaw in the middle and the throttle low. **It works while the quad is disarmed:** channel 5 off, and its telemetry must not say that it flies.
  Without telemetry the throttle must have been low for 5 s first: in the open menu a small number at the propeller counts them down. Over the air they start again after
  Analog/Digital; with UART they do not. EXIT is not for the sticks. Channel 5 has to be your arm switch, as ExpressLRS wants it. Arming closes the
  menu while the link is heard; one opened by the sticks also closes after 15 s without a step. The camera's key, the binding phrase and the choice of the link need a mouse or keys.
  On INAV with several missions loaded, roll held to a side also changes the mission: flick it.

## Digital

Digital's tabs (the link is waybeam-now's `now_link`, which fpvNOW starts and ends: `src/link_process.h`):

- **Channel:** your camera and how it is heard, the 25 channels, **Update** (a scan of every channel, first at 20 MHz, then at 10 for cameras on long range: 8 s), and a chart of how busy each one
  was, filled as it goes (your camera's own video counts too; one look of 140 ms each, so scan again before you trust a quiet one; an MT7922 or MT7921 does not measure it and scans in 10 s; these and an MT7612U do not hear cameras at 10 MHz). A channel with a camera on it
  is filled, and shows its name and signal (and 10 MHz where it is on that): a click watches that camera. The others are outlines. With the mouse over a channel (or the steps on it) the line beside Update says what it is, and what a click does. Two on one channel: the button has the stronger, the chart both names, to click too. One that is linked to
  another viewer, or has another key than yours, is opened with Retransmission off, and it stays off until you turn it on. A click on a
  free channel moves your camera there (once a scan has run to its end: until then these are dim and do nothing), under the same conditions as Camera settings: a move takes both ends along and goes back by itself where the link does not
  hold. On the ground, not in flight.
- **View:** the figures, the camera's **sound** (on by default; played about 40 ms after it comes, a lost or late piece made
  up for by the decoder), **Record on arm** (above), full screen.
- **Signal:** **Retransmission** (on by default): the camera sends lost video again and adapts its bitrate. For that
  **the adapter transmits**, and a camera serves one such viewer. Off, nothing is sent and any number can watch.
  **Adapter power**, in dB under its full power. **TX adapter** (two or more, a built-in RTL8822CE too): which one transmits
  (two of a kind: by USB port), not one on ELRS. If it cannot be used, or the link on the RTL8822CE ends, another one does. The **Second adapter**, on USB: **Off** or **Video** (helps to
  receive: one that is unplugged and comes back, or is plugged in later, joins by itself within some seconds, and the picture goes on); or on ELRS by the ELRS tab (an 8812CU if there is one, else an 8812BU, on a USB port of its own as in analog: not two behind one hub). A change of either starts the link
  again: no picture for some seconds, so on the ground. The computer's own card has a row of its own:
  Off, or on ELRS. An RTL8822CE, and an MT7922 or MT7921 in a PC with its IOMMU on, can
  also be on **Video** (the same setting as analog's; **Spare** while one is on USB): as the TX adapter, or with no USB adapter plugged in, it carries the
  link and, with Retransmission on, transmits. The computer has no Wi-Fi meanwhile. A USB adapter plugged in later carries the link after the next change of camera, key or Retransmission, or when fpvNOW starts
  again. Changing the camera or the key takes a few seconds longer on this card. A link that ends there
  within 30 s of its start is not tried again before a setting is changed or an adapter on USB goes.
- **Camera settings** (linked both ways, with the camera's key; else it says what is missing, and what was there is dim: also for the moment that a change of channel or link mode takes). The **Camera key**: its
  passphrase or the key itself (32 hex digits), kept in `~/.config/fpvnow/camera_key`; neither video nor retransmission
  needs it. The camera's **link mode**: Auto, or a fixed Mbit/s; a new one can stop the picture for some 10 s,
  so on the ground, not in flight. The one at **10 MHz**, 1.5, is for long range: 1.5 Mbit/s at 30 fps on half the channel's width, meant
  to reach further, by how much has not been measured. Camera and adapter change to it and from it together, and go back by themselves where the link does not hold. Should the two be at different widths after all, Update (Channel) finds the camera: click it. An adapter with an MT7612U, MT7921 or MT7922 cannot do it: that row is dim there. And where the camera has waybeam-now's `wbn_set`: its **power**, **error
  correction**, **recording** on its memory card and recording from power-on. A new power is on trial: kept after 10 s of good link and picture (a higher one: any picture), else
  the camera goes back to the old one by itself. One set too low cannot be raised from here once the link is lost.
  **Auto**, where the camera has it, turns the power down while the signal is strong and up when it gets weak, with no trial.
- **ELRS** (with a second 8812BU, the computer's own card or a receiver on USB): as analog's.

**One-way** in the figures: video comes, but the camera hears nothing back, so it sends each packet once. It stays 3 s longer,
so also after a start. If it stays on with a strong signal, look first at whether this adapter transmits. **Camera not
reached:** not linked, and no one-way video either.

A picture that stops stays for 30 s, with PICTURE FROZEN and for how long over it (analog too); then the no-signal card.

A source that cannot run (no adapter, no decoder) says why and is tried again every 2 s; the menu can switch to the other.
Digital's adapters are switched to USB 3 where the port gives it; one that stays at USB 2 is used so. `now_link`'s output is in
`~/.config/fpvnow/link`, on the computer's own card in `~/.config/fpvnow/card`.

## Settings, keys and options

Settings are kept in `~/.config/fpvnow/settings.json`. The options above override them for the run.

- Keys: R starts and ends a recording, F or F11 (or a double click) full screen on and off, Esc leaves it, Q quits; in the menu Tab / Shift+Tab
  change the tab, Up / Down move, Right or Enter goes in or changes, Left goes back. With more than two choices, or a slider: Right, then Up / Down,
  then Right.
- `--window`: start in a window (1280 x 720). `--menu channel|view|picture|signal|elrs|camera`: start with the menu open.
  `--scan`: start with a scan.
- At the end it prints, from the capture of the newest line: decoded, handed to the compositor (swapped), and on
  the screen; with `--log`, one row per present (X11: per swap, t_presented -1).
- Real-time priority for the decoders and the window where allowed (root, CAP_SYS_NICE or an rtprio limit), else
  nice -10, else normal: printed at start. Not on the Steam Deck in Game Mode: a file capability (setcap) closes the
  process's /proc entries, and Game Mode's performance overlay, reading them, crashes and restarts every few
  seconds, each time stalling the screen 60-110 ms. The Deck keeps up without (a 15 minute
  walk, weak signal recovery on, 2026-12-23: 1.3 ms from capture to handed over, 98 % of lines locked, nothing dropped).
