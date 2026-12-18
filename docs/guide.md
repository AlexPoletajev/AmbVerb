# AmbVerb guide

[Back to AmbVerb](../README.md) · [Listen](#listen) · [Routing](#routing) · [Editor](#working-with-the-editor) · [Build](#build) · [DSP](#signal-path-and-timing) · [Tests](#verification) · [Benchmarks](#dsp-benchmark)

## Listen

| Recording | What to listen for |
| --- | --- |
| [A 64-channel room in stereo · 11.5 s](https://alexpoletajev.github.io/AmbVerb/#field) | Listen for the change at 4.5 s. A synthetic phrase first plays dry and then in *Bright hall*. Two virtual microphones at ±23° monitor the seventh-order field. |
| [Take the room apart · 28 s](https://alexpoletajev.github.io/AmbVerb/#paths) | Listen to the direct sound, early reflections, late reverb and their sum. Each gets seven seconds. The quiet solos are raised for listening. Turn off level matching to hear the original balance. |
| [One phrase, three distances · 9 s](https://alexpoletajev.github.io/AmbVerb/#distance) | At 0, 3 and 6 s the same four notes play with Distance at 10%, 40% and 70%. The direct sound recedes while the reflected sound stays at the same level. |
| [Stereo insert · 9 s](https://alexpoletajev.github.io/AmbVerb/#insert) | Compare a direct reference with the stereo build at 4.5 s. Both halves use the same direct-path delay and playback gain. |

Follow the sound by harmonic degree in the [listening room](https://alexpoletajev.github.io/AmbVerb/). For offline playback, download the repository and open `docs/index.html`. In [Take the room apart](https://alexpoletajev.github.io/AmbVerb/#paths), pick a signal path and switch the playback trims on or off. You can also [render the examples](../Tests/HostRecall/README.md#render-the-listening-examples) from source. The stereo monitor is a directional downmix. It has no binaural processing.

## Routing

Use **matching Ambisonic input and output buses** in the host. AmbVerb follows
the bus order automatically and displays it in the header. Feed it AmbiX
(ACN channel order, SN3D normalisation). The native plug-in expects an encoded
field and produces an encoded field. Put a speaker or headphone decoder
downstream for monitoring.

| Ambisonic order | Channels in and out | FDN lines |
| ---: | ---: | ---: |
| 1 | 4 | 16 |
| 2 | 9 | 16 |
| 3 | 16 | 16 |
| 4 | 25 | 32 |
| 5 | 36 | 64 |
| 6 | 49 | 64 |
| 7 | 64 | 64 |

The [earlier plug-in](https://github.com/AlexPoletajev/AmbVerb/tree/aa5040c5ce380c32c624a5b5030e6e1deeb7a660) processed third order only. This version defaults to that same order. Hosts vary
in how they expose Ambisonic buses and which orders they allow. An arbitrary
discrete bus with the same channel count is rejected. The VST3 integration
test exercises the actual bundle at all seven orders.

**Prefer VST3 for high orders.** With JUCE 8.0.15, the macOS Audio Unit can
render all seven explicitly configured ACN/SN3D layouts. However, the AU
wrapper advertises only 4, 9 and 16 channels plus the configured initial
layout in its channel-count list. Its list of named ACN/SN3D tags ends at
order 5. Hosts relying on these lists may hide higher orders.

For hosts with stereo tracks, the separate **stereo compatibility build**
maps the sum and difference to W and Y of the third-order core and folds
these two components back to L/R. It exposes two inputs and two outputs.
It is a stereo effect, with no binaural rendering or multichannel output.

### Spatial Stereo

**AmbVerb Spatial Stereo** takes a stereo track and treats L and R as two
sources in one seventh-order room. The two microphones feed the stereo output
directly. The track needs no Ambisonic routing or external decoder.

- Drag either gold circle in **Scene** to move its source. Pull the ring or its
  dot to spread the source. Increasing **Radius** softens directional detail.
  **Height** sets the vertical offset from the mic plane.
- Drag a mint square to move a mic. Turn its arrow to change the bearing.
  The lobe shows relative pickup by angle. **Focus** moves from omni (0)
  through cardioid (1) to a narrow seventh-order pattern (7).
- Select **Src L**, **Src R**, **Mic L** or **Mic R** for exact coordinates,
  including when objects overlap. All 16 scene parameters support automation
  and project recall. **Reset scene** leaves the room and mix intact.
- To hear spacing, move both microphones to the same point with matching
  settings, then drag one sideways. To isolate the reflections use **Wet only**.
  The **Response** tab shows the room core before scene-dependent propagation.

The 6 × 3.6 m grid defines placement coordinates. Room size still controls
the algorithm's delays in samples. Each direct path adds its own source-to-mic
travel time at 343 m/s to the base direct delay. The source inspector shows
just this extra travel time. **Distance** remains a separate direct gain control.

The wet encoder uses ACN/SN3D relative to the mic midpoint. Source radius
sets a Gaussian taper by degree. Early reflections use the 64-channel field
and the late network retains its omnidirectional W input. The output samples
128 plane waves with a shared spacing delay and per-mic time offsets. This
approximates translation of the wet field. Very wide spacings can colour high
frequencies. The direct paths use geometric distances and the integrated
microphone response. Scene changes ramp over 25 ms and leave the room filters
running.

## Working with the editor

Choose a room in the header or step through the six presets with the arrows.
Presets change room size, decay and HF ratio. They preserve the four mix
controls. Double-click a control to reset it, or type a value such as
`750 ms`, `-12 dB`, `mute` or `38,5 %`.

### Follow a sound through the room

Click **Trace** or the room to follow a silent, slowed-down impulse. The
playhead pauses at the direct arrival and the two 60 dB decay targets. Click
again to stop it. Drag across the graph to examine one instant. The ruler
stays fixed from 0 to 12 seconds. The first 200 ms are linear, followed by
a logarithmic section with a continuous slope at the join.

- **Blue** represents the delayed direct signal. **Distance** attenuates
  this path without moving either endpoint. **Wet only** sets Distance to
  100% for sends. Click it again to recover the last direct setting while
  the editor stays open.
- **Amber** marks the early reflections. The six paths in the room light up
  at strong arrivals from the rotation filters. The room is a diagram.
  The algorithm defines spacings in samples, with no physical wall positions
  or dimensions in metres. Drag the handle on the right wall to adjust
  **Room size**. Direct delay and wet pre-delay follow the host rate.
  With no audio device the display explicitly previews 48 kHz.
- **Mint and violet** follow the diffuse tail. Drag the circle to change
  **Decay (T60)** or the diamond to change **HF ratio**. At 100% the two
  symbols stack vertically at the same time. The markers sit at the bottom
  edge if a very low return gain puts the target below the graph.
- **Reverb level** trims the early and late paths together. The three
  numbers below the plot show effective gains after this trim. Hover over
  an individual fader to see its contribution.

During playback the direct line, reflection rays and diffuse field respond
to the respective branch peaks before summing. The stereo version observes
W and Y before fold-down. During a room crossfade these indicators release
until the new room is active. The output meters always show the actual
output. Hover over a meter for its peak in dBFS and, on native buses, its
ACN number, degree and signed index. Resize the editor between 800 × 512
and 1600 × 1024.

### Read the two plots

**Decay** shows the mix and design targets. Early peaks are normalised
before the trim. The tail follows the network's onset window and takes the
end of its fade-in as the reference for a 60 dB fall. The low and high
curves represent the requested DC and Nyquist times. Intermediate curves
use the mean loss per circuit from the actual delay lengths and one-pole
responses. These are guides, especially at very short, dark settings.

![The Bright hall impulse view, with direct, early and late paths](Impulse.png)

*Bright hall with both reverb trims at −12 dB. The [listening example](../Tests/HostRecall/ListenHOA.cpp) uses different mix settings to make the individual paths easier to hear.*

**Impulse** displays separate peak magnitudes for the direct, early and
late paths, relative to a unit input. The probe excites the left channel
in Stereo and the equivalent W + Y pair in HOA. The early display uses the
first two harmonic degrees because higher degrees cannot be excited by
this input. A private, low-priority worker renders the actual W-driven FDN
for the selected bus, including its onset correction. The graph takes the
peak across L/R or across all ACN channels in each time interval. The
three paths can interfere when summed. Their individual maxima cannot be
added to predict the output peak.

Each amber bar shows the strongest early peak in a short time interval.
Two arrivals can share a bar. At larger room sizes the original 16,384-sample
filter limit also cuts off progressively more of the late reflections in
degrees 0–3. The [interactive stereo comparison](https://alexpoletajev.github.io/AmbVerb/Reflexionen.html)
shows both effects. Move the room-size slider to compare
the current filter with an uncapped calculation at 48 kHz. The comparison
uses a left impulse, 2 s T60, 25% HF ratio and a −12 dB early gain.

Neither view injects sound into the host. A mix gesture rescales the stored
peaks immediately. Changes to room, rate or bus invalidate the measurement
and cancel stale work. During host automation the graph follows the
requested settings while the processor blends rooms.

The seven original parameter IDs and ranges are preserved. The processor
reads both the current JUCE parameter state and legacy `ParamAmbverb` XML.

## Build

Use a C++17 toolchain, Git and CMake 3.22 or newer. The first configuration downloads JUCE 8.0.15 and verifies the archive’s SHA-256. The commands below assume a single-configuration Release build or a generator that supports `--config Release`. Use the root CMake project. The Projucer project and older generated files are historical. For an existing JUCE checkout, configure with
`-DFETCHCONTENT_SOURCE_DIR_JUCE=/absolute/path/to/JUCE`.

```sh
cmake -S . -B Build -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release
cmake --build Build --config Release --parallel 3
ctest --test-dir Build -C Release --output-on-failure
```

Products are under `Build/AmbVerb_artefacts/Release/`. macOS builds VST3, AU
and Standalone. Windows builds VST3 and Standalone. Linux also builds LV2.
No installation is performed by the build. On a headless Linux machine, run
the tests under `xvfb-run -a`.

To start with a 64-channel bus, set `AMBVERB_DEFAULT_ORDER=7`. Values 1–7
select the initial order and still allow the host to negotiate other orders.
Keep separate build directories. The default keeps its original VST3 and AU identity, so use the named variants for side-by-side testing. For a new stereo directory the stereo option alone selects the IDs shown below. An existing CMake cache can retain earlier values.

```sh
cmake -S . -B Build-HOA -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON \
  -DAMBVERB_DEFAULT_ORDER=7 -DAMBVERB_PRODUCT_NAME="AmbVerb HOA" \
  -DAMBVERB_PLUGIN_CODE=AvHo -DAMBVERB_BUNDLE_ID=com.alexanderpoletajev.ambverb.hoa
cmake --build Build-HOA --config Release --parallel 3
ctest --test-dir Build-HOA -C Release --output-on-failure

cmake -S . -B Build-Stereo -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON \
  -DAMBVERB_STEREO_COMPATIBILITY=ON -DAMBVERB_PRODUCT_NAME="AmbVerb Stereo" \
  -DAMBVERB_PLUGIN_CODE=AvSt -DAMBVERB_BUNDLE_ID=com.alexanderpoletajev.ambverb.stereo
cmake --build Build-Stereo --config Release --parallel 3
ctest --test-dir Build-Stereo -C Release --output-on-failure
```

### Optional macOS convolution workers

For [Spatial Stereo](#spatial-stereo) use a dedicated build directory. This variant
has its own plug-in code `AvSp` and enables two convolution workers by default
on macOS. Leave `AMBVERB_STEREO_COMPATIBILITY` off.

```sh
cmake -S . -B Build-Spatial -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON \
  -DAMBVERB_SPATIAL_STEREO=ON
cmake --build Build-Spatial --config Release --parallel 3 --target \
  AmbVerb_VST3 AmbVerbVst3HostTest AmbVerbProcessorChecks AmbVerbPartitionedConvolutionTest
ctest --test-dir Build-Spatial -C Release --output-on-failure
```

For a separate native seventh-order VST3 with two convolution workers per room, use the following build. The standard configuration keeps `AMBVERB_DSP_WORKERS=0`. Set it to `1` for early reflections only, or `2` to include the late-field correction. The setting takes effect on a 64-channel bus when the host reports realtime processing at preparation. Lower orders use the ordinary scheduler. The third-order stereo compatibility build requires zero workers.

```sh
cmake -S . -B Build-HOA-MT -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON \
  -DAMBVERB_DEFAULT_ORDER=7 -DAMBVERB_DSP_WORKERS=2 \
  -DAMBVERB_PRODUCT_NAME="AmbVerb HOA MT" -DAMBVERB_PLUGIN_CODE=AvMt \
  -DAMBVERB_BUNDLE_ID=com.alexanderpoletajev.ambverb.hoa.mt
cmake --build Build-HOA-MT --config Release --parallel 3 --target AmbVerb_VST3
```

The audio thread uses completed rows as they become available. It computes outstanding work itself if a worker falls behind. A late worker skips rows the audio thread already mixed. This leaves the original audio delay intact.

On an M1 Pro at 48 kHz and 128 samples, a [paired test](order7-paired.csv) across seven fixed rooms reduced the mean call from 0.769 to 0.122 ms with two workers and the new filter and feedback loops. All 88,080,384 output samples matched. The audio thread can return faster while the process uses more CPU across cores. See the [automation and Core Audio measurements](verification.md#seventh-order-multithreading-on-macos) for timings with zero, one and two workers.

## Signal path and timing

- Supported sample rates range from 8 to 96 kHz. Host blocks can vary in
  length. Processing uses preallocated chunks of at most 1024 samples.
- The original room model places the reverb window at
  `floor(2.5 × room size)` samples and the direct signal 100 samples earlier.
  With the default room at 48 kHz, these delays are 52.08 ms and 50 ms.
  This intentional delay remains audible on inserts. The early convolution
  scheduler uses the existing pre-delay and adds no further delay.
- `EarlyReflections.cpp` builds only the within-degree routes, at most
  680 pairs for 64 channels. All orders use submatrices of the included
  seventh-order rotations. Degrees 0–3 retain eight sidebands per side
  and the original end of the impulse. Degrees 4–7 use 10, 12, 14 and 16
  sidebands respectively and trim trailing energy below −100 dB per route.
  Instances at the same order and spacing share immutable filter spectra.
  Audio histories remain private. The last user releases the spectra.
  Where rounding the axis spacings used to discard the central W tap,
  the crop starts two samples earlier to retain it.
- `PartitionedConvolution.hpp` shares input FFTs across routes and distributes
  work over a frame. The early partition size is 1024 samples,
  increasing to 2048 when the room provides sufficient pre-delay. Silent
  input partitions are skipped while preserving the previous overlap.
  DC and Nyquist share a packed slot. On Apple Silicon the complex products
  use NEON in groups of four frequencies, accumulating two partitions at
  a time in the original order.
- `FeedbackDelayNetwork.cpp` excites the late field from W (ACN 0). A
  normalised Hadamard transform mixes delayed signals internally. Each
  output has its own delay line. To remove the network's initial response,
  a finite one-pole filter handles the part before the first possible
  feedback return. The remaining correction uses the same scheduler as
  the early path with a partition size of 64–1024 samples. At very short,
  dark settings the damping filter's own decay time is bounded by the
  requested low-frequency T60 to prevent a stuck output after an edit.
- Mix changes ramp over 10 ms. During playback a worker prepares room
  changes. During continuous motion, a completed intermediate room can
  enter the crossfade even when newer edits have arrived. This keeps
  long sweeps moving. Settled controls require the exact target.
  The replacement is primed before a 60 ms crossfade. Edits to decay and
  HF ratio at fixed room size retain the ringing delay lines. When reflection
  spacing changes, a 5 ms input crossfade compensates for the two different
  pre-delays. The old reflections decay as the new room takes over. Transitions
  can temporarily cost more CPU. The worker groups structural automation, so
  timing of room changes is approximate during rapid edits or offline renders.

## Verification

`ctest` validates matrix files, checks the convolution engine against
time-domain convolution and exercises the processor, editor and built VST3.
The VST3 test creates the editor twice and checks the reported size and
resize support. A separate [macOS check](../Tests/HostRecall/exports.py)
verifies the symbol list of each plug-in bundle. Processor tests exercise
the room controls, compare impulse plots with the separate audio paths
and check that the path meter leaves those samples unchanged.
Native tests compare new degrees with a separate frequency-domain rotation
calculation, check ACN routing, reset, variable block sizes, ringing tails
and live room changes, and compare the third-order processor with the four
committed 16-channel WAVs. The stereo build runs its own routing and smoke
tests. See [the reference policy](../Tests/ReferenceAudio/README.md).

For a separate [VST3 recall check](../Tests/HostRecall/README.md), I saved seven
parameters, closed the host, then rendered the same impulses in a fresh
process. All 15 comparisons within the standard, HOA and stereo builds
produced identical Float32 audio. A sixteenth check restored a state from
the earlier third-order build. A separate Ableton Live 11 Suite session exercised the stereo VST3. After reopening the Studio set, the rendered file was byte-identical. [Test details, limitations and real-time measurements](verification.md) cover the difference between this session and the native test host.

Run the benchmark or export real editor snapshots from a Release build.

```sh
cmake --build Build --config Release --target AmbVerbRunDspBenchmark
Build/AmbVerbDspBenchmark_artefacts/Release/AmbVerbDspBenchmark \
  --order 7 --sample-rate 48000 --room 1700 --warmup 512 --blocks 256 \
  --json Build/DspBenchmark/order-7.json
Build/AmbVerbProcessorChecks_artefacts/Release/AmbVerbProcessorChecks \
  --snapshots Build/Previews
```

Use `--path-meter` to include the audio-side activity readings in the benchmark.
The benchmark reports preparation time and callback mean, percentiles,
maximum, fraction of the audio deadline and number of missed deadlines
for 64, 128, 256, 512 and 1024 samples. By default every input carries
a signal. Set `--inputs 16` to exercise a partially populated bus. Compare
like-for-like builds, hardware, room settings and warm-up lengths. Timings
measure the processor alone with a settled room. Real host CPU load also
depends on routing, automation, decoding and the rest of the session.

## DSP benchmark

For the current seventh-order build at 128 samples, see [automation and device tests with up to two workers](verification.md#seventh-order-multithreading-on-macos). The [first serial optimizations](verification.md#seventh-order-automation-at-128-samples) and the original steady-room results below are included for comparison.

Apple M1 Pro · macOS 26.5.2 · Release · 48 kHz · all inputs active. Each cell gives the median of three run averages in milliseconds, followed by the number of blocks that exceeded the audio deadline out of 768. These are elapsed times around the processor call on a shared machine.

| Order | Channels | 128 samples · ms / late | 512 samples · ms / late | 1,024 samples · ms / late |
| ---: | ---: | ---: | ---: | ---: |
| 1 | 4 | 0.024 / 0 | 0.097 / 0 | 0.193 / 0 |
| 2 | 9 | 0.050 / 0 | 0.201 / 0 | 0.409 / 0 |
| 3 | 16 | 0.090 / 0 | 0.365 / 0 | 0.732 / 0 |
| 4 | 25 | 0.167 / 0 | 0.675 / 0 | 1.341 / 0 |
| 5 | 36 | 0.296 / 0 | 1.195 / 0 | 2.348 / 0 |
| 6 | 49 | 0.446 / 0 | 1.794 / 0 | 3.536 / 0 |
| 7 | 64 | 0.640 / 0 | 2.580 / 0 | 5.076 / 3 |

At seventh order the 1,024-sample buffer allows 21.33 ms. The longest call took 50.15 ms. In a separate [test with a running audio clock](verification.md#time-budget), the same order also exceeded its deadline at smaller buffer sizes during room changes. Check the order, automation and decoder you plan to use under the load of an actual session.

[Measured blocks by run](steady.csv) · [Path meters active](path-meter.csv) · [Room changes](room-edits.csv) · [Methods](verification.md#time-budget)

## Research and code

[Manipulation der Abstandswahrnehmung von virtuellen Schallquellen in Ambisonics-Systemen](../Master%20Thesis.pdf) · Alexander Poletajev, Technische Universität Berlin, Fachgebiet Audiokommunikation, 30 June 2017.

Chapter 2 develops the rotation filters and the feedback delay network. The current [early reflections](../AmbVerb/Source/EarlyReflections.cpp), [late field](../AmbVerb/Source/FeedbackDelayNetwork.cpp) and [processor](../AmbVerb/Source/PluginProcessor.cpp) show how the implementation evolved. The thesis also describes a historical OSC controller and experimental configurations beyond the seven orders in this plug-in.

[GNU AGPL version 3](../LICENSE) for AmbVerb source. [Scope and third-party credits](../NOTICE.md).
