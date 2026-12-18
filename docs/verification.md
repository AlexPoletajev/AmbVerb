# What I tested

**18 December 2026 · macOS 26.5.2 · Apple M1 Pro · arm64 · Release · JUCE 8.0.15**

For the question “Can I use fourth order?” the most useful distinction is between the layout the processor accepts, the layouts a wrapper advertises and the buses a particular DAW can provide.

## Buses and state

| Check | Observation | Boundary |
| --- | --- | --- |
| Standard, HOA and stereo builds | Five CTest cases passed per build. The native versions match four third-order reference WAVs and exercise higher degrees separately. | Repeated checks include shared test code. Windows and Linux execution are outside this run. |
| Native VST3 | Matching named buses at orders 1–7 at 44.1, 48 and 96 kHz. Order 4 has 25 channels. Order 7 has 64. | An arbitrary group of discrete channels is not an Ambisonic bus. |
| Audio Units | Fifteen explicit renders at 48 kHz. Both native variants produced a direct signal and a tail on every expected channel across seven orders. The stereo build passed on two channels. | The standard build lists 4, 9 and 16 channels. HOA also lists 64. Named tags end at order 5. A host may expose fewer choices. |
| Restart | [Sixteen VST3 trials](../Tests/HostRecall/README.md) in separate processes at 48 kHz. All fifteen same-build responses matched exactly. The largest sample difference when opening an earlier third-order state was 2.46 × 10⁻⁹. | The host restores seven parameters and negotiates the bus explicitly. A sustained tail is not stored. |

Use the [build commands](../README.md#build) and [host checks](../Tests/HostRecall/README.md). CMake embeds the rotation tables. No assets need to be copied into the plug-in by hand.

## Opening the editor twice

An intermediate Apple Silicon build passed the audio-only tests and aborted during slider creation when the VST3 test host requested the editor. Both the test host and the plug-in link JUCE. Limiting the macOS bundle's exported symbols to the format entry points resolved the failure with the very same host executable. The native VST3 went from 9,970 externally visible definitions to three.

With the corrected configuration, five fresh processes for each of the three variants created and destroyed the editor twice, for 30 openings in all. Each editor reported 1,000 × 640 and resize support. The test exercises the VST3 view without attaching it to a visible DAW window. [Check the exports](../Tests/HostRecall/exports.py) and [repeat the VST3 test](../Tests/Vst3HostMain.cpp).

```sh
python3 Tests/HostRecall/exports.py Build Build-HOA Build-Stereo
ctest --test-dir Build -C Release -R '^AmbVerbVst3Host$' --repeat until-fail:5 --output-on-failure
```

In the separate listening experiment, adding the isolated direct, early and late responses at seventh order reproduced the mixed field to within **4.10 × 10⁻⁸** across 21,504,000 uncompressed samples. Comparison takes place before downmixing and before raising the quiet paths for solo listening. [Recreate the comparison](../Tests/HostRecall/README.md#listen-to-the-three-paths-separately).

## Ableton Live 11 Suite

The **stereo VST3** ran in Live 11.1.6 with a 44.1 kHz session and a 256-sample buffer. A synthetic eight-second input fell silent at 4.5 s. I checked the saved processor state in three sets and compared four freeze renders. The two Studio WAV files, separated by a save and reload, were byte-identical. The direct arrival was measured against the bypass attack.

| Set | Room size | T60 | HF ratio | Direct arrival | Level against bypass |
| --- | ---: | ---: | ---: | ---: | ---: |
| Studio | 1,000 samples | 2.00 s | 25% | 2,400 samples · 54.42 ms | −4.00 dB |
| Bright hall | 1,580 samples | 2.60 s | 72% | 3,850 samples · 87.30 ms | −4.00 dB |

Live reported that separate controller state was unimplemented. All seven settings were in the processor state, including the adjusted room values. The test used the stereo preview build. On rebuilding from the same processor sources, the stereo preview and fresh plug-in produced identical impulse responses in the isolated host. The equivalent comparison passed for all seven orders of the native HOA build.

Live detected the native plug-in. A full multichannel DAW project with decoding, saved automation and long-term load remains unverified.

## Time budget

[Steady room data](steady.csv) contain three passes at each order with every input active. At each buffer size the test warmed up for 512 blocks, then timed 256. The room spacing was 1,700 samples. Columns ending in `Us` are microseconds. The [summary table](../README.md#dsp-benchmark) reports the median of the three per-run means.

At a block size of 128 samples, the seventh-order processor took 0.640 ms with the path meters idle and 0.648 ms with them active. The [meter runs](path-meter.csv) cover orders 4 and 7. These timings include metering in the processor. They exclude screen drawing and do not isolate the cost of metering from changes in background load.

For the [room edit test](room-edits.csv), a separate macOS host paced calls to the 64-channel VST3. It used a fixed room, changed decay or changed spacing every half second. Each run lasted about three seconds per condition and excluded the first third of a second. The observations below pool three runs. All time columns in this second CSV are microseconds. CPU figures cover the calling thread only.

| Sample rate · buffer | Fixed room | Decay edits | Spacing edits |
| --- | ---: | ---: | ---: |
| 48 kHz · 64 | 76 / 6,000 | 60 / 6,000 | 3 / 6,000 |
| 48 kHz · 256 | 1 / 1,497 | 12 / 1,497 | 0 / 1,497 |
| 96 kHz · 64 | 22 / 12,000 | 7 / 12,000 | 205 / 12,000 |
| 96 kHz · 256 | 33 / 3,000 | 8 / 3,000 | 38 / 3,000 |

Each cell shows elapsed-time deadline overruns divided by measured calls. At 96 kHz with 64 samples and spacing edits, 63 of those 12,000 calls also exceeded the budget on the processing thread's own CPU clock. Background load and scheduling were uncontrolled. A missed budget in this harness is a performance warning. Actual device dropouts require a measurement in the intended host.

[Run the probes](../Tests/HostRecall/README.md#additional-macos-checks) · [Listen](https://alexpoletajev.github.io/AmbVerb/) · [Back to AmbVerb](../README.md)
