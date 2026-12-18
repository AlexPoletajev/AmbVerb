"""Render AmbVerb demonstrations from trusted local builds. Requires NumPy and FFmpeg with libmp3lame."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

import numpy as np


RATE = 48000


def phrase():
    rate = RATE
    count=600*512
    rng=np.random.default_rng(814)
    y=np.zeros((count,2))
    for onset,midi,level,pan in [(0.12,50,.72,-.16),(.44,62,.64,-.2),(.66,69,.42,.3),(1.05,76,.56,.14),(1.57,73,.37,-.15),(1.75,69,.42,.14),(2.09,57,.58,.21),(2.49,62,.50,-.36),(2.82,66,.43,-.19),(2.86,76,.42,.28),(3.36,69,.58,.04)]:
        f=440*2**((midi-69)/12)
        t=np.arange(36000)/rate
        note=sum(a*np.sin(2*np.pi*f*r*t)*np.exp(-t/tau) for a,r,tau in [(1,1,.119),(.3,2.003,.069),(.18,3.98,.042),(.21,5.43,.022),(.08,7.63,.023)])
        note+=rng.standard_normal(len(t))*np.exp(-t/.006)*.08
        note*=level*(1-np.exp(-t/.0013))*np.minimum(1,(.75-t)*25)
        k=round(onset*rate)
        y[k:k+len(t)]+=note[:,None]*np.sqrt([.5-.5*pan,.5+.5*pan])
    y*=.48/np.max(np.abs(y))
    return y.astype('<f4')


def read_scratch(path, channels, n):
    audio = np.fromfile(path, dtype='<f4').reshape(n, channels)
    if not np.isfinite(audio).all() or abs(audio).max() < 1.e-5:
        raise ValueError(f"Bad audio in {path.name}")
    return audio


def make_stereo(scratch, host, plugin):
    def run(x, d, tag):
        x.astype('<f4').tofile(scratch / 'input.raw')
        out = scratch / f'{tag}.raw'
        subprocess.run([host, plugin, 'input.raw', out.name, str(d)], check=True, cwd=scratch)
        return read_scratch(out, 2, len(x))

    x = phrase()
    y = run(x, .1, 'stereo')
    # Match the Studio direct path on a fresh instance. Apply one common output gain.
    dry = np.pad(x, ((2400, 0), (0, 0)))[:len(x)] * 10**(-4/20)
    pair = np.stack([dry, y])[:, :int(4.5*RATE)].copy()
    pair[:, -2400:] *= np.linspace(1., 0., 2400)[None, :, None]

    clip = x[:512*292].copy()
    clip[53000:57000] *= np.linspace(1., 0., 4000)[:, None]
    clip[57000:] = 0
    trio = np.stack([run(clip,d,f'distance-{i}') for i,d in enumerate((.1,.4,.7))])
    tail_delta = float(abs(trio[:, 60000:] - trio[:1, 60000:]).max())
    if tail_delta > 1e-6:
        raise ValueError("Distance affected the late tail")
    print("Maximum distance tail difference", tail_delta)
    trio = trio[:, :3*RATE].copy()
    trio[:, -4800:] *= np.linspace(1., 0., 4800)[None, :, None]
    return pair.reshape(-1,2), trio.reshape(-1,2)


def make_hoa(scratch, host, plugin):
    subprocess.run([host, plugin], check=True, cwd=scratch)
    dry = read_scratch(scratch/'dry.raw', 2, int(RATE*4.5))
    hall = read_scratch(scratch/'mix.raw', 2, 7*RATE)
    field = read_scratch(scratch/'hall.raw', 64, 7*RATE)
    source = read_scratch(scratch/'source.raw', 64, 7*RATE)
    if abs(field).max() >= 1 or not np.all(abs(field[4*RATE:5*RATE]).max(axis=0) > 1.e-7):
        raise ValueError("Check clipping and 64-channel output")
    # RMS across 50 ms windows for each degree, in dB relative to full scale.
    def levels(samples):
        table = []
        for n in range(8):
            part = samples[:, n*n:(n+1)**2].astype(float).reshape(140, -1)
            rms = np.sqrt(np.mean(part**2, axis=1))
            table.append(np.round(20*np.log10(np.maximum(rms,1.e-6)),1).tolist())
        return table
    ref = np.zeros_like(source)
    ref[3850:] = source[:-3850] * 10**(-4/20)
    data = {"windowMs":50, "sampleRate":RATE, "reference":[v[:90] for v in levels(ref)],
            "output":levels(field)}
    # Re-render muted paths with the plug-in, at unchanged gain. Check all samples
    # before monitoring or encoding, so stereo cancellation cannot hide an error.
    paths = []
    total = np.zeros_like(field, dtype=np.float64)
    for name in ('direct', 'early', 'late'):
        directory = scratch/name
        directory.mkdir()
        subprocess.run([host, plugin, name], check=True, cwd=directory)
        isolated = read_scratch(directory/'hall.raw', 64, 7*RATE)
        total += isolated
        paths.append(read_scratch(directory/'mix.raw', 2, 7*RATE))
        if name == 'direct' and np.max(np.abs(isolated-ref)) >= 1.e-6:
            raise ValueError("Unexpected direct gain or delay")
    error = np.max(np.abs(field-total))
    print("Maximum path sum error across", field.size, "samples:", float(error))
    if error >= 1.e-6:
        raise ValueError("Isolated outputs do not reconstruct the 64-channel render")
    paths.append(hall)
    # 280 peak windows of 25 ms per passage, both stereo channels, common reference.
    reference = np.max(np.abs(paths))
    data["pathPeaks"] = [np.rint(1000*np.max(np.abs(x).reshape(280,-1),axis=1)/reference)
                           .astype(int).tolist() for x in paths]
    # A quiet solo can be hard to hear. Supply a clearly marked second presentation
    # at near-equal broadband RMS without changing the level of the full mix.
    rms = np.sqrt(np.mean(np.asarray(paths,dtype=np.float64)**2, axis=(1,2)))
    gain_db = np.minimum(20*np.log10(rms[-1]/rms), 20*np.log10(reference/np.max(np.abs(paths),axis=(1,2))))
    gains = np.floor(10*gain_db+1.e-6)/10
    assert gains[-1] == 0 and np.all(np.isfinite(gains))
    data["soloTrimDb"] = gains.tolist()
    print("Solo monitor trims in dB", data["soloTrimDb"])
    matched = np.asarray(paths)*10.0**(gains[:,None,None]/20.0)
    return np.vstack([dry, hall]), data, np.vstack(paths), np.vstack(matched)


def mp3(path, audio):
    gain = (10**(-2/20))/np.max(np.abs(audio))
    buf = (audio*gain).astype('<f4').tobytes()
    subprocess.run(['ffmpeg','-nostdin','-v','error','-n','-f','f32le','-ar',str(RATE),
                    '-ac','2','-i','-','-map_metadata','-1','-c:a','libmp3lame','-b:a','256k',path],
                    input=buf,check=True)
    raw = subprocess.check_output(['ffmpeg','-nostdin','-v','error','-i',path,'-f','f32le','-'])
    decoded = np.frombuffer(raw,'<f4').reshape(audio.shape)
    if not np.isfinite(decoded).all() or abs(decoded).max() >= 1:
        raise ValueError(f"Bad MP3 decode for {path.name}")
    print(path.name, len(audio)/RATE, "seconds, decoded peak", float(abs(decoded).max()))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ["hoa_host", "stereo_host", "hoa_vst3", "stereo_vst3", "output"]:
        parser.add_argument(key, type=Path)
    p = parser.parse_args()
    p.output.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory() as tmp:
        base = Path(tmp)
        stereo, trio = make_stereo(base, p.stereo_host.resolve(strict=True), p.stereo_vst3.resolve(strict=True))
        native, table, layers, matched = make_hoa(base, p.hoa_host.resolve(strict=True), p.hoa_vst3.resolve(strict=True))
        for name, audio in [('ambverb',stereo), ('distance',trio), ('seventh-order',native), ('paths',layers), ('paths-matched',matched)]:
            mp3(p.output / f'{name}.mp3', audio)
        (p.output / 'levels.js').write_text('window.ambverbLevels=' +
            json.dumps(table, separators=(',',':'), allow_nan=False) + ';\n')


if __name__ == "__main__":
    main()
