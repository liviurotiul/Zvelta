# CRATER: sound list and controls

CRATER is a library of dark hits and build-ups: snare bombs, impacts, risers, swells, and the techno Rumble Kick.
43 sounds. It works like a drum sampler: **every sound has its own key, and all of them are loaded at once**.
You don't switch kits.

Put CRATER on its own MIDI track next to your drums and play or draw notes.

C3 is middle C (note 60). Some hosts call that note C4: the note numbers in the tables are always right.

## How the keyboard is laid out

One octave per kind of sound:

| Octave | Section | What it's for |
|---|---|---|
| **C1–B1** | **SNARE BOMBS** | Big snare hits with huge dark tails |
| **C2–B2** | **IMPACTS** | Booms, trailer hits, metal hits, sub drops |
| **C3–B3** | **RISERS** | Build-ups that end exactly on a bar line, 1 to 8 bars long |
| **C4–B4** | **SWELLS** | A reversed swell that rises into the next bar line, where you play its hit |
| **C5–B5** | **TECHNO** | The Rumble Kick and its techno hits |

Some keys are empty on purpose. A few great sounds are better than twelve average ones.

**Handy:** D1 (note 38) is the snare note of General MIDI and of most drum maps. Copy a snare hit from your
drum clip into the CRATER clip and it plays **Classic Bomb**.

**Playing tips**
- **Velocity = intensity.** Harder hits are louder, dirtier and bigger. On a riser, velocity sets how loud and
  how bright it ends.
- **Tuned sounds** *(tuned)* follow the **KEY** knob (default D, for D-standard guitars). Their low notes sit on
  the key note or its fifth, so they never clash with the riff.
- **Choke:** a new bomb cuts the previous bomb's tail. Deep Boom and Sub Drop cut each other. Metal hits ring
  together. Each new Rumble Kick or Dirty Rumble cuts the one before.
- **Your own snare makes the bombs much better.** See "Your own snare" below.
- **Even loudness.** Every bomb plays at the same loudness, and so does every impact. Risers end a few dB under
  the hits, so the hit you land on the bar is always clearly louder than the build.
- **Clean one-shots, not a mix.** Every sound is dry of mix moves: no ducking, no sidechain pumping, no bus
  compression or limiting is baked in. Tails just decay. Each sound has one fixed level so a section plays evenly.
  If you want a tail to duck under your drums, sidechain it in your host. The only sounds that pump are the ones where
  the pump *is* the sound: Pump Bomb, Machine Pump, the two rumble kicks and Reverse Rumble.
- **Repeats are never identical.** A hit played again within two seconds is a few cents and half a dB of brightness
  different. The rumble kicks and Noise Blast stay exactly the same, as in every techno loop.

---

## SNARE BOMBS: C1 to B1

| Key | Note | Sound | What it is |
|---|---|---|---|
| C1 | 36 | **Sub Bomb** *(tuned)* | Classic Bomb with a deep sub on the one |
| C#1 | 37 | — | |
| D1 | 38 | **Classic Bomb** | The reference bomb: a hard hit in a dense room, then a 6-second dark hall that builds under the hit and simply decays. The tail keeps the snare's body and wires and goes from bright to dark as it rings, with a lower, darker space under it |
| D#1 | 39 | **Cannon** *(tuned)* | Snare pitched down onto your key, with a low body on the key note. Heavy and driven, and equally heavy in every key |
| E1 | 40 | **Cathedral Bomb** | The snare in a huge, wide 7-second space. For intros and big moments |
| F1 | 41 | **Gated Bomb** | A dense bomb cut off hard (a quarter note by default), for stops and stabs |
| F#1 | 42 | **Pump Bomb** | The tail dips and breathes back in on every beat for two bars, in time with the song. Great for breakdowns |
| G1 | 43 | **Metal Bomb** *(tuned)* | Bomb with a struck steel plate ringing in your key |
| G#1 | 44 | **Tonal Bomb** *(tuned)* | A long, dark snare with a tuned ring |
| A1 | 45 | **Blast Bomb** | Bomb with a dark, low explosion and rubble falling just after the hit |
| A#1, B1 | 46, 47 | — | |

## IMPACTS: C2 to B2

