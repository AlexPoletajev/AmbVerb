[![AmbVerb · Ambisonic reverb, 1st–7th order, 4–64 channels. Open the nine-second distance demo.](docs/ambverb-cover.jpg)](https://alexpoletajev.github.io/AmbVerb/#distance)

**[Listen for nine seconds](https://alexpoletajev.github.io/AmbVerb/#distance)** · [Inside the plug-in](#inside-the-plug-in) · [Routing](#routing) · [Build](#build) · [Master’s thesis](Master%20Thesis.pdf)

**Can you hear a sound move away when the room stays the same?** Listen to the attack of the first note. At **3 and 6 seconds** the phrase repeats, each time with 12 dB less direct sound. The reflections and the tail stay the same.

I built **AmbVerb** for my [master’s thesis at TU Berlin](Master%20Thesis.pdf) in 2017. What began as a Pure Data external and an early plug-in now runs in C++ and JUCE, with support for Ambisonics from first to seventh order.

![AmbVerb in the Studio preset. The room diagram traces the first reflections, the graph shows decay over time and the meters show all 64 output channels.](docs/AmbVerb.png)

## Inside the plug-in

[**Solo the three paths**](https://alexpoletajev.github.io/AmbVerb/#paths) in the listening room. Each plays for seven seconds. At 21 seconds you hear them together. Switch off level matching to hear the original balance.

| What you hear | How it works |
| --- | --- |
| [**Direct sound**](AmbVerb/Source/PluginProcessor.cpp) | The Distance control changes the level of the first arrival. At 48 kHz the Studio preset delays it by 50 ms. |
| [**Early reflections**](AmbVerb/Source/EarlyReflections.cpp) | Three frequency-dependent rotations spread the first reflections across the sound field. [Change the room size](https://alexpoletajev.github.io/AmbVerb/Reflexionen.html) to see how the arrivals shift. |
| [**Late reverb**](AmbVerb/Source/FeedbackDelayNetwork.cpp) | A feedback delay network sustains the tail. Set the decay time and choose how quickly the high frequencies fade. |

In the editor, click **Trace** to follow a slowed-down impulse through the room. Drag the circle on the decay plot to change the low-frequency decay time, or the diamond to change the high-frequency ratio.

[Hear a 64-channel field in stereo](https://alexpoletajev.github.io/AmbVerb/#field) · [Compare the stereo insert](https://alexpoletajev.github.io/AmbVerb/#insert) · [Explore the editor](docs/guide.md#working-with-the-editor)

## Routing

**Ambisonics** · Use matching AmbiX buses (ACN/SN3D) on input and output. AmbVerb starts at third order and follows the host from **4 to 64 channels**. Place your speaker or headphone decoder after the plug-in. For higher orders, start with VST3. Some Audio Unit hosts expose fewer layouts.

[**Spatial Stereo**](docs/guide.md#spatial-stereo) · Place two sources and aim two virtual microphones in the **Scene** view. Drag a source ring to change its radius. The plug-in keeps a stereo bus on both sides and renders a seventh-order field internally.

**Stereo** · Use the separate stereo build on a two-channel track. It folds the result back to stereo without binaural processing. On a send, select **Wet only** to avoid a second copy of the delayed direct sound.

[Orders, channel counts and host support](docs/guide.md#routing) · [Signal path and timing](docs/guide.md#signal-path-and-timing)

## Build

Start in the repository root with Git, CMake 3.22+ and a C++17 compiler. The first run downloads JUCE 8.0.15 and verifies the archive.

```sh
cmake -S . -B Build -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release
cmake --build Build --config Release --parallel 3
ctest --test-dir Build -C Release --output-on-failure
```

Find the products in `Build/AmbVerb_artefacts/Release/`. All three platforms build VST3 and Standalone. macOS also builds AU and Linux builds LV2. On headless Linux, prefix the test command with `xvfb-run -a`.

[Build the stereo or seventh-order variant](docs/guide.md#build) · [Linux dependencies](.github/workflows/cross-platform-build.yml) · [Render the demos](Tests/HostRecall/README.md#render-the-listening-examples)

## Verification

**Does the room sound the same after a restart?** I saved the settings, closed the VST3 host and rendered the same impulses in a fresh process. All 15 same-build comparisons produced identical Float32 audio. [Repeat the test](Tests/HostRecall/README.md) or [see the Ableton Live results](docs/verification.md#ableton-live-11-suite).

### DSP benchmark

At 48 kHz, the whole audio chain has 2.67 ms to finish a 128-sample block. The [timing tests](docs/verification.md#time-budget) show why it matters whether the room stays still or changes during playback. Try the order, automation and decoder you plan to use in your own session.

[Results by order](docs/guide.md#dsp-benchmark) · [Test procedure](docs/guide.md#verification)

---

**Alexander Poletajev** · [Original thesis in German](Master%20Thesis.pdf) · [AGPL-3.0-only](LICENSE) for AmbVerb source · [Credits and licence scope](NOTICE.md)
