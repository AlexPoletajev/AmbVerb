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

## Seventh-order automation at 128 samples

For the latest build, see the [multithreading measurements](#seventh-order-multithreading-on-macos) below. This section documents the first round of serial optimizations.

MacBook Pro, M1 Pro, 48 kHz, all 64 inputs active, native arm64 Release VST3, editor closed. Each 128-frame block has **2.667 ms**. The [test host](../Tests/HostRecall/README.md#seventh-order-automation-and-null-test) requested macOS realtime scheduling and paced callbacks with the Mach clock. It ran one plug-in at a time with no decoder, audio interface or DAW session.

The [timing records](order7-128.csv) compare the build at `a05eec3`, the optimized build with paired spectral products and moving-room updates, and a discarded experiment that held the previous room in memory. The 15-second runs were sequential in that order. Each measured 5,500 callbacks per condition after warm-up. The six-second runs measured 2,125 per condition. The CSV includes additional six-second rechecks for both baseline and optimized builds. System load varied. Raw times are in microseconds.

### Steady DSP comparison

The [six processor runs](order7-steady.csv) used the original benchmark at room size 1700, 512 warm-up blocks and 256 measured blocks, alternating baseline and optimized builds three times. At 128 samples the median of the three run means fell from 633.54 to 587.55 microseconds (7.3% less time). The fraction of the audio budget went from 23.76% to 22.03%. Three of 768 baseline callbacks exceeded the budget and zero of 768 optimized callbacks did. This unpaced test excludes the host and structural automation.

### Paced VST3 results

**The optimized build still missed deadlines.** The 15-second runs below show per-call elapsed times in milliseconds and counts above 2.667 ms. The two sides of each arrow show baseline and optimized respectively.

| Condition | Median | 99th percentile | Worst | Over budget / 5,500 |
| --- | ---: | ---: | ---: | ---: |
| Fixed room | 0.674 → 0.614 | 0.787 → 0.799 | 1.570 → 1.178 | 0 → 0 |
| T60 steps | 0.716 → 0.640 | 1.026 → 0.967 | 1.677 → 1.429 | 0 → 0 |
| Room size steps | 0.703 → 0.630 | 1.397 → 1.344 | 11.452 → 50.065 | 16 → 4 |
| Combined steps and mix ramps | 0.785 → 0.875 | 1.475 → 1.605 | 1.832 → 3.140 | 0 → 2 |
| All controls moving every block | 0.864 → 0.883 | 1.031 → 1.373 | 2.425 → 5.239 | 0 → 1 |

The four automation conditions together went from 16 to 7 over-budget calls in 22,000. The worst elapsed time increased. During size steps, one of the four late calls also exceeded budget on the processing thread's CPU clock. The probe did not identify a cause for the longest stall. Its absolute timer also catches late starts and subsequent blocks finishing behind schedule. These results do not establish dropout-free playback.

The two shorter optimized runs had zero over-budget calls in the four automation conditions (17,000 callbacks combined). The separate dry-delay tracking probe recorded five misses in the second short run. Across all three runs, baseline and optimized missed 25 and 7 respectively in 39,000 automated callbacks per build, excluding the dry probe. The corresponding absolute finish counts were 53 and 39. The baseline fixed-room median ranged from 0.674 to 1.383 ms, so the numbers describe these runs on a shared machine.

The extra A/B cache experiment had 79 misses with combined automation in the longer run and 14 in its short run. It was removed. Variation even in the fixed case makes attribution of individual spikes uncertain.

### What changed in the output

The [null tests](../Tests/HostRecall/README.md#seventh-order-automation-and-null-test) produced byte-identical Float32 streams from baseline and the optimized serial build on this Mac.

| Capture | Samples across all channels | Peak difference |
| --- | ---: | ---: |
| Seven fixed rooms, gain automation, noise and tails | 36,700,160 | 0 |
| Timed 1637 → 1460 → 1637 switch with a ringing tail | 5,242,880 | 0 |

Continuous structural automation intentionally behaves differently. Previously, a request arriving during filter construction could invalidate every intermediate design. In the 15-second tracking probe the original dry impulse stayed at one dominant offset while the size moved. The optimized serial build showed 61 distinct offsets and reached the requested final offset of 48. The worker combines edits, so a sweep still lags and can skip intermediate values. The tracking probe measures an offset modulo the block size, not the number of completed rooms.

The filters, reflection truncation, feedback network, sample delays and fade curves remain the same. Workload during a sweep can increase because the new build actually crossfades.

## Seventh-order multithreading on macOS

The earlier build prepared room changes on a separate thread. The new [optional workers](guide.md#optional-macos-convolution-workers) also process the audio. `AMBVERB_DSP_WORKERS=1` offloads the early reflections. With `2`, a second worker handles the convolution that removes the initial part of the late response. Counts apply per room, so a crossfade can use up to four convolution workers. The recursive feedback network and output mix stay on the audio thread.

The room's existing pre-delay gives the workers time to run. Each reads a snapshot of the input history, publishes its transformed inputs, then publishes whole output rows in order. Separate storage protects the snapshot across a reset or a wrap of the history buffer. The audio thread schedules any missing work against the original playback boundary and applies overlap-add exactly once. A late worker can skip rows already mixed by the audio thread. Only room disposal and teardown wait for a worker to exit.

Both worker modes also let the room builder design degree seven alongside degrees zero through six. During fast sweeps a finished room waiting for the crossfade takes precedence over starting a new design. A settled target can replace a stale design.

### Current build at 128 samples

In addition to the worker changes, the damping filters and onset correction process independent channels in groups of eight. Each filter keeps its original operation order and precision over time. In the 64-line feedback network, the shortest delay is longer than 64 samples. That makes a full 64-sample block of old delay values available for the Hadamard transform before writing any new feedback. The per-line damping still runs in time order. Partial blocks use the single-sample implementation. The processor test compares both paths at 8, 48 and 96 kHz on 36, 64 and 49 channels respectively.

In the [paired test](order7-paired.csv) marked `optimized`, the VST3 just before the multithreading work and the current two-worker VST3 ran on the same thread, alternating which one processed a block first. The mean call fell from **0.769 to 0.122 ms** across seven fixed rooms with moving gains. All 88,080,384 output samples matched byte for byte. This test holds the room constant within each pass. The asynchronous room builder can choose different intermediate rooms while the controls move.

#### Timed automation

The [timing records](order7-multithreading.csv) marked `optimized` use the [paced VST3 host](../Tests/HostRecall/README.md#seventh-order-automation-and-null-test) at 48 kHz on an M1 Pro. The native arm64 Release VST3 had 64 active channels and a closed editor. A 128-sample callback has 2.667 ms. The host requested realtime scheduling. Set H ran in table order, set I in reverse. Each condition ran for six seconds per build in each set, with 125 warm-up blocks discarded. There are 4,250 measured blocks per condition and build.

`before` is the optimized serial build from the preceding section, immediately before adding multithreading. `serial`, `early` and `both` use the current code with zero, one and two audio workers. Both parallel builds also split filter design across two threads. The four automation conditions cover T60 steps, room steps, combined steps and a sweep of every control. The first table pools those 17,000 callbacks per build. Process CPU time sums work across threads, including the host. Highest p99 is the largest individual 99th percentile. Late finishes include blocks that were already late at plug-in entry. The next table breaks down mean times by condition.

| Build | Mean call | Process CPU per block | Highest p99 | Longest call | Above 2.667 ms | Late finish | Late at entry |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Before | 0.912 ms | 1.657 ms | 2.502 ms | 3.532 ms | 13 | 17 | 0 |
| Optimized serial | 0.723 ms | 1.461 ms | 2.152 ms | 2.992 ms | 1 | 1 | 0 |
| One worker | 0.257 ms | 1.509 ms | 0.973 ms | 1.457 ms | 0 | 0 | 0 |
| Two workers | 0.139 ms | 1.608 ms | 0.475 ms | 2.061 ms | 0 | 0 | 0 |

Mean audio-thread time fell by **84.7%** from the previous build. Relative to the optimized serial build, the two-worker version used **80.7% less callback time** and **10.1% more process CPU time per block**. The second worker reduced mean call time by 45.8% relative to the first worker alone. Both parallel versions stayed within budget across all seven tests in this series. The shorter calls give the host more time to process other effects on this signal path. They do not imply a comparable reduction in total CPU use.

| Condition | Before | Optimized serial | One worker | Two workers |
| --- | ---: | ---: | ---: | ---: |
| Fixed room | 1.072 ms | 0.911 ms | 0.157 ms | 0.157 ms |
| T60 steps | 1.166 ms | 0.801 ms | 0.197 ms | 0.145 ms |
| Room steps | 0.779 ms | 0.640 ms | 0.207 ms | 0.107 ms |
| Combined changes | 0.862 ms | 0.733 ms | 0.303 ms | 0.138 ms |
| All controls every block | 0.842 ms | 0.718 ms | 0.322 ms | 0.168 ms |

The dry-path checks below measure whether the room is keeping up. One alternates room sizes 1460 and 1760 every 250 ms, changing decay and HF ratio at the same time. It checks the dominant delay at each interval’s end. A room stuck on one value could still match every second target. The next column therefore requires both a match and an actual change. A separate sweep holds room size 1800 for the final second. The expected peak position modulo 128 is 48. The last column counts overruns across all seven conditions, including both dry-path checks and the fixed room.

| Build | Matched at 250 ms | Changed to target | Final offsets | All seven tests over budget |
| --- | ---: | ---: | --- | ---: |
| Before | 24/44 | 8/44 | 48, 48 | 15/29,750 |
| Optimized serial | 22/44 | 6/44 | 48, 48 | 6/29,750 |
| One worker | 44/44 | 44/44 | 48, 48 | 0/29,750 |
| Two workers | 44/44 | 44/44 | 48, 48 | 0/29,750 |

#### Device timing

The [Core Audio probe](../Tests/HostRecall/README.md#core-audio-callback-test) ran the same four VST3s on a real HAL output callback at 48 kHz and 128 samples. The plug-in processed the 64-channel signal internally. The host wrote silence to BlackHole 2ch and read no device input. The [device records](order7-coreaudio.csv) marked `optimized` report the elapsed plug-in call, the full host callback and the calling thread’s CPU time separately. The table shows elapsed plug-in time. A clock jump is an unexpected step in the sample timestamp. A long call and a clock jump may describe the same incident.

Each build had a 30-second pass per condition. The sweep reversed the build order. The two-worker version then ran another 90 seconds per condition. Each row excludes a one-second warm-up.

| Test | Build | Automation | Blocks | Mean | p99 | Worst | Above 2.667 ms | Clock jumps |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 30 s | Before | Combined | 11,250 | 0.831 ms | 1.412 ms | 1.656 ms | 0 | 0 |
| 30 s | Optimized serial | Combined | 11,250 | 0.717 ms | 1.263 ms | 1.864 ms | 0 | 0 |
| 30 s | Early only | Combined | 11,250 | 0.255 ms | 0.395 ms | 0.592 ms | 0 | 0 |
| 30 s | Both | Combined | 11,250 | 0.134 ms | 0.229 ms | 0.423 ms | 0 | 0 |
| 30 s | Both | All controls | 11,250 | 0.170 ms | 0.228 ms | 0.440 ms | 0 | 0 |
| 30 s | Early only | All controls | 11,250 | 0.304 ms | 0.382 ms | 1.705 ms | 0 | 0 |
| 30 s | Optimized serial | All controls | 11,250 | 0.716 ms | 1.184 ms | 1.388 ms | 0 | 0 |
| 30 s | Before | All controls | 11,250 | 0.840 ms | 1.325 ms | 1.574 ms | 0 | 0 |
| 90 s | Both | Combined | 33,750 | 0.140 ms | 0.228 ms | 0.936 ms | 0 | 0 |
| 90 s | Both | All controls | 33,750 | 0.174 ms | 0.230 ms | 1.204 ms | 0 | 0 |

In the equal-length 30-second passes, mean call time across the two conditions fell from **0.836 to 0.152 ms** with both workers. All four builds met the deadline in those passes. The two-worker version had **zero overruns and zero clock jumps in 90,000 blocks** across its four passes. Its longest call was 1.204 ms. The longest test callback, including input, control delivery and output checks, was 1.215 ms. All measured blocks contained finite, non-silent plug-in audio. The host verified the return to BlackHole’s previous buffer size after each test.

These are four minutes of measured audio on a virtual device. The host ran one plug-in with the editor closed, without a decoder or DAW project. System load varied and was lower in several of these runs than in the earlier tests below. The earlier versions had intermittent stalls. These results establish headroom on this machine in the tested conditions. They cannot guarantee uninterrupted playback on a physical interface in a full session.

#### Which changes helped?

The [paired comparisons](order7-paired.csv) used the same deterministic noise, changes to four gain controls, then silence to exercise the tail. Each row is a separate run. The two instances in a run alternate which processes first on the same thread. Load can vary between rows. The percentages cannot be added.

| Phase | Before | After | Mean before | Mean after | Reduction |
| --- | --- | --- | ---: | ---: | ---: |
| `workers` | Previous serial | Two workers | 0.758 ms | 0.191 ms | 74.8% |
| `filters` | Two workers | Add grouped filters | 0.214 ms | 0.148 ms | 30.9% |
| `feedback` | Two workers with grouped filters | Also process feedback in blocks | 0.187 ms | 0.143 ms | 23.6% |
| `both_changes` | Two workers | Add both filter and feedback changes | 0.245 ms | 0.156 ms | 36.3% |
| `optimized` | Previous serial | Current two-worker build | 0.769 ms | 0.122 ms | 84.1% |

Each comparison checked 88,080,384 finite samples across seven independent room sizes and found zero differences. The [separate captures](../Tests/HostRecall/README.md#seventh-order-automation-and-null-test) also matched the original serial build for 36,700,160 Float32 samples with fixed rooms and 5,242,880 samples with timed 1637 → 1460 → 1637 room changes. The host paused for four seconds after processing each parameter change to synchronize the start of the transition on the next callback. These pauses are in the test driver only. A 900 ms pause had been too short during some preliminary runs.

The macOS convolution test checks the serial and parallel paths side by side. It holds a worker across multiple history wraps and a reset, publishes a result after partial audio-thread work, skips committed rows, varies the buffer size and tears down a bank with a job still outstanding. Separate instrumented builds of this test passed 23 runs with ThreadSanitizer and a run with AddressSanitizer and UndefinedBehaviorSanitizer. These checks cover the convolution code in the test executable. A separate local harness ran the final feedback and reverb code under the same sanitizers. Serial output and parallel metered output matched for 13,479,488 samples with variable callback sizes, resets and silence. The JUCE objects linked into those sanitizer tests were ordinary Release objects.

### Earlier multithreading tests

The CSVs keep the earlier runs for comparison. These versions predate the grouped filters and the block feedback pass. The [paced test](order7-multithreading.csv) fields `mean`, `maximum`, `p99`, `process_cpu_mean` and the other timings are in microseconds. The one-minute system load average at suite start includes other processes. It cannot identify the cause of an outlier.

- **Pilot**. In the trial, an early prototype (`eager`) kept designing rooms while a finished room was still waiting. Deferring the next design reduced process CPU time per block during a sweep from 3.988 to 2.741 ms. The start of the fixed-room serial run in A overlapped the tail of a sanitizer check. The main measurement sets ran separately from compilation and other AmbVerb tests.
- **First version**. In sets B, C and D there were zero over-budget calls in 43,500 automated calls with two workers, against 37 with the serial reference. Two of 10,875 fixed-room calls were over budget. In two 90-second tests, 30 of 67,250 calls took longer than a block and 82 finished late. Subsequently, late workers could skip rows already mixed by the audio thread, and the audio thread could recheck worker progress between input transforms.
- **Workers**. In sets E, F and G, each build ran first, second and third once. Ten seconds per condition per set gave 43,500 automated callbacks per build. Their means with zero, one and two workers were 0.889, 0.397 and 0.276 ms. There were 23, zero and zero calls over budget respectively. Total process CPU time per block rose 8.7% between the serial and two-worker builds. In the separate dry-path test, twelve two-worker calls took longer than one block. The longest took 19.687 ms. Of 42 late finishes, 36 were already late on entry. Two more 90-second two-worker tests had one overrun in 67,250 calls, peaking at 4.063 ms.
- **Early Core Audio tests**. In the [short device runs](order7-coreaudio.csv), there were ten, three and five calls over budget in 22,500 per build, respectively. The two-worker version had five clock jumps and a maximum call of 31.365 ms during combined changes. The two extended 120-second runs of the same version had zero overruns or jumps in 90,000 calls across both conditions. The extended serial recheck had twelve calls above budget in 11,250, two of which also exceeded the budget on the calling thread’s CPU clock. Two controls without a plug-in had no jumps in 33,750 calls. Conditions varied enough to warrant multiple runs.
