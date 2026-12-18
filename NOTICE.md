# AmbVerb · source and credits

**Alexander Poletajev** wrote AmbVerb. The project originated in his 2017 master’s thesis in Audio Communication at Technische Universität Berlin.

The licence for the AmbVerb implementation, its own build configuration, tests and example programs in this tree is the **GNU Affero General Public License, version 3 only** (`AGPL-3.0-only`). See [LICENSE](LICENSE). The software comes without warranty. This covers the project's own code in `AmbVerb/Source`, `Tests`, the build files, and the listening page code. Any existing third-party notices continue to apply.

## Dependencies and research materials

- [JUCE 8.0.15](https://github.com/juce-framework/JUCE/blob/8.0.15/LICENSE.md) is fetched separately. This source build uses its AGPLv3 option. JUCE and its bundled components retain their own copyright and notices.
- The [thesis, page 43](Master%20Thesis.pdf#page=44) describes calculating the rotations in MATLAB with Archontis Politis’s [Spherical-Harmonic-Transform](https://github.com/polarch/Spherical-Harmonic-Transform) library ([BSD-3-Clause](https://github.com/polarch/Spherical-Harmonic-Transform/blob/master/LICENSE)). The current CMake build embeds four numerical tables from [RotationMatrices](AmbVerb/RotationMatrices). It uses neither MATLAB nor that library's source at runtime.
- The [regression WAVs](Tests/ReferenceAudio/README.md) are measured test fixtures. The [listening programs](Tests/HostRecall/README.md#render-the-listening-examples) synthesise their own input and use the plug-in for the processed passages.
- The thesis, illustrations, recordings, historical archives, externally generated code and third-party packages are separate from the source-code grant. This notice does not relicense other people's work.
