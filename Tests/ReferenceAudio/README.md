# Audio regression references

These four 16-channel, 32-bit floating-point WAVs were captured from the
stabilised Accelerate/vDSP implementation on macOS. Their manifest defines
the third-order reference cases and tolerances. The native regression test
explicitly selects order 3 regardless of the initial bus configured at build
time. Higher orders are covered by separate processor and VST3 tests.

Inspect the comparison report and mismatching renders under
`Build/AudioRegression/current/` before changing the baseline. Only replace
the references for an intentional audible or mathematical change.

To deliberately regenerate the WAVs and manifest on macOS, use a native build.

```sh
cmake --build Build --config Release --target AmbVerbCaptureAudioReference
```
