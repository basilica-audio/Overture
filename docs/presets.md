# Factory presets

Eleven factory presets ship with Overture, embedded via BinaryData from
`presets/factory/*.json` (M2 preset system, `.scaffold/specs/preset-system-m2.md`
- `src/presets/PresetManager.{h,cpp}`/`src/presets/PresetBar.{h,cpp}`, copied
verbatim from the Nave pilot per `docs/design-brief.md`). Eight of the first nine
are `docs/design-brief.md`'s own "Factory Presets" table verbatim; the ninth
(**Default**) is this suite's standard explicit-default pattern, and the last
two were added in v0.3.0 to exercise the new gate and the new circuit-solved
voicing. **Every preset was re-voiced when the defaults changed** so that it boosts: the old values attenuated the guitar (see the table below).
All are
sourced starting points, not exact renders - see the brief's own "Honesty &
framing" section for what these numbers are and aren't calibrated against
(research/manual/forum-derived, not measured against physical hardware).

| Preset | Category | Intent |
|---|---|---|
| **Default** | Init | The shipped parameter defaults, as an explicit, selectable preset: Asymmetric voicing, Drive 12 dB, Level +5.3 dB, Enhanced clip quality, Classic 808 tone stage. |
| **Clean Push** | Guitar | The gentle end of the tight-boost technique: Drive 6 dB, a lower Tight (70 Hz) and less Bite so the low strings keep their weight; Level +6 dB does the pushing. |
| **Classic Boost** | Guitar | A smoother, symmetric-clipping boost (Soft Symmetric voicing, Drive 15 dB) - the closest to the textbook overdrive-in-front-of-an-amp sound, and no longer a copy of Default. |
| **Drop-Tune Tight** | Guitar | Heavier low-cut (Tight 180 Hz) and more Bite (80%) for drop-tuned, fast palm-muted rhythm parts; Drive 24 dB makes up for the bass the high-pass removes. |
| **Smooth Push** | Guitar | Smoother, more amp-like saturation (Soft Symmetric voicing, higher Knee Soften) under a high-gain amp sim, less biased/tube-like edge than the Asymmetric voicing. |
| **Own Distortion** | Guitar | Overture as the main distortion source (clean amp/DI use case) rather than just a pusher - Hard Clip voicing at a real Drive level (22 dB). |
| **Fuzz-Adjacent Lead** | Guitar | Aggressive, brighter lead-boost character - Hard Clip at high Drive (30 dB) with a positive Bite Tilt brightening the output. |
| **Parallel Grit** | Guitar | Blends a driven signal under a clean DI (hybrid rhythm tone) at Mix 35% - the one preset where Mix < 100% is idiomatic. |
| **De-Fizz Cleanup** | Guitar | A gentle top-end cut (Bite Tilt -40%, about -6 dB shelf) for a fizzy high-gain amp sim downstream, with the mids left alone. |
| **Tight Rhythm Gate** | Guitar | The plugin's stated use case, complete: the built-in gate on at -45 dB with the program-dependent Auto release, a heavier low-cut (Tight 150 Hz), plenty of Bite and Drive 22 dB for palm-muted low-tuned rhythm work, plus the signal-dependent Knee Response. Silence between chugs is the point. |
| **Circuit Drive** | Guitar | The circuit-solved **Feedback** voicing at Drive 6 dB - a touch-sensitive, programme-level clipper rather than a clean boost. Level +3.4 dB: the circuit carries 21 dB of in-band gain of its own, and a preset change into this voicing overshoots at higher Levels. Bite and Knee Soften have no effect here by design. |

## What each preset does to the level

Measured through the real processor (`./Tests "[.tone-table]"` prints it): the gain of a -60 dBFS sine
at 1 kHz (below the clipper knee, gate forced off), the RMS change on a palm-muted drop-C chug at
-12 dBFS peak, the RMS change on the reference programme, and that programme's output peak.
`tests/PresetToneTests.cpp` asserts, for every preset and the defaults: at least +6 dB at 1 kHz,
chug RMS no lower than the input's (0.25 dB tolerance), at least +3 dB on the programme, peak below 0 dBFS.

| Preset | 1 kHz | Chug RMS | Programme RMS | Peak (dBFS) | Before: 1 kHz / chug RMS |
|---|---:|---:|---:|---:|---|
| Default | 13.0 dB | 3.5 dB | 8.2 dB | -0.3 | 1.0 dB / -10.3 dB |
| Clean Push | 10.2 dB | 5.8 dB | 7.7 dB | -0.3 | -1.0 dB / -12.3 dB |
| Classic Boost | 13.2 dB | 3.8 dB | 8.3 dB | -0.3 | 1.0 dB / -10.3 dB |
| Drop-Tune Tight | 20.7 dB | 4.4 dB | 10.9 dB | -0.3 | 1.5 dB / -16.9 dB |
| Smooth Push | 10.7 dB | 4.1 dB | 7.3 dB | -0.3 | 3.7 dB / -5.9 dB |
| Own Distortion | 16.2 dB | 4.3 dB | 9.5 dB | -1.6 | 18.4 dB / 6.5 dB |
| Fuzz-Adjacent Lead | 23.6 dB | 7.8 dB | 11.2 dB | -0.3 | 24.7 dB / 8.8 dB |
| Parallel Grit | 13.9 dB | 1.1 dB | 8.5 dB | -0.5 | 4.5 dB / -3.6 dB |
| De-Fizz Cleanup | 12.1 dB | 0.7 dB | 7.0 dB | -0.4 | -6.7 dB / -7.1 dB |
| Tight Rhythm Gate | 19.5 dB | 4.8 dB | 10.7 dB | -0.3 | -8.4 dB / -15.4 dB |
| Circuit Drive | 26.5 dB | 1.6 dB | 6.4 dB | -4.0 | 21.7 dB / -5.7 dB |

Rows after the Tone Stage change (see CHANGELOG) were re-measured with the Tone Stage each preset ships with: Open for Own Distortion, Fuzz-Adjacent Lead, Parallel Grit, De-Fizz Cleanup and Circuit Drive, Classic 808 (about -2.5 dB at 1 kHz, -8.8 dB at 3 kHz) for the others. The Tight Rhythm Gate 1 kHz value is measured with the gate off (its Before value was taken with the gate on, which attenuates a -60 dBFS sine).

See `docs/manual.md` for the full parameter reference and `docs/design-brief.md`
for the sourcing behind each preset's settings.

## Output headroom

Every factory preset is gated by `tests/PresetHeadroomTests.cpp`: rendered through the real
processor at 48 kHz against the suite reference programme (four plucked notes spanning
E1 41.203 Hz to A5 880.000 Hz, twelve harmonics each, peak-normalised to -12 dBFS), a factory
preset's output peak must stay below 0 dBFS, both after a session load and when the preset is
recalled mid-session. The shipped `level` values target -0.3 dBFS on that fixture (Circuit Drive
sits lower because switching into the Feedback voicing overshoots for a moment), so there is
0.3 dB between "a voicing tweak moved the peak" and "the gate goes red".
