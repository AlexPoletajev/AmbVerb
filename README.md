# AmbVerb

AmbVerb is a JUCE reverb for full-sphere Ambisonics. Directional early
reflections use three frequency-dependent rotations. A feedback delay network
(FDN) creates the diffuse tail.

![AmbVerb on a seventh-order, 64-channel bus](docs/AmbVerb.png)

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

The initial layout defaults to third order for existing sessions. Hosts vary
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
degrees 0–3. The [interactive stereo comparison](docs/Reflexionen.html)
shows both effects. Download the HTML file and open it locally to compare
the current filter with an uncapped calculation at 48 kHz. The comparison
uses a left impulse, 2 s T60, 25% HF ratio and a −12 dB early gain.

Neither view injects sound into the host. A mix gesture rescales the stored
peaks immediately. Changes to room, rate or bus invalidate the measurement
and cancel stale work. During host automation the graph follows the
requested settings while the processor blends rooms.

The seven original parameter IDs and ranges are preserved. The processor
reads both the current JUCE parameter state and legacy `ParamAmbverb` XML.

## Build

Use a C++17 toolchain, Git and CMake 3.22 or newer. CMake fetches JUCE 8.0.15
on first configuration. For an existing JUCE checkout, configure with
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
These examples use distinct product names and IDs for testing alongside the
default plug-in.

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
- `FeedbackDelayNetwork.cpp` excites the late field from W (ACN 0). A
  normalised Hadamard transform mixes delayed signals internally. Each
  output has its own delay line. To remove the network's initial response,
  a finite one-pole filter handles the part before the first possible
  feedback return. The remaining correction uses the same scheduler as
  the early path with a partition size of 64–1024 samples. At very short,
  dark settings the damping filter's own decay time is bounded by the
  requested low-frequency T60 to prevent a stuck output after an edit.
- Mix changes ramp over 10 ms. During playback a worker prepares room
  changes, discards superseded settings and publishes the latest room.
  The replacement is primed before a 60 ms crossfade. Edits to decay and
  HF ratio at fixed room size retain the ringing delay lines. When reflection
  spacing changes, a 5 ms input crossfade compensates for the two different
  pre-delays. The old reflections decay as the new room takes over. Transitions
  can temporarily cost more CPU. The worker groups structural automation, so
  timing of room changes is approximate during rapid edits or offline renders.

## Verification

`ctest` validates matrix files, checks the convolution engine against
time-domain convolution and exercises the processor, editor and built VST3.
The wrapper test opens and reopens the VST3 view. Processor tests check
that all seven controls change both drawings while the time labels stay
fixed. They also compare the probe against isolated audio paths and verify
that enabling the path meter leaves those samples unchanged.
Native tests compare new degrees with a separate frequency-domain rotation
calculation, check ACN routing, reset, variable block sizes, ringing tails
and live room changes, and compare the third-order processor with the four
committed 16-channel WAVs. The stereo build runs its own routing and smoke
tests. See [the reference policy](Tests/ReferenceAudio/README.md).

Run the benchmark or export real editor snapshots from a Release build.

```sh
cmake --build Build --config Release --target AmbVerbRunDspBenchmark
Build/AmbVerbDspBenchmark_artefacts/Release/AmbVerbDspBenchmark \
  --order 7 --sample-rate 48000 --room 1700 --warmup 512 --blocks 384 \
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
