# A simulator in place of a receiver

The menu's **Sim**, beside Analog and Digital (or `fpvnow --sim`), shows a game's quad instead of a real one. The game does not send a picture: it sends what a receiver would have
of its quad's video transmitter, and fpvNOW decodes that as it decodes a real one. So a weak signal has the noise, the sparkles and the torn lines
that this decoder makes of it, and on another channel there is nothing to see.

The game is [fpvnow-sim](https://github.com/snokvist/fpvnow-sim); how to fly it and its menu are explained there. The release package has it (`game/fpvnow-sim`), and Sim starts it, with its window out of the way, and ends it
when you leave Sim. To use one that you start yourself, start it before you pick Sim. To try this without it, there is a moving test picture:

```
build/fpvnow --sim --mhz 5806 &
build/fake_vtx [--ntsc] [--wide] [--bars] [--mhz 5806] [--cn DB | --range] [--seconds S]
```

`--cn` is the signal over the noise at the receiver, in dB. By eye, both antennas alike: noise is seen from about 12 down, sparkles from 0, and at -6 the
picture is all but gone. `--range` goes away and back again every 20 s. `--bars` puts colour bars along the top, to check the colours by. Either program can be started first, and again.

It moves by itself until fpvNOW hears your radio. Then, armed, the throttle moves the ground on, and roll and pitch lean the picture: it shows
that the sticks arrive.

## The sticks

Sim's **Radio** says where fpvNOW hears yours. Every packet goes on to the game as it comes, and fpvNOW shows it as ever: the HUD, the stick display, stick control.

- **UART** (the default): an ExpressLRS receiver on USB, all 16 channels.
- **USB**: an RTL8812CU or RTL8812BU listens over the air, no receiver needed; an RTL8812CU first. **Built-in**: the computer's own card does, where fpvNOW knows it (no Wi-Fi meanwhile). Turn your radio on:
  after some seconds its link is there, and the game has it (up to 9 while your quad answers it; its battery is to be out anyway). With other radios about, click yours (**2 more** under the list shows the next ones), or type your binding phrase: only that one flies, also when it is off.
  What it cannot read is as in the ELRS tab ([using.md](using.md#analog)). It has all the channels your radio sends: at 50, 150, 250 and 500 Hz twelve. ExpressLRS 4: the sticks and the arm switch only
  (from its source, not tried), so no channel to put you back at the start.

Over the air a packet is with the game about 3 ms after its end (99 %: under 10; Steam Deck's own card, [measurements.md](measurements.md)).

**Take the battery out of your real quad:** if it is bound to the same radio, it arms with the game's.

## What it keeps to itself

Sim's menu has two tabs: **Sim** (its game, your radio and where it is heard, the ground OSD, stick control) and **View**. It always listens on R5, 5806 MHz (`--mhz` for another, for once)
and shows the game's camera's shape, and has its own **Radio**, link and **Stick control**; those of Analog and Digital come back as they were. The filters are Analog's, as set in its **Picture** tab. fpvNOW does not start with
it again: it starts with the real one used last. No adapter is opened while it is on, but for one that listens to your radio.

Not there yet: digital video from the game, a scan (it has no adapter to scan with) and sound by the transmitter: the game plays its own, and fpvNOW only records it. The test picture is not in the release package.

## The stick line

**Stick line** (a page of its own) draws a few arrowheads over the picture, along the way your sticks turn you, as the lines of a car's reversing camera. It is no path to follow: that is the
game's own fly line. None at zero throttle, more with more, up to 2.4 s ahead at 80 %; fainter while the sticks rest, gone in flips. With the stick ahead it begins higher in the picture and runs
down. Recordings are without it.

**Camera**, **Rates** (degrees a second with a full stick, roll and pitch; yaw: three quarters of it) and **Hover** (the throttle it hovers at) are the quad's, Sim's apart from the real one's.
25, 670 and 30 % are what the game starts with; its lens, warp, centre rates and expo are taken as it starts with them too. With a camera that looks up steeply the line is drawn higher than you
fly, as that way is below the picture.

It is made from the sticks alone (`src/stick_line.h`), so it does not know how the quad slides. Against what the game's demo pilot then flew, in the middle of all moments, 0.7 and 1 s ahead:
3 degrees off at 54 km/h, 7 at 80, 14 at 108; with the stick ahead 4 to 12 at 54 km/h, mostly too low. It shows what your sticks ask for, not where you will be: nothing to hover, land or
catch a fall by.

In Analog and Digital (the page is there when an adapter can listen for ExpressLRS) it follows your own link's sticks: the one picked on the ELRS page, or the receiver on UART; nobody's while
none is picked. It is for acro: when the quad's telemetry says another flight mode (Angle, Horizon, a rescue), it is hidden, and the page says so. A receiver on UART and ExpressLRS 4 do not tell
the mode: there you have to switch it off yourself. Not flown with a real quad yet.

## The delay

Measured from a stick's packet to the middle of the picture decoded: some 35 to 39 ms with PAL, 31 to 34 with NTSC, with a game that takes 8 ms for a frame (cloud machine, no real
receiver, no graphics chip). Most of it is a field's own length. The screen comes on top:

- Leave **Vsync** off, as it is, and allow tearing in Game Mode's settings, with the performance overlay off: else each strip waits for the
  screen's next refresh. (Reckoned at about 10 ms on 60 Hz, not measured.)
- NTSC is sooner than PAL, and moves evenly on a 60 Hz screen, where PAL's 50 fields cannot.
- On a busy computer it helps if both programs may go first (see "real-time" in [using.md](using.md)).

## For a game

`sim/link.h` is all it needs (`sim_link` in CMake; GPL-2.0-only, as the rest):

```cpp
sim::Link link("My game", sim::Transmitter::Standard::Pal, 5806e6); // looks for fpvNOW by itself, and again
link.picture(rgba, 720, 576);  // each frame: copied. 4:3, 720 wide is all PAL and NTSC carry. Its OSD drawn in
link.wide(true);                // ... or of a 16:9 camera, squeezed into the same: fpvNOW shows it in that shape
link.sound(left_right, n, 48000); // what the game plays, as its mixer gives it: fpvNOW records it, and does not play it
link.signal(18, 12);           // the signal over the noise at each of the two antennas, dB
const sim::Sticks s = link.sticks(); // the radio as of now: s.ch[0..15] from -1 to 1 (roll, pitch, throttle, yaw, ..), s.armed
if (!s.heard) { /* not heard: motors off */ }
```

A world in steps shorter than its frames asks for the sticks of each step's own moment, `link.sticks(at)`: with one value for a whole frame,
the same flick turns the quad further or less far, by where in the frame it falls.

`link.fields()` counts the fields whose picture has begun, 50 or 60 a second: one frame for each is enough, and `link.wait_field()` waits for the next. A picture waits for the next one, so
the later a frame is begun that is still ready by then, the sooner its sticks are seen.

- **`sim/transmitter.h`** makes the samples: PAL or NTSC, FM, the noise of two antennas, 20 MS/s.
- **`sim/protocol.h`** is how the two meet: a Unix socket, `@fpvnow-sim`. The game says first what it sends, analog or digital (fpvNOW does not
  guess, and turns digital away for now), and gets shared memory for the samples, laid out as the built-in card's (`src/pci_feed.h`). The sticks come over the socket.
- **`src/sim_card.h`** is fpvNOW's end. It gives noise while there is no game, or while the game stands still.

The transmitter has a second build of its busy functions for AVX2 and FMA, chosen as the program starts (GCC only). On a Steam Deck our whole game takes about half
of one core with it (docs/measurements.md).

### On a small board

Where fpvNOW has the screen to itself (`FPVNOW_KMS`, no desktop), there is no time to make a radio signal and decode it beside the game, nor to copy pictures. So there
the camera's picture is shown as it is, without noise and without breaking up. fpvNOW starts the game with `--plain` for that:

- A game opens its `sim::Link` with `plain`, says once which eight buffers of the graphics chip its pictures come in (`link.buffers()`, dmabufs), and for each picture when the
  graphics chip has finished it (`link.finished()`). They go to the display's own layer as they are. Everything else (sticks, the fields' time, the shape) is as above.
- While Sim runs there, the board's graphics chip and processor are held at their highest clock (`src/board_clocks.h`), and put back after it, also when fpvNOW is killed.
- Recorded, such a picture goes to the board's own encoder from the buffer it is in (`src/recorder.cpp`), at once: the game draws into it again seven pictures later.
