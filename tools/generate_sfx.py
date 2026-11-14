#!/usr/bin/env python3
"""Generate the game's 12 sound effects + 2 ambience loops as mono 16-bit
44.1 kHz WAV files.

Pure standard library (wave / struct / math / random) — same spirit as
generate_placeholders.py: run it once and sounds/ is ready for copy_assets
(the CMake target copies sounds/ next to the executable, beside models/).

    python3 tools/generate_sfx.py   (from the repo root)
"""
import math
import os
import random
import struct
import wave

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))  # repo root, whatever the CWD
SR = 44100   # samples per second
PEAK = 0.70  # hard ceiling (< 1.0) so the int16 conversion never clips

rnd = random.Random(20261002)  # fixed seed: byte-identical wavs every run


# ── small synthesis toolkit ──────────────────────────────────────────

def t_values(n):
    return [i / SR for i in range(n)]


def write_wav(path, samples):
    """Write floats in [-1, 1] as mono 16-bit PCM, clamped to ±PEAK."""
    with wave.open(path, 'wb') as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(SR)
        frames = bytearray()
        for v in samples:
            v = max(-PEAK, min(PEAK, v))
            frames += struct.pack('<h', int(round(v * 32767.0)))
        w.writeframes(bytes(frames))


def normalize(samples, target=0.65):
    """Scale to a safe peak (≤ PEAK) so every clip plays at a sane level."""
    peak = max((abs(v) for v in samples), default=0.0)
    if peak <= 0.0:
        return samples
    k = target / peak
    return [v * k for v in samples]


def softclip(samples, drive=1.5):
    """tanh saturation: tames the aligned transient PEAK so normalize() can
    lift the WHOLE clip instead of scaling everything down. Measured: the
    punchier hit mixed without this measured RMS 0.109 — WORSE than the old
    0.140 — because crack+snap+thock all peak on sample 0 and normalize()
    divided the body away. At drive 1.5 the hit lands at RMS 0.236."""
    k = math.tanh(drive)
    return [math.tanh(v * drive) / k for v in samples]


def exp_decay(n, tau):
    """Exponential decay across the clip (tau = time constant, seconds)."""
    return [math.exp(-t / tau) for t in t_values(n)]


def bell(n, power=1.5):
    """Bell curve that starts and ends at silence (for whooshes)."""
    return [math.sin(math.pi * (i / max(1, n - 1))) ** power for i in range(n)]


def lowpass(samples, alpha=0.35):
    """One-pole smoother: consecutive white-noise samples become a soft
    'shhh' instead of harsh crackle."""
    out, y = [], 0.0
    for x in samples:
        y += alpha * (x - y)
        out.append(y)
    return out


def white(n):
    return [rnd.uniform(-1.0, 1.0) for _ in range(n)]


def sweep_phase(f0, f1, n):
    """Integrated phase of a linear frequency sweep f0 → f1 over n samples."""
    phase, out = 0.0, []
    for i in range(n):
        f = f0 + (f1 - f0) * (i / max(1, n - 1))
        phase += 2.0 * math.pi * f / SR
        out.append(phase)
    return out


def blip(freq, dur, tau, glide=1.06):
    """Short sine blip that rises slightly (glide×freq) and decays fast."""
    n = int(dur * SR)
    ph = sweep_phase(freq, freq * glide, n)
    env = exp_decay(n, tau)
    return [math.sin(p) * e for p, e in zip(ph, env)]


# ── the clips (names mirror Audio::Sfx / the game's hook points) ──

def gen_step():
    """~70 ms: filtered white-noise burst, exponential decay."""
    n = int(0.070 * SR)
    src = lowpass(white(n), 0.30)        # smooth consecutive samples
    env = exp_decay(n, 0.020)
    return normalize([a * e for a, e in zip(src, env)])


def gen_swing():
    """~130 ms: noise + downward sine sweep 800→250 Hz, bell envelope."""
    n = int(0.130 * SR)
    tone = [math.sin(p) for p in sweep_phase(800.0, 250.0, n)]
    hiss = lowpass(white(n), 0.5)
    env = bell(n, 1.3)
    return normalize([(0.75 * t + 0.45 * h) * e
                      for t, h, e in zip(tone, hiss, env)])