| Key | Note | Sound | What it is |
|---|---|---|---|
| C2 | 48 | **Deep Boom** *(tuned)* | A big sub boom with a hard, noisy hit on top and a grainy dark tail |
| C#2 | 49 | **Sub Drop** *(tuned)* | A sub that falls two octaves onto your key note |
| D2 | 50 | **Trailer Hit** *(tuned)* | The big movie-trailer hit: crack, a deep drum thud, body, sub, a long dark tail and debris |
| D#2 | 51 | **Distant Thunder** *(tuned)* | A soft, far-away boom that rolls on for about 8 seconds |
| E2 | 52 | **War Drums** *(tuned)* | Three big low drums struck together, like a drum ensemble |
| F2 | 53 | **Metal Hit** *(tuned)* | A deep struck metal bar in your key: a bright metallic strike over a heavy ring that fades into a dark hall |
| F#2 | 54 | **Steel Slam** *(tuned)* | A short steel slam for breakdown accents. The tail is short so the riff comes back |
| G2 | 55 | **Ash Gong** *(tuned)* | Gong-like hit whose shimmer swells in, then rings for about 7 seconds |
| G#2 | 56 | **Frozen Hit** *(tuned)* | A boom that leaves a dark, slowly moving drone fading over two bars |
| A2–B2 | 57–59 | — | |

## RISERS: C3 to B3

**How risers land.** A riser always ends exactly on a bar line. The **LENGTH** knob sets how long it is: 1, 2, 4
or 8 bars (4 by default). The riser lands that many bars after the bar you start it in.
- Put the note on the **first beat** of the bar where the build starts to hear the whole riser.
- A note later in that bar still lands on the same bar line. It simply starts part-way through the riser.
- To land a hit with it, put a bomb or impact on the downbeat where the riser ends. The riser stops on the bar
  and leaves only a short echo that dies away by itself. Nothing ducks: if you want the echo out of the way, turn
  on GATE (no echo at all) or sidechain it in your host.
- The screen shows where a riser will land, for example `LANDS BAR 37`.

| Key | Note | Sound | What it is |
|---|---|---|---|
| C3 | 60 | **Dark Air** *(tuned)* | A dark noise riser in three layers that each move on their own, with a dark whistle in your key. The bright air only arrives near the end, and over the last two bars its brightness pulses in time (a filter, not a volume duck): quarters, then eighths, then sixteenths |
| C#3 | 61 | **Vacuum** *(tuned)* | A noise riser with a falling sub that sucks shut and stops a 1/16 note before the bar, leaving a hole for your hit |
| D3 | 62 | **Tension** *(tuned)* | A dark string- or brass-like cluster bending up into your key, with bowing that gets faster and faster. Its low rumble clears out just before the bar, so your hit owns the low end |
| D#3 | 63 | **Endless** *(tuned)* | A tone that seems to rise forever, then lands on your key note on the bar |
| E3 | 64 | **Machine Pump** | The techno riser: rising machine noise that pumps on the beat, then on 8ths, then on 16ths |
| F3 | 65 | **Reverse Crash** | A long reversed cymbal (up to 2 bars) with a darker swoosh under it |
| F#3 | 66 | **Snare Roll** | A snare roll in 16ths, then 32nds, getting louder, higher and brighter: the metal fill build. Sounds best with your own snare |
| G3–B3 | 67–71 | — | |

## SWELLS: C4 to B4

**How swells land.** A swell is only the swell: a reversed tail that rises out of silence and stops exactly on the
next bar line, at any tempo. It does **not** contain the hit. Play the matching hit yourself on its own key, on that
bar line (the table names the partner); that way you can pick, move or mute the hit, and nothing is pre-mixed.
- Put the swell's note **anywhere in the bar before** the bar line. A note on the first beat plays the whole swell:
  one bar, rising from silence, narrow at first and opening wide. A later note gets a complete, shorter swell made
  for the time that is left, so it still rises from silence into the bar.
- A note sitting right on a bar line (within 30 ms, for example a copied downbeat) counts as being on that bar,
  so its swell lands on the bar after.
- At slow tempos a swell has a longest length (2 to 4 seconds) and starts a little into the bar.
- Every swell ends at the same level, 5 to 12 dB (RMS) under its partner hit, so the hit is clearly the loudest
  moment.

