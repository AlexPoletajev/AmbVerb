"""Verify VST3 parameter recall in separate processes on macOS, with local builds."""

import argparse
import hashlib
import json
from pathlib import Path
import plistlib
import re
import subprocess
import tempfile

import numpy as np


PARAMETERS = [
    "Early Reflections Volume", "Late Reverb Volume", "ER/LR Volume",
    "Distance", "Room Size", "T60 (0 Hz)", "T60 Ratio",
]
EXPECTED = np.array([0.83, 0.61, 0.93, 0.42, 0.37, 0.2, 0.4])
DEFAULT_CHANNELS = {"public": 16, "native": 16, "hoa": 64, "stereo": 2}


def require(ok, message):
    if not ok:
        raise ValueError(message)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def identity(plugin):
    root = plugin / "Contents"
    props = plistlib.loads((root / "Info.plist").read_bytes())
    # The JUCE module description permits trailing commas.
    module = (root / "Resources/moduleinfo.json").read_text()
    classes = re.findall(r'"CID"\s*:\s*"([0-9A-F]{32})"\s*,\s*"Category"\s*:\s*"Audio Module Class"', module)
    require(len(classes) == 1, f"Expected one audio module in {plugin}")
    name = props["CFBundleExecutable"]
    return {
        "bundle": props["CFBundleIdentifier"],
        "name": name,
        "vst_class": classes[0],
        "binary_sha256": digest(root / "MacOS" / name),
    }


def run(host, plugin, variant, order, mode, state):
    wave = state.parent / f"{mode}.f32"
    command = [host, mode, plugin, str(-1 if variant == "public" else order), state, wave]
    process = subprocess.run(command, check=True, stdout=subprocess.PIPE, text=True, timeout=60)
    info = json.loads(process.stdout)
    expected_channels = 2 if order == 0 else (order + 1) ** 2
    require(info["initial"] == DEFAULT_CHANNELS[variant], f"Wrong default for {variant}")
    require(info["bus"] == expected_channels, f"Wrong bus for {variant}, order {order}")
    audio = np.fromfile(wave, dtype="<f4").reshape((64, info["bus"], 512))
    require(np.isfinite(audio).all(), "Non-finite samples")
    require(np.max(np.abs(np.array(info["values"]) - EXPECTED)) < 1e-6,
            f"Wrong parameter values for {variant}, order {order}")
    require(np.all(np.max(np.abs(audio[10:]), axis=(0, 2)) > 1e-10),
            f"Missing tail in {variant}, order {order}")
    info["audio_sha256"] = digest(wave)
    return info, audio


def trial(host, plugins, src, dest, order):
    with tempfile.TemporaryDirectory(prefix="ambverb-recall-") as directory:
        state = Path(directory) / "test.state"
        before, x = run(host, plugins[src], src, order, "save", state)
        state_hash = digest(state)
        after, y = run(host, plugins[dest], dest, order, "restore", state)
        require(state_hash == digest(state), "Saved state changed during restore")
        require(before["bytes"] == after["bytes"] == state.stat().st_size, "State size changed")

    delta = np.subtract(y, x, dtype=np.float64)
    peak = float(np.max(np.abs(delta)))
    relative = float(np.linalg.norm(delta.ravel()) / np.linalg.norm(x.astype("float64").ravel()))
    pmax = float(np.max(np.abs(np.array(after["values"]) - before["values"])))
    require(peak < 1e-6 and relative < 1e-5 and pmax < 1e-6,
            f"Failed {src} to {dest} at order {order}, errors {peak}, {relative}, {pmax}")
    return {
        "save": src,
        "restore": dest,
        "layout": order or "stereo",
        "channels": before["bus"],
        "input": before,
        "output": after,
        "state_sha256": state_hash,
        "parameter_delta": pmax,
        "same_float32": before["audio_sha256"] == after["audio_sha256"],
        "max_abs": peak,
        "relative_l2": relative,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host", type=Path, help="Local HostRecall executable")
    for key in DEFAULT_CHANNELS:
        parser.add_argument(key, type=Path, help=f"Local {key} VST3 bundle")
    args = parser.parse_args()
    host = args.host.resolve(strict=True)
    plugins = {key: getattr(args, key).resolve(strict=True) for key in DEFAULT_CHANNELS}
    metadata = {k: identity(plugin) for k, plugin in plugins.items()}
    for key in ("vst_class", "name", "bundle"):
        require(metadata["native"][key] == metadata["public"][key], f"Changed native {key}")
        labels = {metadata[k][key] for k in ("native", "hoa", "stereo")}
        require(len(labels) == 3, f"Conflicting {key} values")

    records = [
        trial(host, plugins, variant, variant, order)
        for variant in ("native", "hoa") for order in range(1, 8)
    ]
    records.append(trial(host, plugins, "stereo", "stereo", 0))
    records.append(trial(host, plugins, "public", "native", 3))
    settings = {
        "rate": 48000, "block": 512, "blocks": 64,
        "parameters": PARAMETERS, "normalized": EXPECTED.tolist(),
        "test_signal": "impulse on each channel at sample 7*c, amplitude 0.2*(-1)^c/(1+c)",
    }
    result = {"metadata": metadata, "settings": settings, "records": records}
    print(json.dumps(result, indent=2, allow_nan=False))


if __name__ == "__main__":
    main()
