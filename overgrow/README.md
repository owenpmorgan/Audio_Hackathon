# Overgrow

A guitar effect (VST3 + AU, macOS) that grows a little world of nature around
your playing: field recordings, birds and frogs calling in the trees, soft
hits on your picks, a pad grown from your own notes, reverse swells, grains
and a whistled counter-melody, in a breathing space with a worn-tape sheen.
**The dry guitar always passes through untouched.**

Its nature sounds are made on your own Mac by **Stability AI's Stable Audio
Open Small**, while you play. Every session sounds different, and the plugin
keeps moving on to fresh sounds instead of looping the same files. Until the
first ones are ready it plays a small built-in starter kit (1.7 MB).
See [AI sounds](#ai-sounds-stability-ai-stable-audio-open-small).

## What you hear

Three kinds of nature sound play together:

- **Beds**: long textures (a stream, a breeze in the pines, rain on a tent,
  crickets). Two play at once, on two layers that pick different kinds (water
  with wind, rain with insects...), and each changes on its own schedule.
- **Wildlife calls**: birds, frogs, owls, a cuckoo... They call by themselves,
  here and there, while you play. Each call comes from a random place and
  distance: far ones are softer, darker and further back in the reverb. They
  pick up about 1.5 s after you start playing and trail off over about 10 s
  after you stop.
- **Hits**: short foley (a drip, wood, ice, a pebble) set off by your picking.
  With **Tune** up they ring briefly at the notes you are playing.

Two things keep it from repeating:

- A sound is never picked again while it is still among the last few played
  (up to 4).
- A bed loops at most about twice before its layer moves on, and fresh AI
  sounds are always preferred over ones already heard.

Sounds with a pitch (most bird calls, chimes) are tuned to your key when they
are triggered. They move at most a semitone, onto the nearest note of the key
Overgrow hears you playing in.

## Using it

Turn up the big **Overgrow** flower: everything grows together. At 0 % you
hear your dry guitar, bit for bit. Shape the sound with the knobs on the three
tabs on the right. Hover over anything and the help line at the bottom says
what it does; double-click a knob to reset it.

**sound** tab

| Layers | |
|---|---|
| **Pad** | A soft pad grown from the notes you play (spectral freeze). It swells in over ~1.5 s, follows the harmony and rings on in your key when you stop. |
| **Nature** | Volume of the two beds and of the hits. 50 % = normal, 0 % = none. |
| **Wildlife** | How many birds, frogs and owls call, and how loud. 50 % = normal, 100 % = +6 dB and more often, 0 % = none. |
| **Swells** | Some notes come back reversed a moment later, rising out of the reverb. |
| **Grains** | Tiny fragments of the last ~1.5 s of your playing, scattered around you. Most are an octave up, some at pitch or an octave down, about a third backwards. Octaves only, so they never leave your key. |
| **Whistles** | A whistled counter-melody that answers your playing, always in your key, slower than you and against your line. When you stop it settles on the home chord and fades. 0 % = off. |

| Character | |
|---|---|
| **Tune** | The hits ring briefly at the notes you play instead of a plain click. |
| **Body** | What the Tune ring is made of: **Kalimba**, **Marimba**, **Glass** or **Pure**. |
| **Wear** | Worn-tape character on everything Overgrow adds: wow, flutter, lo-fi grit, soft dropouts. |
| **Reverb** | The soft, dark space around the textures. It dips under each pick and blooms back in the gaps. |
| **Guitar Verb** | How much of the guitar itself goes into the reverb (the dry guitar is never changed). The host shows it as Guitar Reverb. |
| **Volume** | Overall level of everything Overgrow adds. The host shows it as Texture Level. |

**nature** tab: **Low Cut**, **Low**, **Mid** and **High** shape the tone of
all the nature sounds together, never your guitar. The ±12 dB bands sit at
about 250 Hz, 1 kHz and 5 kHz. **Change** sets how often each bed moves on
(default every 40 s) and **Fade** sets how long its crossfade takes.

**feel** tab: **Sensitivity** sets how soft a pick still triggers things
(0 % = -10 dB, 100 % = -70 dB; the line on the input meter is the threshold).
**Attack** and **Release** set how quickly the pad, beds and grains open when
you play, and how long they stay open after you stop.

**Presets** set the Overgrow, Pad, Nature, Wildlife, Swells, Grains, Whistles,
Tune, Wear, Reverb and Guitar Verb knobs. They leave Body, Volume, the nature
and feel tabs, and the sound folder alone.

| Preset | Overgrow | Pad | Nature | Wildlife | Whistles | Character |
|---|---|---|---|---|---|---|
| Default | 50 | 70 | 50 | 50 | 50 | |
| Gentle Garden | 35 | 55 | 45 | 35 | 20 | light |
| Overgrown | 80 | 80 | 65 | 70 | 55 | more of everything |
| Nature Walk | 60 | 35 | 85 | 80 | 0 | mostly field recordings and wildlife |
| Whistling Forest | 65 | 50 | 65 | 60 | 90 | whistle-led |
| Grain Cloud | 60 | 45 | 40 | 30 | 30 | Grains 85 |
| Lo-fi Tape | 60 | 65 | 50 | 40 | 30 | Wear 75 |
| No Whistles | 50 | 70 | 50 | 50 | 0 | Default without the whistle |

### The window

The window is drawn like a crayon picture book.

- **Top:** the title, the **AI sounds** switch and the preset menu.
- **Middle:** an animated garden, with the big flower knob on the left and
  the tabs on the right. Under them are three status lines:
  - the key Overgrow hears (and the notes the pad and Tune ring at);
  - the two beds growing now (`*` marks a sound just made by Stable Audio);
  - what the AI generator is doing.
- **Bottom:** the help line, then **folder...** (choose your own sounds),
  **reload** (draw a fresh selection and wake the generator) and
  **starter kit** (go back to the built-in sounds).

The garden reacts to the knobs and to what is playing:

| | in the garden |
|---|---|
| Overgrow | vines climb the frame, flowers open on the hills |
| Nature | the weather of the beds playing: rain falls from a cloud, the pond ripples, the grass leans in the wind, bees drift over the flowers |
| Wildlife | little birds fly over; each call you hear lands a bird on the tree or the fence, singing |
| Pad | soft ribbons of light across the sky |
| Swells | bubbles rise from the pond |
| Grains | fireflies |
| Whistles | the bird on the branch whistles its notes |
| Tune | dew drops sparkle when a hit rings |
| Wear | the picture yellows and trembles like an old film |
| Reverb | mist settles in the valley |
| key | day in a major key, dusk in a minor one |

### What the Overgrow knob does

| Overgrow | pad | hit chance (x pick strength) | min gap | grains/s | calls/s while playing | bed ceiling | reverb |
|---|---|---|---|---|---|---|---|
| 0 % | off | 0 | - | 0 | 0 | silent | 0 (output = dry guitar, bit for bit) |
| 50 % | 59 % | 50 % | 0.5 s | 2.6 | ~0.25 | -17 dB | 0.45 |
| 100 % | 100 % | 100 % | 0.2 s | 4.6 | ~0.4 | -8 dB | 0.90 |

These figures assume the other knobs at their defaults:

- **Grains:** measured at Grains = 40 %. The rate scales with that knob, up to
  11.5 per second at 100 %.
- **Calls:** measured at Wildlife = 50 %; at Wildlife = 100 % they reach
  0.9 per second, never closer than 0.5 s apart.
- **Bed ceiling:** measured at Nature = 50 %.

## AI sounds (Stability AI Stable Audio Open Small)

Overgrow's sounds come from **Stable Audio Open Small**
([stabilityai/stable-audio-open-small](https://huggingface.co/stabilityai/stable-audio-open-small)),
run locally on your Mac's GPU (PyTorch MPS) by a small Python daemon,
[`generator/overgrow_gen.py`](generator/overgrow_gen.py). Nothing is sent
anywhere and no API key is needed. The starter kit was made with the same
model.

**How it works**

- **On demand.** While an instance is being played, the plugin writes how many
  sounds it wants ready. The daemon keeps a **pantry** on disk stocked to
  that: 24 hits, 6 beds and 16 calls. It generates only while someone plays
  and quits after 5 idle minutes. The plugin starts it again the next time you
  play.
- **Its own prompts per pool.**
  - **Beds:** 23 scenes in four kinds (water, air, rain, life). It chooses
    the kinds heard least lately, so the two layers can contrast, and leans
    bright in a major key and dark in a minor one.
  - **Calls:** five families: songbirds, doves and cuckoos, night callers,
    water birds, woodland. Each batch is one family, avoiding species heard
    lately.
  - **Hits:** soft close-up foley, avoiding materials used lately.
- **Clips.** Hits are 1.5-3 s, beds 10-11 s, calls 3-5 s. Sampling uses
  8 steps with the ping-pong sampler and no classifier-free guidance
  (cfg 1.0; the model is adversarially post-trained).
- **Cleanup before anything is kept.**
  - **Beds** must be continuous. A splash or blast is turned down or the bed
    is rejected. A bed is also rejected if a bird sings in it, because birds
    belong to the calls (except "life" beds such as crickets or frogs).
  - **Calls** are rejected if no clear call stands above the background. The
    background between calls is gated down, the clip is trimmed to where the
    call is heard (5.5 s at most), and its pitch is measured.
  - **Hits** must start on their attack and decay. They are cut before a
    second hit, and tonal ones get their pitch measured.
- **Freshness.** Each generated sound has a budget: a hit plays 3 times, a
  call twice, a bed comes in once. After that it is "used up": the pools
  prefer anything fresher, and the next new sound replaces it. Starter and
  folder sounds are replaced first.
- **Nothing is wasted.** The plugin only claims a sound from the pantry when
  it has room for it (beds first, then calls, then hits). A claimed sound is
  deleted from disk. What is left in the pantry survives, so the next session
  starts fresh immediately.
- **Shared.** Several instances share one daemon (`flock` on `daemon.lock`)
  and one pantry.
- **Speed.** On Apple Silicon the model loads in about 10 s. A batch of 2 beds
  or 4 calls takes about 6 s.
- **Without it.** If the generator is not installed, the model is not
  downloaded, or **AI sounds** is off, Overgrow plays the starter kit or your
  folder. The AI status line says which.

**Setting it up** (once; needs [uv](https://docs.astral.sh/uv/) via
`brew install uv`, and about 3 GB of disk)

1. On
   [huggingface.co/stabilityai/stable-audio-open-small](https://huggingface.co/stabilityai/stable-audio-open-small),
   accept the model license yourself (Stability AI Community License; free
   under its revenue threshold).
2. Install the generator environment, then log in to Hugging Face with your
   own account ("Log in with your browser", or your own read token):

   ```bash
   generator/setup_generator.sh
   ```

   ```bash
   "$HOME/Library/Application Support/Overgrow/Generator/venv/bin/hf" auth login
   ```

3. Download the model (and its T5 text encoder) and time one batch of each
   kind:

   ```bash
   generator/setup_generator.sh --model
   ```

Then press **reload** in the plugin (or reopen it).

The setup pins what stable-audio-tools 0.0.20 needs on a Mac:

- Python 3.10;
- NumPy 1.x, for its pinned PyWavelets;
- PyTorch Lightning 2.5.5, which it imports even for inference.

It also repairs a few SciPy modules that recent macOS refuses to load
(`generator/fix_macos_binaries.py`).

**Files** (`~/Library/Application Support/Overgrow/Generator`)

```
venv/                               Python 3.10 + stable-audio-tools 0.0.20
overgrow_gen.py                     the daemon (copied from generator/)
pantry/{oneshots,beds,calls}/       ready sounds: <time>-<id>-<name>.wav + .json (prompt, seed, kind, pitchHz)
claimed/                            sounds a plugin instance is loading
demand/<instance>.json              each playing instance: "keep N ready" (+ the key)
status.json, daemon.log             what the daemon is doing
```

Other uses of the generator:

```bash
"$HOME/Library/Application Support/Overgrow/Generator/venv/bin/python" generator/overgrow_gen.py --make DIR --oneshots 12 --beds 6 --calls 8
```

```bash
generator/make_starter_kit.sh
```

- `--make` fills `DIR/{oneshots,beds,calls}` once.
- `make_starter_kit.sh` regenerates `Resources/Starter/`; rebuild the plugin
  afterwards. `--from DIR` packs WAVs you already have instead.
- `--backend fake` makes synthetic placeholder sounds without the model; the
  tests use it.

## Sounds

The plugin reads, in order:

1. the folder you picked with **folder...** (saved with the session);
2. `~/Music/Overgrow/Sounds`;
3. the built-in starter kit.

With **AI sounds** on, fresh Stable Audio sounds join whichever of these is
playing and gradually take its place.

A sound folder has up to three subfolders (any depth, symlinks followed,
WAV/AIFF/FLAC):

```
Sounds/
  oneshots/   (or hits/)              short hits, fired on your picks
  beds/                               long textures, looped
  calls/      (or birds/, wildlife/)  wildlife, called on its own
```

A bed's kind is guessed from its name, so the two layers can pick different
kinds:

- **rain:** rain, drizzle, storm...
- **water:** stream, river, waves, drip...
- **air:** wind, breeze, leaves, rustle...
- **life:** cricket, frog, bee, cicada...

**Starter kit** (`Resources/Starter/`, AAC, 1.7 MB, all made with Stable Audio
Open Small and picked by hand):

- **7 beds:**
  - leaves rustling in a warm summer breeze
  - soft wind through pine trees
  - a warm summer drizzle on a garden
  - a calm river flowing
  - gentle waves lapping on a pebble beach
  - soft rain on a tent roof
  - bees humming around flowers in a garden
- **10 calls:**
  - a single tree frog croaking
  - a small owl calling
  - a cricket chirping
  - a jay calling
  - a distant loon call
  - a goldfinch twittering
  - a warbler singing
  - a skylark singing
  - a wood pigeon cooing
  - a cuckoo calling

  Tonal calls carry their measured pitch in the file name (`-pitch-947`), so
  they are tuned to your key like generated ones.
- **12 one-shots:** wooden sticks, a wooden bead, a knock on a tree trunk, a
  bird's wing flutter, a pebble in a stream, a raindrop on a leaf, a sea
  shell, gravel, an ice cube, cracking ice, a terracotta tile, a walnut shell.
  They are all unpitched, since they can play before Overgrow knows your key.

This repo's `Sounds/` folder has test material:

- `Sounds/*/generated/` holds synthetic test sounds; regenerate them with
  `python3 tools/generate_test_sounds.py`.
- `Sounds/*/packs/` holds symlinks into the sample packs next to the repo,
  curated by `python3 tools/link_sample_packs.py` (edit its `PICKS` table to
  change the selection). The packs themselves are never modified.

Pick the folder with **folder...** to use it.

On load every sound is prepared once:

- **Trim:** silence below -50 dB under its peak is cut from both ends.
- **Resample** to the host rate.
- **Normalise:** hits and calls to -1 dBFS peak; beds to -20 dBFS RMS, peak
  capped at -1 dBFS.
- **Loop prep (beds only):** the tail is crossfaded into the head.
- **Length caps:** hits 6 s, calls 8 s, beds 45 s (a random window of longer
  files).

The pools hold 32 hits, 8 beds (shared by the two layers) and 16 calls. A
larger folder is rotated: every 20 s one new file per pool replaces the
oldest. Worst case, with every slot full at maximum length, is about 260 MB
per instance at 48 kHz. With generated sounds (all much shorter) it is about
100 MB.

## Build, install, test

Requires CMake 3.22+ and Xcode (command line tools). CMake downloads JUCE 9.0.6
automatically (FetchContent).

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
```

```bash
cmake --build build -j
```

The plugins end up in `build/Overgrow_artefacts/Release/{VST3,AU}`. To
install them, copy them into your plug-in folders:

```bash
ditto build/Overgrow_artefacts/Release/VST3/Overgrow.vst3 ~/Library/Audio/Plug-Ins/VST3/Overgrow.vst3
```

```bash
ditto build/Overgrow_artefacts/Release/AU/Overgrow.component ~/Library/Audio/Plug-Ins/Components/Overgrow.component
```

```bash
auval -v aufx Ogrw Ovgr
```

Plugin codes: manufacturer `Ovgr`, plugin `Ogrw`, bundle id
`com.overgrow.plugin`. Ableton Live only loads a new build after you quit and
reopen it.

Configure options:

- `-DOVERGROW_COPY_PLUGINS=ON`: copy the plugins into `~/Library/Audio/Plug-Ins`
  on every build.
- `-DOVERGROW_BUILD_STANDALONE=ON`: also build a standalone app.
- `-DOVERGROW_BUILD_TESTS=OFF`: skip the tests.
- `-DCMAKE_OSX_ARCHITECTURES="arm64;x86_64"`: universal binary.
- `-DFETCHCONTENT_SOURCE_DIR_JUCE=/path/to/JUCE`: use a local JUCE checkout.

Run the tests:

```bash
ctest --test-dir build --output-on-failure
```

There are two test programs:

- `overgrow_core_tests`: unit tests of the DSP core, without JUCE.
- `overgrow_render_test`: an offline render through the real processor and
  loader thread. It fails on any heap activity inside `processBlock()`, and
  covers the generator pantry with the fake backend.

## Architecture

```
Source/core/      portable C++17, no JUCE: Init(sampleRate) / Process() style
  EnvelopeFollower   attack/release peak follower
  OnsetDetector      envelope jump over a slow reference + gate + hold-off
  Sample             one sound: planar float data, pool, kind (water/air/rain/life),
                     pitch, play budget
  SamplePool         fixed-size ring of borrowed Sample pointers, ranked by freshness
  OneShotPool        12-voice player: rotating palette, anti-repeat history,
                     key tuning at trigger, near/far outputs (hits and calls)
  BedPlayer          two decks, equal-power crossfades; two players share one
                     pool and avoid each other's loop and kind
  SpectralBloom      spectral-freeze pad (phase vocoder, flutter gate, swell envelope)
  ReverseSwell       continuous capture + reversed playback of picked notes
  GrainCloud         16-grain granular cloud over a 1.5 s history, octaves only
  KeyResonator       8 notes x up to 4 modes at the Body's overtone ratios
  PitchTracker       pitch of each new note (spectrum after the pick minus before)
  KeyEstimator       Krumhansl-Kessler key profiles, hysteresis; tuning ratios
  CounterMelody      rule-based counterpoint line and its whistle voice
  SampleEq           low cut, low shelf, mid bell, high shelf, smoothed
  TapeWear           wow/flutter/drift delay, hold + bit reduction, dropouts
  SpaceReverb        8-line Hadamard FDN with diffusers, damping and modulation
  Fft, Filters       small radix-2 FFT, RBJ biquads
  SampleConditioner  trim / resample / normalise / loop-prep (background only)
  OvergrowEngine     ties it together: routing, sends, ducking, the wildlife
                     scheduler; lock-free queues
  SpscQueue          wait-free single-producer/single-consumer ring

Source/sources/   JUCE, non-realtime
  SoundSource        interface for anything that produces sounds
  FolderSoundSource  scans + decodes the sound folder
  EmbeddedSoundSource the starter kit compiled into the plugin
  GeneratorSource    talks to the Stable Audio daemon through files:
                     demand, pantry claims, status; launches it when needed
  SampleLibrary      background thread: sources -> conditioning -> FIFO

Source/plugin/    JUCE AudioProcessor (dry + engine wet layer) and editor
  Doodle             the hand-drawn toolkit: palette, wobbly ink, crayon fill
  GardenScene        the animated garden
  PluginEditor       look-and-feel, layout, tabs, status
```

**Signal flow.** The mono sum of the input feeds two envelope followers:

- **A fast, fixed one** (0.5 ms / 20 ms) drives onset detection, because it
  dips between repeated notes. Onsets fire the hits and swells, and send a
  duck pulse to the pad and the reverb.
- **The user-shaped one** (Attack/Release) opens the beds and the pad, and
  marks you as playing. That "activity" is what lets the wildlife call.

**Wildlife.** Calls are a Poisson process. The rate is
`0.9 * (0.25 + 0.75 * Overgrow) * Wildlife^1.2 * activity` calls per second,
with at least 0.5 s between calls. Each call draws:

- a pan and a distance;
- a gain that drops with distance;
- a split between a near bus and a far bus. The far bus is lowpassed at
  3.2 kHz and sent mostly to the reverb.

The calls come from a palette of 6 that rotates every 15 s.

```
hits  = NatureEq(one-shots) * 2*Nature
beds  = NatureEq(layerA*0.85 + layerB*0.6) * 2*Nature
calls = NatureEq(near calls) * 2*Wildlife;   far = Lowpass3k2(far calls) * 2*Wildlife
tune  = Resonators[Body](hits) * Tune
whistles = CounterMelody(pitch of each new note, key) * 2*Whistles * Overgrow^0.75
wet = hits*0.55*(1 - 0.75*Tune) + beds + pad*duck + swells*0.5 + grains*0.6
    + tune*0.7 + whistles*0.7 + calls*0.6 + far*0.3
    + Reverb(hits*0.8*(1 - 0.5*Tune) + beds*0.12 + pad*0.35 + swells + grains*0.8
             + tune*0.8 + whistles*0.8 + calls*0.35 + far + guitar*GuitarReverb) * mix*duck
out = dry + Wear(wet)    (wet is exactly 0 at Overgrow = 0)
```

Wear always runs on the wet layer, so the textures sit ~6 ms behind the dry
guitar. That is inaudible for ambience, and the dry path itself has no
latency.

**Key and tuning.** The counter-melody listens ~90 ms into each picked note
and takes its pitch from the partials that note added. Each note feeds the key
estimate.

When a hit or a call with a measured pitch is triggered, `KeyEstimator::TuningRatio`
finds the nearest note of the current key (searching an octave either side)
and the voice plays at that ratio, at most ±1 semitone. Sounds without a pitch
play with a small random spread.

The whistle starts about an octave above your average register. It picks each
next note by score:

- consonance with your note;
- contrary or oblique motion;
- small steps;
- recovering from leaps;
- no parallel fifths or octaves.

It is deterministic: the same playing gives the same line.

**Real-time rules:**

- The audio thread never allocates, frees, locks or touches files. Samples
  arrive as finished buffers through a lock-free FIFO (`EngineCommand`).
- A sample leaving a pool (rotation, reload, rate change) goes to a
  "graveyard" until no voice or deck reads it. It then goes back to the
  loader through a second lock-free FIFO, where it is deleted.
- `tests/RenderTest.cpp` arms an `operator new`/`delete` tripwire around every
  `processBlock()` call.

### Sound sources and freshness

A source implements `overgrow::SoundSource` (`Source/sources/SoundSource.h`).
`service()` runs on the library thread and submits decoded sounds through
`SoundSink::submit()`. The processor registers three sources: the starter kit,
the folder and the Stable Audio generator.

A sound may carry a `playBudget` (0 = stock, never used up), and
`SamplePool` ranks samples fresh < stock < used up.

- **Picking.** Palettes and bed players pick the freshest sound that is not
  in their recent history.
- **Inserting into a full pool.** The new sound replaces the stalest sample,
  preferring one that is not sounding, then the most played, then the
  oldest. If every sample is fresher than the newcomer, the newcomer is
  dropped instead.
- **Room for new sounds.** The engine publishes per-pool sizes and
  fresh/stock/used-up counts. `GeneratorSource` uses them to claim only what
  it can place.

The daemon is one per user, guarded by an `flock` on `daemon.lock`, and the
plugin starts it detached with `nohup` and `nice 10`.

- It reads `demand/*.json`, written every 4 s by playing instances and
  considered stale after 20 s.
- It keeps the pantry stocked to the largest demand.
- It writes each sound atomically: the `.json` first, then a `.wav.part`
  renamed into place.
- A plugin claims a sound by renaming it into `claimed/`, so two instances
  never get the same one.

### Porting the core

`Source/core` builds on its own: the `overgrow_core` target, checked by
`overgrow_core_tests`, never includes JUCE. On a microcontroller, feed
`OvergrowEngine::Process()` from the audio callback; it renders the full wet
layer, reverb included.

The memory-heavy parts are sized in `Init()`:

- the pad: an 8192-point FFT, ~0.4 MB (pass a smaller `fftOrder`);
- the swell capture ring: ~1 MB at 48 kHz (shorten `maxLengthSec`);
- the reverb lines: ~0.1 MB.

Run the conditioning step and the `Sample` allocation off-line or on a
low-priority task, and hand samples over through `Commands()` / `Retired()`.

## How it maps to botanica production

The sound design follows techniques producers describe for the genre
([Splice](https://splice.com/blog/what-is-botanica-music/),
[How to design botanica sounds](https://publish.obsidian.md/arendleejessurun/Atlas/Music+production/Sound+design/How+to+design+botanica+sounds),
[reverse reverb](https://splice.com/blog/what-is-reverse-reverb/)):

| Production technique | In Overgrow |
|---|---|
| Swells from reversed tails | **Swells** |
| Pitched swells built from the song's own motif | the **Pad**, made from your notes |
| Layered pads, reverb freeze, spectral processing | the Pad's spectral freeze |
| Field recordings faded in and out | the two bed layers |
| Organic percussion as sparse accents | the **hits** |
| Unpitched sounds pitched through resonators | **Tune** |
| Whistled counter-lines | **Whistles** |
| Granular textures from the song's own audio | **Grains** |
| Lossy, worn character | **Wear**, applied only to the textures |

The `renders/` folder has before/after examples from earlier versions
(v1-v5) of a random phrase, an Eb-major arpeggio and a guitar-harmonics
phrase.
