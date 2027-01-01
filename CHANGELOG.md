# Changelog

What you notice when you use the plugins. If you have projects from before this version, read [Old projects](#old-projects).

## 1.0.0: first public version

Every plugin has a version number of its own; most of them existed before this release.

### All plugins

- New screens that show what the sound is doing, with an explanation for every part when you point at it.
- Window size from 100 to 400 %, undo and redo, A/B compare, preset browser. Click the handwritten *zvelta* or the preset's name.
- Linux versions.
- A setup for Windows and an install script for Linux. Plugins are installed to a folder `Zvelta`.

### LBass 1.4

- VOICE: CLASSIC is the old sound, MODERN a second engine tuned on recorded basses. MODERN works up to 160 Hz, its GROWL and CLANK only add.
- PUNCH lifts the front of the picked notes by up to 6 dB, also in a fast riff; soft picks get less. CAB is a bass cabinet for a plain DI.
- MATCH shows the loudness difference to the input; a click sets OUTPUT so that both are equal.
- Nine new presets (15 in all). Everyday Metal is the all-round start.
- Repaired: LEVEL SAFE ducked the first note after a rest by up to 8.5 dB and moved the stereo image; less aliasing in GROWL and CLANK.

### Octopussy 1.2

- DROP: the low voice goes down 1 to 12 semitones instead of always an octave, with three tuning presets. For recorded tracks: the
  latency stays 150 ms.
- GRIT distorts only the octave, up to a fuzz bass. LOW CUT takes lows out of it. STEREO keeps the width of double-tracked guitars.
- Finds about half more of the picks in recorded guitar (1073 instead of 721 of 1550) with the same share of false ones.
- Palm mutes and other very short notes keep their pick at low PUNCH, also the first one of a fast run.
- Eleven new presets (17 in all).
- Repaired: clicks at note changes and when GATE moves, GATE made quiet notes dull, exports lost the last quarter second.

### Scalpel 1.1

- MID: 10 dB up or down around 800 Hz, before the amp. LOW CUT: a steep cut that follows your tuning.
- LEARN sets GATE from your noise and TUNING from your lowest string.
- Eight new presets (14 in all). Lead Sustain, Funk Cutting and Thrash Push are reworked.
- Repaired: the gate started open, so a short burst of noise got through when playback started; one broken sample from another plugin could silence Scalpel.

### Neon Rack 1.1

- MODE: three more kinds of chorus (Duo, Trio, Rotor). BLOOM: a long reverb with a soft octave shimmer. REPEATS: louder and longer echo.
- Nine new presets (21 in all).
- Repaired: SQUASH crushed the first chord after a pause, swelled up over the first seconds and distorted low notes.

### Kaleido 1.0.1

- The sound, the controls and the 19 presets stay as they were.
- Repaired: LO-FI sounded different at every sample rate (at 48 kHz it is as before). The delay on the screen was wrong on low notes, and
  the MAGIC meter did not follow MAGIC.

### Patina 1.1

- Two new devices, Handheld Game and Empty Arena (18 in all). The older ones have a new voicing and are easier to tell apart.
- MIX works more evenly with the phones, AM Radio, Shellac 78, Memo Recorder, Video Tape and Dusty Loop.
- Repaired: the level depended on what was played before, and exports differed from playback.

### Bigfoot 1.1

- SUB: a clean sine under the lowest note. EDGE: distorted mids and highs, the lows stay as they are.
- WALK: hold a key and one of eight patterns plays in time with the song.
- Knobs work over their whole travel; the CLASSIC switch brings the old behaviour back.
- Twelve new patches (36 in all).
- Repaired: notes below E1 vanished, fast repeats sounded different from hit to hit, notes got lost after "all notes off", long echoes at slow
  tempos.

### Plastikeys 1.2

- BITE: driven mids, so that a bass is heard next to guitars. SPEAKER: the small speaker of a home keyboard. OCTAVE and TOUCH.
- FULL: knobs work over their whole travel, and the patches are matched in loudness.
- A keyboard on the screen that can be clicked. Choosing a patch keeps VOLUME.
- Twelve new patches (36 in all).
- Repaired: PD Bass lost its fundamental on held notes; pulse patches sounded different at every sample rate.

### Prism 1.2

- TOUCH: how much playing strength changes the tone. RATE: speed of arpeggios, gates and synced movement.
- Knobs work over their whole travel. Eleven new patches (37 in all), several old ones reworked.
- Repaired: arpeggios dropped steps, old reverb came back when SPACE was turned up, DRIVE swallowed the attack of short notes, long tails
  were cut off in exports.

### Hellforge 2.1

- DOUBLE plays the part twice, left and right, like a double-tracked guitar. PUNCH sharpens the attack. CAB: five miked cabinets or none.
- Twelve new patches (44 in all). High notes are cleaner.
- Repaired: the first hit after a rest was 7 to 12 dB too quiet on many riffs; the sound depended on the host's block size; after
  turning VOLUME in a pause the next note still began at the old level; a broken tempo from the host could crash the plugin.

### Epoch 1.1

- ERA switches between MODERN (new sound) and CLASSIC (version 1.0).
- AIR, WIDTH, DUCK and a choice of echo times. Expression, breath control and time signatures.
- Twelve new patches (64 in all).
- Repaired: equal notes on most hits and basses were up to 9 dB apart, hanging notes after choosing an arpeggio with the pedal down,
  clicks when SPACE or ECHO is raised from 0.

### Crater 1.0

- 43 sounds, one per key. Risers and swells land on the bar, also while the tempo changes.
- Takes your own snare as a WAV file, on Linux too (tested there with a simulated drag only).
- Repaired: an export could hang; closing Crater could take seconds on a busy computer.
- Ten presets; Bone Dry, Cathedral, Broken, Club and Abyss are new since the test versions.
- DIRT above 50 makes bombs and impacts brighter and rougher; before, it made the bombs duller.

## Old projects

Projects from earlier versions open with the same presets and settings, and new features are off. The repairs apply to them too, so
some things sound different. All figures are measured; if a mix depends on a level, check these first:

| Plugin | What changes in an old project |
|---|---|
| Hellforge | **Sparse playing gets louder**, because first hits are no longer too quiet. With one hit per bar at 120 bpm most riffs gain 1.4 to 3 dB, SHREDDER 3.5 dB, **WAR DRUM 10 dB**. Steady playing stays within 0.2 dB. |
| Neon Rack | Mostly **0.5 to 1.5 dB quieter** once the compressor has settled, about 2 dB with the Fusion presets, up to 3.5 dB with Fusion and a high SQUASH. The very first notes are 4 to 10 dB louder in the first half second; after about two seconds this is over. With LINE and SQUASH both on, up to 3.7 dB less around 14 kHz. |
| Octopussy | The octave follows your picking more closely, clicks less, and is less dull on quiet notes when GATE is on. Palm mutes and other very short notes start harder at low PUNCH, most of all in Bass VI; single peaks can be up to 7 dB higher. Most ringing notes start as loud as before or harder, so with PUNCH at 0 fewer notes swell in. A track that relied on missed picks sounds different. |
| Plastikeys | Held PD Bass notes are 3 to 4 dB louder, because the low end no longer fades. Riddim Bass changes when DETUNE is up. Choosing a patch from the list switches the project to the new knob behaviour (FULL). |
| Epoch | Opens in CLASSIC. All 52 patches stay within 1 dB of the average note of 1.0, nearly all single notes within 1.5 dB. 1.0 played some notes louder or softer by chance, so one note can be further away. Repeated notes on most hits and basses differ much less in level than before. Leviathan, Music Box, Harp Pluck, Clockwork and Anvil vary about as before. Short notes on Grid Arp and Night Arp are louder, because their first step is no longer lost. |
| Bigfoot | Opens with CLASSIC on. Mostly within 0.5 dB. **Laser Zap is up to 7 dB louder on overlapping lines and up to 11 dB over held keys.** With DETUNE at 5 % or lower, Sync Scream and Thick Mono gain up to 5.5 dB (Sync Scream up to 7 dB on fast repeats of one note), Pedal Bass 1.7 dB, Night Drive 1.1 dB, and Prog Solo can lose 2 dB. Dark Strings up to 0.7 dB louder, Slow Sweep with glide about 1 dB quieter. Single notes on chord patches alternate between left and right. |
| Prism | Opens with the patches of 1.1 (the screen says V1.1 SOUND). Arpeggios play every step, attacks survive DRIVE, old reverb tails stay away. Choosing a patch again, even the same one, loads today's version. |
| Patina | Opens with the first voicing (V1.0). Full mixes stay within about 1 dB. Very dynamic clean guitar through Phone Speaker, Memo Recorder, AM Radio, FM Radio, Disco Pump or Phone Call is **2 to 5 dB louder**, and a loud part after a quiet intro 7 to 11 dB (also with Next Room). |
| Kaleido | At 48 kHz the sound is identical. At other sample rates LO-FI sounds slightly different. |
| LBass | The same sound with LEVEL SAFE off. With it on, the first note after a rest is no longer ducked; with a lot of CLANK some basses lose about 1 dB above 9 kHz. Presets 1 to 6 have new levels, which you hear only when you choose them again. |
| Scalpel | Identical with the gate off. With the gate on, only the very start differs: the gate now starts closed. |
| Crater | With DIRT at 50 or below only Ash Gong, Reverse Gong (more top) and the end of Concert 808 change. Above 50 the bombs and six other hits (Deep Boom, Trailer Hit, Metal Hit, Frozen Hit, Concert 808, Resonator Hit) are brighter and rougher at the same loudness. |

- **Automation of the patch or device** plays the same patches as before. Only a curve drawn freely between the steps can briefly pass a
  new one.
- **VST2 versions** keep nothing but the knob positions and cannot tell an old project from a new one. Everything above about old
  settings is true for VST3 only. In VST2, Bigfoot (CLASSIC), Epoch (ERA) and Patina (VOICING) can open with the new
  sound: switch them back by hand. Plastikeys and Prism can open on a different patch: choose the right one again.
