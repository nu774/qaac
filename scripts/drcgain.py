#!/usr/bin/env python3
"""Compute DRC gain for qaac --drc-metadata-file, and print it as CSV.

usage: drcgain.py [options] input > gain.csv
       qaac --drc-metadata-file gain.csv input

Intended for movies having wide dynamic range. Unlike --drc, which follows
peaks, this one looks around several seconds before and after:
 - Gain slowly follows loudness of the scene, so that short loud sounds don't
   pull down everything around them.
 - Peaks that don't fit are reduced by a limiter. Most of the reduction is
   recovered quickly, and the rest slowly.

Requires numpy and ffmpeg."""
import argparse, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
import numpy as np

RATE = 48000                # everything is measured at this rate
HOP = 480                   # samples in a block (10ms)
DT = HOP / RATE
# K-weighting filter of ITU-R BS.1770 for 48kHz
K_FILTER = ('biquad=b0=1.53512485958697:b1=-2.69169618940638:b2=1.19839281085285'
            ':a0=1:a1=-1.69065929318241:a2=0.73248077421585,'
            'biquad=b0=1:b1=-2:b2=1:a0=1:a1=-1.99004745483398:a2=0.99007225036621')
# BS.1770 channel weights, in the channel order of ffmpeg
WEIGHTS = {5: [1, 1, 1, 1.41, 1.41],
           6: [1, 1, 1, 0, 1.41, 1.41],
           8: [1, 1, 1, 0, 1.41, 1.41, 1.41, 1.41]}

def probe_channels(path, ffprobe):
    out = subprocess.run([ffprobe, '-v', 'error', '-select_streams', 'a:0',
                          '-show_entries', 'stream=channels',
                          '-of', 'default=nk=1:nw=1', path],
                         stdout=subprocess.PIPE, check=True).stdout.split()
    if not out:
        sys.exit('%s: no audio stream' % path)
    return int(out[0])

