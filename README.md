# Key & Cut – Schwung audio effect for Ableton Move

## Use case

Imagine you're on vacation and your Ableton Move is with you. In the evening, around the campfire, the JBL speaker is playing, and someone feels like singing. Connect the Move to the speaker and stream the music to it via AirPlay. Plug your Boya or DJI microphone into the Move's Line In and hand over the mic. With this effect you can transpose the song, turn the original vocalist down, and even slow it down if the rap is too fast. Let the party begin!

A karaoke helper for the [Schwung](https://github.com/charlesvestal/schwung) Signal Chain. It works live on whatever the slot is playing (Line In, AirPlay or any other source):

- **Key**: moves the song up or down in semitones, without changing its tempo.
- **Tempo**: slows the song down by up to 5%, without changing its key.
- **Cut**: turns the lead vocal down so that the person singing along is in front. It reduces the vocal, it does not remove it completely.

## Use

1. Load the music source into a slot, e.g. **Line In** (Input Mode: Stereo) or **AirPlay**.
2. Add **Key & Cut** as an audio effect in the same slot.
3. Turn Cut to about 80%, then set Key to suit the singer. If the song is too fast, turn Tempo down.

Keep the singer's microphone out of this slot, otherwise it is shifted and cut as well.

| Knob | Parameter | Range | Default | |
|---|---|---|---|---|
| 1 | Key | −12 … +12 st | 0 | Key change in semitones |
| 2 | Cut | 0 … 100% | 0% | How much the vocal is turned down |
| 3 | Width | 0 … 100% | 80% | How far from the centre still counts as vocal. Lower keeps more of the music |
| 4 | From | 60 … 500 Hz | 200 Hz | Below this nothing is cut, which keeps bass and kick. Lower it for a deep voice |
| 5 | To | 2 … 16 kHz | 9 kHz | Above this nothing is cut, which keeps cymbals and air |
| 6 | Tempo | −5 … 0% | 0% | How much slower the song plays |

The settings are saved with the slot and work with Schwung's module presets.

### Tempo

The source keeps playing at its own speed, so a slowed-down song falls behind it: at −5% by 3 seconds a minute, at −1% by 0.6. Turning Tempo down adds no delay of its own, and the module wins the time back where it can:

- **Silence** (below −60 dB) is cut short after a second, so a pause between two songs, or pausing the source, catches up.
- **Turning Tempo back to 0** returns to the live sound at once. This skips the part the song was behind, so do it between songs.
- After 47 seconds of delay (16 minutes without a pause at −5%) it returns to live by itself and starts over.

Faster than the original is not possible, because the music has not arrived yet. When you stop the source, the music goes on until the delay has played out.

### Screen reader

With Schwung's screen reader on, every knob is spoken by its full name and value ("Tempo, -3 %"), and so is the module's help. This is done by Schwung itself, there is nothing to set in the module.

## What to expect

- **The vocal must be in the centre of a stereo mix**, as in most songs. On 24 seven-second excerpts from the MUSDB18 test set (Cut 100%, default Width) the vocal dropped by about 14 dB (median) in the 200–6000 Hz range, and the music in the same range by 8.5 dB; over the full range the music lost about 2 dB. It varies a lot by song: wide, doubled or very reverberant vocals are reduced less.
- **Mono sources** have no centre to tell apart, so Cut takes the instruments in the vocal range down too.
- **Latency is 93 ms**, constant, also when all controls are at 0. Only Tempo adds to it, see above. Nobody hears it when singing to the music that comes out of Move, but on-screen lyrics from another device are that much ahead.
- **Memory**: 8 MB per instance, for the Tempo buffer.
- **CPU**: at Key 0, Cut 0 and Tempo 0 the effect is only a short delay. Otherwise the work comes in one burst every 8 audio blocks (23 ms), which keeps the latency down.

## Requirements

Made for and tested against the chain host of Schwung 1.12.0.

| Schwung | |
|---|---|
| 0.7.8 and later | Loads, plays and shows its parameters |
| 0.3.53 – 0.7.7 | Audio works, but the chain host does not hand the parameter page to the UI |
| older | Not supported |

This was checked by loading the module into those versions' chain hosts on a PC, not on a Move with old firmware.

## Installation

In Schwung Manager use **Install Custom Module** at the bottom of the Modules page with this repository's URL (once there is a release), or upload `dist/key-and-cut-module.tar.gz`.

From source:

```bash
./scripts/build.sh                  # dist/key-and-cut-module.tar.gz
./scripts/test.sh                   # tests the built module (needs aarch64 Linux)
./scripts/install.sh [move.local]   # builds and copies it to the Move over ssh
```

Building needs only an aarch64 GCC: native, or `g++-aarch64-linux-gnu` on a PC.

## How it works

All functions share one STFT (4096 samples, 1024 hop), so using them together costs little more than using one.

- [`src/dsp/vocal_cut.h`](src/dsp/vocal_cut.h) compares the mid and side energy of each frequency bin, and takes out what is in the centre, in the vocal range, and tonal rather than drum-like.
- The pitch and tempo change is [Signalsmith Stretch](https://github.com/Signalsmith-Audio/signalsmith-stretch). The copy in `src/dsp/third_party` is modified: it gives access to the spectrum, passes audio that is neither transposed nor slowed down through unchanged, and tunes low notes more accurately.
- [`src/dsp/engine.h`](src/dsp/engine.h) buffers what a slowed-down song is behind, and brings it back to live.

`tests/render.cpp` runs a raw audio file through the module and prints the time per block.

## License

[MIT](LICENSE). Includes [Signalsmith Stretch](src/dsp/third_party/signalsmith-stretch/LICENSE.txt) and [Signalsmith Linear](src/dsp/third_party/signalsmith-linear/LICENSE.txt), and Schwung's plugin API headers, all MIT.

## Info

Developed with help of an AI, testing in progress (by human)...