def gen_hit():
    """~120 ms: PUNCHIER than the original — a bright noise crack (20 ms) and
    a mid 'thock' + a short downward transient sit ON TOP of the original
    70 Hz body that made the connect recognisable.

    Why: the v1 clip measured RMS 0.140 against swing's 0.229, so with the
    shipped 80 vs 70 volume table the CONNECT was ~30% quieter in energy
    than the whoosh that preceded it — you heard the swing, not the hit.
    normalize() still pins the peak at 0.65 (PEAK ceiling); softclip() is
    what lets the extra layers buy loudness (crest factor 6.0 → 2.8, RMS
    0.140 → 0.236) instead of being scaled away by that ceiling.
    """
    n = int(0.120 * SR)
    t = t_values(n)
    body = [math.sin(2.0 * math.pi * 70.0 * x) * math.exp(-x / 0.050)
            for x in t]
    # Mid 'thock': lands on top of the body so the hit has a chest, not just
    # a sub.
    thock = [math.sin(2.0 * math.pi * 178.0 * x) * math.exp(-x / 0.026)
             for x in t]
    # Snap: 520 → 150 Hz downward transient, the part the ear localises.
    ns = int(0.045 * SR)
    ph = sweep_phase(520.0, 150.0, ns)
    snap = [math.sin(p) * math.exp(-(i / SR) / 0.010) for i, p in enumerate(ph)]
    snap += [0.0] * (n - ns)
    # Crack: filtered noise for the first 20 ms (v1 had 12 ms, darker).
    crack_n = int(0.020 * SR)
    crack_src = lowpass(white(n), 0.75)
    crack = [c * (math.exp(-x / 0.006) if i < crack_n else 0.0)
             for i, (c, x) in enumerate(zip(crack_src, t))]
    return normalize(softclip([b * 0.85 + th * 0.60 + sn * 0.55 + ck * 1.05
                               for b, th, sn, ck in
                               zip(body, thock, snap, crack)]))


def gen_kill():
    """~200 ms: the killing crunch — bright noise burst + a 300 → 85 Hz body
    sweep + a 58 Hz sub thump + a front snap.

    New in the attack batch: enemies died SILENTLY before this (Sfx::Death
    belongs to the player and fires only in Game::updateGame on player
    death). Deliberately different in length and shape from death.wav
    (700 ms pure tone sweep) and hurt.wav (220 ms tone) so the three never
    read as the same event. Deterministic (shared seeded rnd, last in
    SOUNDS), peak pinned at 0.65 by normalize()."""
    n = int(0.200 * SR)
    t = t_values(n)
    ph = sweep_phase(300.0, 85.0, n)
    body = [math.sin(p) * math.exp(-x / 0.075) for p, x in zip(ph, t)]
    crunch = lowpass(white(n), 0.5)
    crunch = [c * math.exp(-x / 0.032) for c, x in zip(crunch, t)]
    sub = [math.sin(2.0 * math.pi * 58.0 * x) * math.exp(-x / 0.070)
           for x in t]
    ns = int(0.050 * SR)
    sph = sweep_phase(900.0, 260.0, ns)
    snap = [math.sin(p) * math.exp(-(i / SR) / 0.012)
            for i, p in enumerate(sph)] + [0.0] * (n - ns)
    return normalize(softclip([b * 0.85 + c * 0.75 + s * 0.45 + sn * 0.50
                               for b, c, s, sn in
                               zip(body, crunch, sub, snap)]))