def measure(path, nch, ffmpeg, filters, func):
    """Apply func to every block, whose shape is (blocks, HOP, channels)."""
    cmd = [ffmpeg, '-nostdin', '-v', 'error', '-i', path, '-map', '0:a:0',
           '-af', ','.join(['aresample=%d' % RATE] + filters),
           '-f', 'f32le', '-']
    result = []
    with subprocess.Popen(cmd, stdout=subprocess.PIPE) as p:
        while True:
            data = p.stdout.read(HOP * nch * 4 * 1000)
            x = np.frombuffer(data[:len(data) // 4 * 4], '<f4')
            if not len(x):
                break
            x = np.pad(x, (0, -len(x) % (HOP * nch)))
            result.append(func(x.reshape(-1, HOP, nch)))
    if p.returncode:
        sys.exit('ffmpeg failed')
    return np.concatenate(result) if result else np.zeros(0)

def loudness(power):
    return -0.691 + 10 * np.log10(np.maximum(power, 1e-12))

def average(x, n):
    c = np.cumsum(np.r_[0, np.pad(x, (n // 2, n - 1 - n // 2), 'edge')])
    return np.maximum(c[n:] - c[:-n], 0) / n

def smooth(x, n):
    """convolution with hann window"""
    w = np.hanning(n + 2)[1:-1]
    m = 1 << int(np.ceil(np.log2(len(x) + 2 * n)))
    p = np.pad(x, (n // 2, n - 1 - n // 2), 'edge')
    y = np.fft.irfft(np.fft.rfft(p, m) * np.fft.rfft(w / w.sum(), m), m)
    return y[n - 1:n - 1 + len(x)]

def windows(x, r):
    return np.lib.stride_tricks.sliding_window_view(np.pad(x, r, 'edge'),
                                                    2 * r + 1)

def gated(power, gain, seconds, gate):
    p = average(power * 10 ** (gain / 10), int(seconds / DT))[::10]
    p = p[loudness(p) > -70]
    if not len(p):
        sys.exit('input is silent')
    return p[loudness(p) > loudness(p.mean()) + gate]

def integrated(power, gain=0.0):
    return loudness(gated(power, gain, 0.4, -10).mean())

def loudness_range(power, gain=0.0):
    lo, hi = np.percentile(loudness(gated(power, gain, 3, -20)), (10, 95))
    return hi - lo

def scene_gain(power, ref, strength, max_boost):
    """Gain that brings loudness of the scene closer to ref"""
    momentary = loudness(average(power, 40))[::10]
    # Upper side of the distribution within +-4s. Not affected by sounds
    # shorter than 20% of it, nor by pauses between dialogues.
    w = windows(momentary, 40)
    scene = np.concatenate([np.percentile(w[i:i + 4096], 80, axis=1)
                            for i in range(0, len(w), 4096)])
    gain = np.minimum(strength * (ref - scene), max_boost)
    # Don't lift silence
    gain = np.where(gain > 0,
                    gain * np.clip((scene - ref + 36) / 15, 0, 1), gain)
    gain = np.interp(np.arange(len(power)), np.arange(len(gain)) * 10, gain)
    return smooth(gain, 400)

def limiter_gain(peak, gain, ceiling, fast=0.12, slow=1.5, part=0.4):
    need = np.minimum(0, ceiling - (peak + gain))
    need = windows(need, 3).min(1)      # has to cover the whole AAC frame
    kf, ks = np.exp(-DT / fast), np.exp(-DT / slow)
    f = s = 0.0
    out = np.empty(len(need))
    for i, x in enumerate(need.tolist()):
        f = min(x, f * kf)
        s = min(x * part, s * ks)
        out[i] = min(f, s)
    p = np.pad(out, (0, 2), 'edge')
    return np.minimum(out, (p[:-2] + p[1:-1] + p[2:]) / 3)

def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('input')
    ap.add_argument('--ref', type=float, metavar='LUFS',
                    help='scenes quieter than this are boosted, and louder ones '
                         'are attenuated (default: integrated loudness + 1.4)')
    ap.add_argument('--strength', type=float, default=0.6, metavar='N',
                    help='0: no compression, 1: make every scene equally loud '
                         '(default: %(default)s)')
    ap.add_argument('--max-boost', type=float, default=6, metavar='dB',
                    help='limit of boost for quiet scenes, not including the '
                         'overall gain to reach --target (default: %(default)s)')
    ap.add_argument('--target', type=float, default=-20, metavar='LUFS',
                    help='integrated loudness of the result (default: %(default)s)')
    ap.add_argument('--ceiling', type=float, default=-1.5, metavar='dBFS',
                    help='peak level of the result (default: %(default)s)')
    ap.add_argument('--ffmpeg', default='ffmpeg')
    ap.add_argument('--ffprobe', default='ffprobe')
    args = ap.parse_args()
    if not 0 <= args.strength <= 1:
        ap.error('--strength has to be between 0 and 1')
    if args.max_boost < 0:
        ap.error('--max-boost cannot be negative')

    nch = probe_channels(args.input, args.ffprobe)
    weights = np.array(WEIGHTS.get(nch, [1] * nch))
    with ThreadPoolExecutor(2) as ex:
        power = ex.submit(measure, args.input, nch, args.ffmpeg, [K_FILTER],
                          lambda x: (x.astype('f8') ** 2).mean(1) @ weights)
        peak = ex.submit(measure, args.input, nch, args.ffmpeg, [],
                         lambda x: np.abs(x).max((1, 2)).astype('f8'))
        power, peak = power.result(), peak.result()
    n = min(len(power), len(peak))
    if not n:
        sys.exit('input is empty')
    power, peak = power[:n], 20 * np.log10(peak[:n] + 1e-6)

    before = integrated(power)
    ref = before + 1.4 if args.ref is None else args.ref
    gain = scene_gain(power, ref, args.strength, args.max_boost)
    for _ in range(4):
        gain += args.target - integrated(power, gain)
    limit = limiter_gain(peak, gain, args.ceiling)
    gain += limit
    if np.abs(gain).max() > 31.75:
        print('WARNING: gain is clipped to +-31.75dB', file=sys.stderr)
        gain = np.clip(gain, -31.75, 31.75)

    print('loudness %.1f -> %.1f LUFS, range %.1f -> %.1f LU, peak %.1f -> %.1f dBFS\n'
          'gain %.1f to %.1f dB, limiter up to %.1f dB'
          % (before, integrated(power, gain), loudness_range(power),
             loudness_range(power, gain), peak.max(), (peak + gain).max(),
             gain.min(), gain.max(), limit.min()), file=sys.stderr)

    gain = np.round(gain, 2) + 0.0      # avoid -0.00
    changed = np.flatnonzero(np.r_[True, gain[1:] != gain[:-1]])
    print('time,gain_db')
    sys.stdout.writelines('%.6f,%.2f\n' % (i * DT, gain[i]) for i in changed)

if __name__ == '__main__':
    try:
        main()
    except (OSError, subprocess.CalledProcessError) as e:
        sys.exit('ERROR: %s' % e if isinstance(e, OSError) else 'ERROR: ffprobe failed')