| Key | Note | Sound | What it is | Play with (on the bar line) |
|---|---|---|---|---|
| C4 | 72 | **Reverse Boom** *(tuned)* | A dark reversed hall | **Deep Boom** (C2) |
| C#4 | 73 | **Sub Swell** *(tuned)* | A bright noise build over a reversed sub hall | **Deep Boom** (C2) or **Sub Drop** (C#2) |
| D4 | 74 | **Reverse Bomb** | A reversed bomb hall | **Classic Bomb** (D1) |
| D#4 | 75 | **Delay Swell** *(tuned)* | Reversed snare echoes in 16ths across the whole bar | **Cannon** (D#1) |
| E4 | 76 | **Trailer Swell** *(tuned)* | A reversed hall and cymbal | **Trailer Hit** (D2) |
| F4 | 77 | **Reverse Metal** *(tuned)* | Metal ringing backwards with a bright shimmer, rising in your key | **Metal Hit** (F2) |
| F#4 | 78 | **Reverse Gong** *(tuned)* | A gong swell | **Ash Gong** (G2) |
| G4–B4 | 79–83 | — | | |

## TECHNO: C5 to B5

The new hits are as loud as the bombs. The snare hits (D5, D#5, E5) cut each other's tails, like the bombs do.

| Key | Note | Sound | What it is |
|---|---|---|---|
| C5 | 84 | **Rumble Kick** *(tuned)* | **The big dark hard-techno kick.** A hard-clipped kick with a distorted rumble on the same note that pumps in time with your host. Put it on every beat for BOOM BOOM BOOM; no sidechain needed |
| C#5 | 85 | **Dirty Rumble** *(tuned)* | Industrial version: crushed tom-like kick, growlier rumble with a gritty 1/16 grind |
| D5 | 86 | **Warehouse Slam** *(tuned)* | A distorted snare and clap slam with a low thud, in a concrete room. About a second long, so it leaves room for the next beat |
| D#5 | 87 | **Echo Bomb** | A snare that repeats in dotted eighths, left and right, each echo dirtier and darker than the one before. SIZE sets how many you hear |
| E5 | 88 | **Driven 909 Bomb** | An overdriven drum-machine snare whose hall is cut dead after half a bar |
| F5 | 89 | **Rumble Impact** *(tuned)* | The drop hit: a low hit with a distorted, growling hall under it, mostly sub |
| F#5 | 90 | **Concert 808** *(tuned)* | A long, warm 808 on your key note; a huge, quiet 10-second hall answers only its knock |
| G5 | 91 | **Resonator Hit** *(tuned)* | A metal pipe struck in your key, with a minor chord of overtones |
| G#5 | 92 | **Factory Clank** | A short, crushed clank of a metal plate that rattles as it is hit. DIRT up breaks it into bits |
| A5 | 93 | **Noise Blast** | Dark noise burst, half a bar long. It stays above the kick's low end, so you can fire it over the Rumble Kick |
| A#5 | 94 | **Reverse Rumble** *(tuned)* | The rumble backwards: it opens up into the next bar and already pumps on the beats. It lands like the swells above and does **not** contain the kick: play **Rumble Kick** (C5) on that bar line |
| B5 | 95 | — | |

**Rumble Kick tips**
- Play it on every quarter note. Each new kick cuts the previous rumble, so it pumps by itself at any tempo.
- Play 1/8 notes for a faster, tighter pump. Leave a gap and the last rumble rings out into the break.
- **PUMP** sets how much rumble you get. **DARK** up makes it deeper; down makes it growlier. **DIRT** makes it
  nastier.
- **Machine Pump** (E3) is the riser made for it: run it into the first Rumble Kick of the drop.

---

## Knobs and buttons

Few controls, all with a tooltip: hover for half a second. Knob changes apply to the **next** hit. Sounds that are
already ringing are left alone.

| Control | Kind | What it does |
|---|---|---|
| **SIZE** | Big knob | How big the space is, from a tight pit to a cathedral. Affects every tail, and the echo a riser leaves after it lands |
| **DARK** | Big knob | How dark the tails are. On risers: how late and how far they open up (more DARK = brightness arrives later and stops lower). On the Rumble Kick: how deep the rumble is |
| **DIRT** | Knob | From clean to crushed to filthy. Above 50 bombs and impacts also get brighter and rougher. The sub stays clean (except the techno rumble, which is meant to be dirty) |
| **TAIL** | Stepped knob | The longest a hit may ring, in time with your song: DESIGN (as made), 1/8, 1/4, 1/2, 1 bar, 2 bars. It never makes a sound longer. Risers don't use it |
| **LENGTH** | Stepped knob | How long the risers are: 1, 2, 4 or 8 bars. Only the risers use it |
| **KEY** | Stepped knob, C to B | The key of every tuned sound. Default **D** |
| **PUMP** | Knob | How hard things pump: the rumble kicks' rumble, Reverse Rumble's beats, the Pump Bomb's dips and the Machine Pump riser. Nothing else |
| **GATE** | Button | Hits: cut off hard at the TAIL length, or after a quarter note while TAIL is on DESIGN (the gated sound). The rumble kicks ignore TAIL and GATE. Risers: stop dead on the bar with no echo |
| **SUB** | Button | On: the deep sub layers play. Off: CRATER leaves the deep low end alone, which is good when your kick and bass already fill it |
| **SNARE** | Button | **SYNTH** uses CRATER's own snare. **YOURS** uses a snare WAV you dropped onto the screen. It changes all the bombs, Reverse Bomb, Delay Swell, Snare Roll, Warehouse Slam and Echo Bomb. The built-in snare is tuned to KEY |
| **SPACE** | Small knob | Tail level against the dry hit. Swells ignore it: they are all tail |
| **VOLUME** | Small knob | Output level |

**Your own snare**
- Drop a snare WAV onto the window (8, 16, 24 or 32 bit, or float). On Linux this was tested with a simulated drag only, not yet in a
  real host.
- Dropping a file sets SNARE to YOURS. The button switches back to SYNTH.
- A heavy, roomy metal snare suits most bombs; a bright, cracking one suits Cannon; one with a clear pitch suits Tonal Bomb. A bounce
  of your own drum track works too.
- CRATER only remembers **where the file is**; it never copies it. Use the VST3 version for this: the VST2 version forgets the
  file when the project is closed.
- Your snare's attack is kept as recorded. After the hit, CRATER tames its ring so the bomb tail doesn't hum on the
  snare's note.
- If you drop a file that can't be read, CRATER keeps the snare it had.
- If you move or delete the file, CRATER goes back to its own snare and says `SNARE MISSING`.
- A snare whose own head rings at a clear pitch keeps a little of that pitch in
  the long tails, most of all in the Pump Bomb.

**Presets** (top right of the screen) only set the sound knobs. They never change KEY, LENGTH or SNARE, or
which sound is on which key:

| Preset | What it does |
|---|---|
| **Default** | Everything as designed |
| **Tight** | Small, gated and dirty: stops and riffs |
| **Huge** | Bigger and darker rooms: intros, trailers |
| **Filthy** | More drive, more pump: techno, deathcore |
| **Layer** | No subs, less room: to sit on top of other drums |
| **Bone Dry** | Hardly any room: for a reverb of your own |
| **Cathedral** | The longest, brightest hall |
| **Broken** | Driven flat out, cut after a quarter note |
| **Club** | Full pump, a bar of tail: four to the floor |
| **Abyss** | Everything huge and lightless: drones, endings |

## The screen
- The big display is the **map**: five rows (BOMBS at the bottom, TECHNO at the top), with 12 keys each. Empty keys
  are dark.
- Every sound has its own small symbol, in the colour of its row.
- Keys light up when they play. **Hover** a key to see its name, note and a line about it. **Click** it to hear it.
- On the right, a small moon shows what you play. Under it is the key or knob under the mouse, otherwise the last
  sound. For a riser or swell, it shows where it will land (`LANDS BAR 33`). `RENDERING` appears for a moment after
  knob changes while CRATER rebuilds the sounds. A riser is built the first time you use it.

## What CRATER does not do
- No orchestra and no choir.
- There is no WAV export and no kit switching.
- A riser or swell still lands on the bar when the tempo changes under it, but a big jump is heard in the build. Keep
  the tempo steady across build-ups.
