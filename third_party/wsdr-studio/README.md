# Parts of wsdr-studio

From [wsdr-studio](https://github.com/snokvist/wsdr-studio), commit `eb025d79a4cd69c1b43b104dd914574737f12435`
(2026-12-25), GPL-2.0-only as this project (LICENSE at the top). Copies: a fix made here or there is carried over by hand.

- `elrs.cpp`, `elrs.h` (`src/`): the ExpressLRS decoder, **changed here** (2026-12-26, not yet carried over there): the links' own
  seeds with "wide" switches and in ExpressLRS 4 (`Scanner::Impl::named`, `sync`, `wide`; the rates 100, 150, 333 and 500 Hz, `from_full`; `Packet::type`, `ota`, `nonce`; `seed_matches`), and the demodulator's
  filters in two calls and in stretches that stay in the cache (`begin`, `more`: faster, the same to the bit), and a packet's copy on another channel no longer starts
  its link anew (`since`); and since 2026-12-27 a known link is followed into the noise (`follow`, `weak`, `heard`), both antennas are used, and a link at a rate that is not read is told (`unread`); a link whose phrase is known counts from its first packet (`expect`); since 2026-12-28 also a link whose UID ends in an even byte is read, about every second one: its chirps are mirrored (`Impl::mirror`), and a followed packet that a Wi-Fi burst has cut (`others`); the demodulator can go along while a burst comes in (`open`, `go_on`), and at 5 MS/s its two filters are one (`more_5`: the same symbols, a seventh of the time on a small ARM core). `dsp.h` is not a copy: the one declaration it needs.
- `kp/` (`src/kp/`): each line's quality (`line_quality.*`, unchanged) and the merge of several adapters' pictures
  (`field_merge.*`, **changed here** (2026-12-26, not yet carried over there): `set_back`, for a clock that is set back; `placed`, one adapter's strips copied once, not twice), against fpvDROID's decoder (`third_party/fpvdroid`). How it was measured: `docs/ANALOG-MERGE.md` there.
  The `README.md` their first lines name is `src/kp/README.md` there.
- `tests/elrs_test.cpp` and `tests/merge_test.cpp` at the top of this project: its tests of these (`tests/test_core.cpp`),
  and here `test_elrs_family`, `test_field_merge_clock_back` and `test_field_merge_one` for the changes.

What changed there since:

```sh
git log -p eb025d7.. -- src/elrs.cpp src/elrs.h src/kp tests/test_core.cpp   # in a clone of wsdr-studio
```
