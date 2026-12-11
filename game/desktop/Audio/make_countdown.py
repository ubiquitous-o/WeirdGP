"""Synthesize the start countdown beeps: se_count.wav ("3", "2", "1") and se_go.wav (GO).

Retro-racing style, made from scratch: a soft square-ish tone (odd harmonics) with a little
chorus; the three counts low, GO an octave up and held longer.

    uv run --with numpy python -I Audio/make_countdown.py Audio
"""
import sys, wave, os
import numpy as np

RATE = 48000


def tone(freq, hold, release, gain=0.5):
    n = int((hold + release) * RATE)
    t = np.arange(n) / RATE
    sig = np.zeros(n)
    for det in (-0.0025, 0.0, 0.0025):  # three slightly detuned voices
        f = freq * (1.0 + det)
        for h, amp in ((1, 1.0), (3, 0.30), (5, 0.12), (7, 0.05)):
            sig += amp * np.sin(2 * np.pi * f * h * t)
    env = np.ones(n)
    a = int(0.004 * RATE)
    env[:a] = np.linspace(0, 1, a)
    r0 = int(hold * RATE)
    env[r0:] = np.exp(-np.arange(n - r0) / (release * RATE / 5.0))
    env[:r0] *= np.linspace(1.0, 0.85, r0)  # a slight droop while held
    sig *= env
    sig = sig / np.abs(sig).max() * gain
    return np.stack([sig, sig], axis=1)


def save(path, a):
    w = wave.open(path, "wb")
    w.setnchannels(2); w.setsampwidth(2); w.setframerate(RATE)
    w.writeframes((a * 32767).astype(np.int16).tobytes())
    w.close()
    print(path, "%.2f s" % (len(a) / RATE))


out = sys.argv[1] if len(sys.argv) > 1 else "."
save(os.path.join(out, "se_count.wav"), tone(740.0, 0.22, 0.25))
save(os.path.join(out, "se_go.wav"), tone(1480.0, 0.75, 0.6))
