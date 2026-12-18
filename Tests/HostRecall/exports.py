#!/usr/bin/env python3
"""Check the macOS export surface without opening or installing either plug-in.

Usage from the repo root: python3 Tests/HostRecall/exports.py Build [Build-HOA Build-Stereo]
"""
from pathlib import Path
import argparse
import plistlib
import subprocess


def check(bundle):
    info = plistlib.loads((bundle / 'Contents/Info.plist').read_bytes())
    binary = bundle / 'Contents/MacOS' / info['CFBundleExecutable']
    if bundle.suffix == '.vst3':
        expected = {'_GetPluginFactory', '_bundleEntry', '_bundleExit'}
    elif bundle.suffix == '.component':
        component, = info['AudioComponents']
        expected = {'_' + component['factoryFunction'], '_JuceAUFactory'}
    else:
        raise ValueError(f'Unsupported bundle {bundle.name}')
    # Inspect the host architecture of this build. Do not mix slices of a universal binary.
    output = subprocess.check_output(['/usr/bin/nm', '-gUj', str(binary)], text=True)
    symbols = {line.strip() for line in output.splitlines() if line.strip()}
    if expected != symbols:
        raise ValueError(f'{bundle.name}: {len(symbols)} exports, expected {len(expected)}. '
                         f'Missing {sorted(expected - symbols)}. '
                         f'Unexpected examples {sorted(symbols - expected)[:4]}')
    print(bundle.name, ' '.join(sorted(expected)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('builds', type=Path, nargs='+')
    options = parser.parse_args()
    for build in options.builds:
        release = build / 'AmbVerb_artefacts' / 'Release'
        for folder, ext in (('VST3', '.vst3'), ('AU', '.component')):
            matches = sorted((release / folder).glob('*' + ext))
            if len(matches) != 1:
                raise ValueError(f'Expected one {ext} under {release / folder}. Use a clean build directory.')
            check(matches[0])


if __name__ == '__main__':
    main()
