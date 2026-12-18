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