def gen_horde():
    """~1.2 s: the midnight war-horn.

    The one sound that must cut through a night fight: a low 58 Hz root
    with its fifth and octave, a slow vibrato and a rising growl layer,
    swelling in over 80 ms and decaying over the last half. Uses NO rnd,
    so appending it to SOUNDS cannot shift a byte of any earlier clip."""
    n = int(1.20 * SR)
    t = t_values(n)
    ph = sweep_phase(70.0, 140.0, n)
    out = []
    for i, x in enumerate(t):
        rise = min(1.0, x / 0.08)
        fall = math.exp(-max(0.0, x - 0.55) / 0.28)
        vib = 1.0 + 0.012 * math.sin(2.0 * math.pi * 5.5 * x)
        horn = (0.90 * math.sin(2.0 * math.pi * 58.0 * x * vib)
                + 0.55 * math.sin(2.0 * math.pi * 87.0 * x * vib + 0.4)
                + 0.30 * math.sin(2.0 * math.pi * 116.0 * x * vib + 1.1)
                + 0.18 * math.sin(2.0 * math.pi * 29.0 * x))
        growl = 0.35 * math.sin(ph[i]) * math.sin(math.pi * x / 1.2)
        out.append((horn + growl) * rise * fall)
    return normalize(softclip(out))


def gen_hurt():
    """~220 ms: descending tone 400→180 Hz with decay."""
    n = int(0.220 * SR)
    ph = sweep_phase(400.0, 180.0, n)
    env = exp_decay(n, 0.09)
    return normalize([math.sin(p) * e for p, e in zip(ph, env)])


def gen_pickup():
    """~120 ms: two rising sine blips 660 → 990 Hz, quick decay."""
    a = blip(660.0, 0.050, 0.018)
    gap = [0.0] * int(0.012 * SR)
    b = blip(990.0, 0.058, 0.020)
    return normalize(a + gap + b)


def gen_use():
    """~130 ms: two rising blips 523 → 784 Hz, softer (longer) envelope."""
    a = blip(523.25, 0.055, 0.030, glide=1.05)
    gap = [0.0] * int(0.015 * SR)
    b = blip(783.99, 0.060, 0.035, glide=1.05)
    return normalize(a + gap + b)


def gen_fail():
    """~180 ms: low 160 Hz tone with an odd (3rd) harmonic, flat-ish env."""
    n = int(0.180 * SR)
    t = t_values(n)
    fade = int(0.012 * SR)               # quick head/tail fades only
    out = []
    for i, x in enumerate(t):
        v = 0.80 * math.sin(2.0 * math.pi * 160.0 * x) + \
            0.35 * math.sin(2.0 * math.pi * 480.0 * x)
        e = 1.0
        if i < fade:
            e = i / fade
        elif i > n - fade:
            e = (n - i) / fade
        out.append(v * e)
    return normalize(out)


def gen_death():
    """~700 ms: long descending sweep 300→80 Hz with decay."""
    n = int(0.700 * SR)
    ph = sweep_phase(300.0, 80.0, n)
    env = exp_decay(n, 0.30)
    return normalize([math.sin(p) * e for p, e in zip(ph, env)])


def gen_menumove():
    """~40 ms: 1200 Hz tick, fast decay."""
    n = int(0.040 * SR)
    t = t_values(n)
    env = exp_decay(n, 0.008)
    return normalize([math.sin(2.0 * math.pi * 1200.0 * x) * e
                      for x, e in zip(t, env)])


def gen_confirm():
    """~110 ms: single 1046 Hz blip with decay."""
    n = int(0.110 * SR)
    t = t_values(n)
    env = exp_decay(n, 0.045)
    return normalize([math.sin(2.0 * math.pi * 1046.5 * x) * e
                      for x, e in zip(t, env)])


# ── ambience loops (Audio::Amb; day / night, seamless by crossfade) ──────
def seamless(samples, fade):
    """Make a clip loop without a click: crossfade the tail into the head.

    The head's first `fade` samples fade IN over the body's final `fade`
    samples while the original tail fades OUT — so the body ENDS on the
    head's value, and the wrap end→start lands on ~the same sample: no
    click at the loop point."""
    head = samples[:fade]
    body = samples[: len(samples) - fade]
    n = len(body)
    for i in range(fade):
        t = i / fade
        body[n - fade + i] = body[n - fade + i] * (1.0 - t) + head[i] * t
    return body


