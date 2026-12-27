# A simulator in place of a receiver

`fpvnow --sim` shows a game's quad instead of a real one. The game does not send a picture: it sends what a receiver would have
of its quad's video transmitter, and fpvNOW decodes that as it decodes a real one. So a weak signal has the noise, the sparkles and the torn lines
that this decoder makes of it, and on another channel there is nothing to see.

There is no game yet, but a test picture:

```
build/fpvnow --sim --mhz 5806 &
build/fake_vtx [--ntsc] [--mhz 5806] [--cn DB | --range] [--seconds S]
```

`--cn` is the signal over the noise at the receiver, in dB. By eye, both antennas alike: noise is seen from about 12 down, sparkles from 0, and at -6 the
picture is all but gone. `--range` goes away and back again every 20 s. Either program can be started first, and again.

With `--sim` no adapter is opened, and the menu's **Digital** still is the real one. Not there yet: the sticks passed on to the game, digital video
from it, a scan (it has no adapter to scan with) and the transmitter's sound. It is an option only, and not in the release package.

## For a game

`sim/link.h` is all it needs (`sim_link` in CMake; GPL-2.0-only, as the rest):

```cpp
sim::Link link("My game", sim::Transmitter::Standard::Pal, 5806e6); // looks for fpvNOW by itself, and again
link.picture(rgba, 720, 576);  // each frame: copied. 4:3, 720 wide is all PAL and NTSC carry. Its OSD drawn in
link.signal(18, 12);           // the signal over the noise at each of the two antennas, dB
```

`link.fields()` counts the fields sent, 50 or 60 a second: one frame for each is enough.

- **`sim/transmitter.h`** makes the samples: PAL or NTSC, FM, the noise of two antennas, 20 MS/s.
- **`sim/protocol.h`** is how the two meet: a Unix socket, `@fpvnow-sim`. The game says first what it sends, analog or digital (fpvNOW does not
  guess, and turns digital away for now), and gets shared memory for the samples, laid out as the built-in card's (`src/pci_feed.h`).
- **`src/sim_card.h`** is fpvNOW's end. It gives noise while there is no game, or while the game stands still.

Measured on a cloud machine (Xeon, 2.1 GHz): the transmitter takes about a third of one core. On a Steam Deck: not measured.
