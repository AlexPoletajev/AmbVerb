# Will the room still sound the same after a restart?

The [host](recall.cpp) saves the state of a real AmbVerb VST3 instance and exits. A new process opens the same build, configures the same bus, restores the seven parameters and sends the same impulse through each input. A final trial restores a state from the [fixed third-order build](https://github.com/AlexPoletajev/AmbVerb/tree/aa5040c5ce380c32c624a5b5030e6e1deeb7a660) into the new default build.

The [driver](recall.py) checks plug-in identity first. The default build keeps its original VST3 class ID. The separate HOA and stereo builds need their own class IDs, bundle IDs and names. A host cannot be expected to distinguish variants with the same identity.

## Run on macOS

Use the three [build recipes](../../README.md#build) and a separately built copy of the earlier VST3. Use trusted local files. The check opens each bundle directly and never scans your installed plug-ins or opens a session.

The commands assume the repository root, Ninja, CMake 3.22 or newer, a C++17 compiler and Python 3 with NumPy. Set `JUCE_SOURCE` to the JUCE 8.0.15 source directory used for the plug-ins and `EARLIER` to the absolute path of the original third-order `AmbVerb.vst3` bundle.

```sh
cmake -G Ninja -S Tests/HostRecall -B Build-Recall \
  -DCMAKE_BUILD_TYPE=Release -DJUCE_SOURCE="$JUCE_SOURCE"
cmake --build Build-Recall --target HostRecall --parallel 3
python3 Tests/HostRecall/recall.py \
  Build-Recall/HostRecall_artefacts/Release/HostRecall \
  "$EARLIER" \
  "Build/AmbVerb_artefacts/Release/VST3/AmbVerb.vst3" \
  "Build-HOA/AmbVerb_artefacts/Release/VST3/AmbVerb HOA.vst3" \
  "Build-Stereo/AmbVerb_artefacts/Release/VST3/AmbVerb Stereo.vst3"
```

A successful run prints JSON for 16 trials. Each trial uses its own temporary directory. The test removes the raw audio and preset data after each comparison. The report retains hashes, normalised settings and numerical differences.

| Save → restore | Host layout | Checks |
| --- | --- | ---: |
| Standard → standard | First to seventh order | 7 |
| HOA → HOA | First to seventh order | 7 |
| Stereo → stereo | Two channels | 1 |
| Earlier → standard | Third order | 1 |

## Interpret the results

Each response contains 32,768 samples per channel at 48 kHz, in blocks of 512. Channel `c` receives an impulse at sample `7 × c` with alternating polarity and amplitude `0.2 / (1 + c)`. The driver checks for finite audio and a tail on every channel after the first ten blocks. The limits are an absolute difference below 0.000001 for both parameters and samples, and a relative L2 error below 0.00001 for the audio. The report also records exact Float32 equality.

In a local Apple Silicon run, the 15 comparisons within current builds gave byte-identical audio. For the earlier build restored in the new standard version, the largest sample difference was 2.46 × 10⁻⁹. These results cover a single set of parameters, one sample rate, one block size and a newly started response. The host chooses the bus independently each time. The [Live 11 check](../../docs/verification.md#ableton-live-11-suite) covers stereo separately. Saved automation, uninterrupted tails and host delay compensation need their own tests.

## Render the listening examples

The two programs use local VST3 instances. They create synthetic inputs and render to scratch files with no sound card or sequencer. Use the same host build directory as above, Python 3, NumPy and FFmpeg with `libmp3lame`. From the repository root, choose a new output directory. The script refuses an existing one.

```sh
cmake --build Build-Recall --target ListenHOA ListenStereo --parallel 3
python3 Tests/HostRecall/listen.py \
  Build-Recall/ListenHOA_artefacts/Release/ListenHOA \
  Build-Recall/ListenStereo_artefacts/Release/ListenStereo \
  "Build-HOA/AmbVerb_artefacts/Release/VST3/AmbVerb HOA.vst3" \
  "Build-Stereo/AmbVerb_artefacts/Release/VST3/AmbVerb Stereo.vst3" \
  Build-Listening
```

[ListenHOA.cpp](ListenHOA.cpp) encodes each note at a different azimuth and elevation, verifies the ACN axes and checks the energy of each SN3D degree. The plug-in processes all 64 channels at 48 kHz. A pair of weighted directional microphones renders the field to stereo. Dry playback uses the same direct gain (−4 dB) and delay (3,850 samples) as the processed passage. The second passage includes the tail.

[ListenStereo.cpp](ListenStereo.cpp) renders a different phrase through the stereo plug-in. The dry comparison uses the default room's 2,400-sample delay. For the distance test the tail in the three raw renders is checked for agreement after sample 60,000. [listen.py](listen.py) applies a single gain per assembled example and checks the MP3 decodes for clipping and duration. It also writes degree levels for the listening page, measured in 50 ms windows of the uncompressed field. The short previews are listening aids. For numerical regression use the WAV fixtures.

## Listen to the three paths separately

The host also renders that seventh-order passage with the other two paths muted in turn. It adds the three independent 64-channel fields in double precision and checks all 21,504,000 samples against the combined field before encoding. The maximum absolute error must stay below 0.000001. A separate comparison checks the direct path against the input after the expected delay and attenuation.

[Original balance](../../docs/paths.mp3) and [listening balance](../../docs/paths-matched.mp3) both play direct, early, late and combined, in that order. The latter brings the isolated paths towards the RMS level of the full mix, with a ceiling at the original peak. The extra gain for early reflections is 31.3 dB and for late reverb 10.7 dB. Direct and combined playback keep their levels. The waveforms in [the listening page](../../docs/index.html#paths) use stereo peaks in 25 ms windows before MP3 encoding. Use the original balance to judge proportions.

## Additional macOS checks

```sh
python3 Tests/HostRecall/exports.py Build Build-HOA Build-Stereo
bash Tests/HostRecall/au.sh
cmake --build Build-Recall --target RoomEdits --parallel 3
Build-Recall/RoomEdits_artefacts/Release/RoomEdits \
  "Build-HOA/AmbVerb_artefacts/Release/VST3/AmbVerb HOA.vst3"
```

[exports.py](exports.py) compares the exported symbols with the format entry points on macOS. A host and a plug-in can each link their own copy of JUCE. The plug-in must keep its internal symbols private. An earlier build passed the audio checks but aborted while the VST3 controller was creating a slider. The current [VST3 test](../Vst3HostMain.cpp) creates and destroys the editor twice before exercising the audio buses.

The [AU probe](AudioUnit.cpp) registers one component inside its own process. It reports advertised layouts, explicitly requests each layout, checks the direct impulse and looks for a finite ringing tail on every channel. It makes no system installation. The [room-edit probe](RoomEdits.cpp) measures paced calls and can take several minutes if repeated. See [measurements and limitations](../../docs/verification.md#time-budget).

## Seventh-order automation and null test

Build `RoomEdits` as above. Set `BEFORE` and `AFTER` to the absolute paths of the two native VST3 bundles and use the same host executable for both.

```sh
probe=Build-Recall/RoomEdits_artefacts/Release/RoomEdits
"$probe" "$BEFORE" 15 --rt
"$probe" "$AFTER" 15 --rt
"$probe" "$BEFORE" --capture Build-Recall/before.f32
"$probe" "$AFTER" --capture Build-Recall/after.f32
cmp Build-Recall/before.f32 Build-Recall/after.f32
"$probe" "$BEFORE" --transitions Build-Recall/abefore.f32
"$probe" "$AFTER" --transitions Build-Recall/aafter.f32
cmp Build-Recall/abefore.f32 Build-Recall/aafter.f32
```

A duration in seconds selects 48 kHz, 128 frames and 64 active inputs. Each case runs for that duration and omits the first third of a second. With `--rt`, the test starts a JUCE realtime thread on macOS and waits for each absolute Mach timer deadline. Failure to acquire the requested scheduling policy fails the test. For a longer test of one condition, put its name after the flag, such as `90 --rt sweep`. Omit the flag for ordinary scheduling. Neither mode opens an audio device.

- **static** holds Room Size at 1637 samples.
- **decay** and **room** change T60 or spacing respectively every half second.
- **combined** moves all four mix parameters every block and changes size, T60 and HF ratio every 250 ms, crossing the FFT partition boundary.
- **sweep** sends all seven parameters every block. The independent room worker can combine many events into one design.
- **tracking** isolates the direct path. A periodic impulse reveals motion through the dominant delay modulo 128. The probe counts distinct offsets during motion and holds 1800 samples for the last second. The expected final offset is 48. Several rooms can share an offset.
- **steps** uses the direct path with the same 250 ms room, decay and ratio changes as **combined**. The expected impulse offsets for 1460 and 1760 samples are 94 and 76. From the second change onward it checks the last block of each interval. It reports both the number matching the requested offset and how often that offset changed from the previous observation. A room stuck on one target could otherwise match every other request.

Durations are in microseconds. `over_budget` counts calls whose elapsed time exceeded one block. `cpu_over_budget` measures the calling thread only. `finish_late` counts completions after the scheduled end of the block, including wake-up delays, input copies and control delivery. `start_after_deadline` counts the subset already late before calling the plug-in, including any backlog from earlier blocks. `mean` is the elapsed mean of the calls. `process_cpu_mean` divides the change in the process CPU clock over the measured interval by the number of blocks. It includes all plug-in threads, the host and the test checks. It is an estimate of total work per block, even when some work overlaps. Concurrent system activity can affect these measurements.

Capture is a separate check. By default it runs as fast as possible. Append `--paced` after the output path to give the workers one normal block interval between calls, as in `--capture Build-Recall/paced.f32 --paced`. The host keeps the default realtime processing mode so the optional workers can run. It uses seven fixed sizes including 1499 and 1500, deterministic noise followed by silence, changing gains and 640 blocks per room. It writes 140 MiB of Float32 data per build to a new file. Rooms are independently prepared because asynchronous structural transitions depend on wall-clock timing.

The separate 20 MiB transition capture switches from 1637 to 1460 samples and back at blocks 128 and 320. A 900 ms pause after each delivery gives both builds time to prepare the room before the next callback. The pauses sit outside audio processing. To give both builds more time, pass a duration in milliseconds after each output path, for example `--transitions Build-Recall/abefore.f32 4000`. If the machine cannot finish a design in that time the crossfades may begin at different block indices. This comparison checks the signal when transitions align. It cannot certify identical timing during free-running automation.

### Paired same-thread comparison

To compare the two VST3s on identical input without writing audio files, build the optional [PairedRooms](PairedRooms.cpp) target in the same host project. Use the absolute paths of the two bundles.

```sh
cmake --build Build-Recall --config Release --target PairedRooms --parallel 3
Build-Recall/PairedRooms_artefacts/Release/PairedRooms "$BEFORE" "$AFTER"
```

At 48 kHz with 128 samples, the host prepares each of seven room sizes independently. It sends identical 64-channel noise and gain moves to both instances, alternating which instance goes first on the same thread. It compares all 1,536 blocks in each room byte for byte and fails on non-finite output. The first 256 blocks warm up the filters, the middle 1,024 provide the timing means and the last 256 contain silence at the input to exercise the tail. Only the calls to the plug-ins are timed. Both instances share one pacing interval and use ordinary scheduling. Use the single-instance `RoomEdits` tests above for deadline measurements.

### Core Audio callback test

The optional macOS [CoreAudioClock](CoreAudioClock.cpp) host runs the native 64-channel VST3 from a Core Audio output callback. It needs an existing, idle **BlackHole 2ch** virtual device at 48 kHz with 128 or 512 frames. It refuses the default input, default output and system output. The explicit `--blackhole-128` flag allows a temporary buffer request on that device. The host checks the frame count at every call and restores and verifies the previous buffer setting at shutdown. It leaves device selection and sample rate alone. The test audio unit runs in output-only mode. The virtual output receives zeros, with the VST3 signal generated and checked internally.

```sh
cmake --build Build-Recall --config Release --target CoreAudioClock --parallel 3
clock_probe=Build-Recall/CoreAudioClock_artefacts/Release/CoreAudioClock
"$clock_probe" - 30 control --blackhole-128
"$clock_probe" "$AFTER" 30 combined --blackhole-128
"$clock_probe" "$AFTER" 30 sweep --blackhole-128
```

The duration in seconds follows a one-second warm-up. `combined` and `sweep` use the same seven control moves as the paced test above. The `control` run just copies and checks the signal without loading a VST3. The CSV row for `plugin` times the VST3 call. The `thread_cpu` row measures the CPU time spent by the calling thread during that call. The `total` row also includes clearing the output, generating input, sending controls and checking every channel for non-finite values. The rows for a given run describe the same callbacks. `discontinuities` counts changes in the Core Audio sample clock other than 128 frames. `delta_frames` sums those signed deviations. `missing_stamps` counts callbacks without a sample-time stamp and `active_blocks` counts non-silent VST3 results. A continuous virtual clock cannot establish audible performance with a physical interface, host mixer or decoder.