def gen_amb_day():
    """~6 s seamless loop: soft wind bed + sparse birdsong.

    Day ambience must sit UNDER everything (it plays forever), so the bed
    is low-passed noise at very low level and the birds are short FM
    chirps, each fully inside the clip, times drawn from the shared seeded
    rnd — byte-identical output every run like every other clip."""
    n = int(6.0 * SR)
    t = t_values(n)
    # Wind bed: filtered noise under two slow "gust" swells across the loop.
    bed_src = lowpass(white(n), 0.12)
    bed = [b * (0.55 + 0.45 * math.sin(2.0 * math.pi * 2.0 * x / n + 0.7))
           for b, x in zip(bed_src, t)]
    # Birds: 5 chirps, each 2-3 quick up-sweeps around 2.5-4 kHz.
    out = list(bed)
    for k in range(5):
        start = int((0.3 + 1.05 * k + rnd.uniform(0.0, 0.35)) * SR)
        for rep in range(rnd.randint(2, 3)):
            dur = rnd.uniform(0.045, 0.075)
            cn = int(dur * SR)
            if start + cn >= n:
                break
            f0 = rnd.uniform(2300.0, 3100.0)
            ph = sweep_phase(f0, f0 * rnd.uniform(1.25, 1.45), cn)
            env = exp_decay(cn, dur * 0.45)
            for i, (p, e) in enumerate(zip(ph, env)):
                out[start + i] += 0.16 * math.sin(p) * e
            start += cn + int(rnd.uniform(0.02, 0.05) * SR)
    return normalize(softclip(seamless(out, int(0.05 * SR))))


def gen_amb_night():
    """~6 s seamless loop: low drone + rhythmic crickets.

    The night side of the same economy: a 55 Hz drone keeps the darkness
    audible without ever competing with hurt/kill, and the crickets are
    short 4.2 kHz pulse triplets on a steady grid — the clock of the
    night. Same seamless() crossfade so the loop point is inaudible."""
    n = int(6.0 * SR)
    t = t_values(n)
    drone = [0.22 * math.sin(2.0 * math.pi * 55.0 * x) +
             0.10 * math.sin(2.0 * math.pi * 110.0 * x + 1.3)
             for x in t]
    air = [0.10 * b for b in lowpass(white(n), 0.08)]
    out = [d + a for d, a in zip(drone, air)]
    # Crickets: 8 triplets of 30 ms pulses, ~4.2 kHz, steady 0.70 s grid.
    # The grid starts at 0.4 s ON PURPOSE: a transient on the very first
    # samples would sit inside the loop crossfade region and put a cricket
    # chirp on the seam. Last triplet ends at ~5.5 s, clear of the tail.
    for k in range(8):
        base = int((0.40 + k * 0.70) * SR)
        for rep in range(3):
            start = base + rep * int(0.09 * SR)
            pn = int(0.030 * SR)
            for i in range(pn):
                e = math.exp(-(i / SR) / 0.010)
                out[start + i] += 0.12 * math.sin(
                    2.0 * math.pi * 4200.0 * (i / SR)) * e
    return normalize(softclip(seamless(out, int(0.05 * SR))))


# Order mirrors Audio::Sfx (audio.hpp) so the two files stay readable side
# by side: step, swing, hit, hurt, pickup, use, fail, death, menumove,
# confirm, kill, horde. Appending to the END is the rule: the shared
# seeded rnd is consumed by step/swing/hit/kill/amb-day, so a new clip can
# never shift a byte of the ones that shipped before it. gen_horde() uses
# no rnd at all (verified by md5 after a regen).
SOUNDS = {
    'step': gen_step,
    'swing': gen_swing,
    'hit': gen_hit,
    'hurt': gen_hurt,
    'pickup': gen_pickup,
    'use': gen_use,
    'fail': gen_fail,
    'death': gen_death,
    'menumove': gen_menumove,
    'confirm': gen_confirm,
    'kill': gen_kill,
    'amb_day': gen_amb_day,
    'amb_night': gen_amb_night,
    'horde': gen_horde,
}

out_dir = os.path.join(ROOT, 'sounds')
os.makedirs(out_dir, exist_ok=True)

for name, synth in SOUNDS.items():
    path = os.path.join(out_dir, name + '.wav')
    write_wav(path, synth())
    print(f'Created {path}')

print(f'Done! {len(SOUNDS)} sound effects generated.')
