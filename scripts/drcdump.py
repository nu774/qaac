#!/usr/bin/env python3
"""Dump DRC gain written by qaac --drc-metadata as CSV.
usage: drcdump.py input.m4a [ffmpeg] > out.csv
Only understands the layout qaac writes (single band, right before ID_END)."""
import subprocess, sys

def packets(path, ffmpeg):
    d = subprocess.run([ffmpeg, '-nostdin', '-v', 'error', '-i', path, '-map', '0:a:0',
                        '-c', 'copy', '-f', 'adts', '-'],
                       stdout=subprocess.PIPE, check=True).stdout
    rates = (96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350)
    p = 0
    while p + 7 <= len(d):
        size = (d[p+3] & 3) << 11 | d[p+4] << 3 | d[p+5] >> 5
        hdr = 7 if d[p+1] & 1 else 9
        yield rates[d[p+2] >> 2 & 15], d[p+hdr:p+size]
        p += size

def gain(packet):
    v = int.from_bytes(packet[-8:], 'big')
    v >>= (v & -v).bit_length() - 1          # drop byte alignment
    if v & 7 != 7:
        return None
    v >>= 3                                  # drop ID_END
    # ID_FIL(3) count=2(4) EXT_DYNAMIC_RANGE(4) flags=0(4) sgn(1) ctl(7)
    if v >> 8 & 0x7fff != 6 << 12 | 2 << 8 | 0xb << 4:
        return None
    return (-1 if v & 0x80 else 1) * (v & 0x7f) / 4

if __name__ == '__main__':
    print('time,gain_db')
    # time: beginning of the frame length around the center of the MDCT window,
    # encoder delay (2112) removed. This is what --drc-metadata-file expects.
    for n, (rate, pkt) in enumerate(packets(sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else 'ffmpeg')):
        g = gain(pkt)
        if g is not None:
            print('%.7f,%.2f' % ((n * 1024 + 512 - 2112) / rate, g))
