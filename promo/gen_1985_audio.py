#!/usr/bin/env python3
"""Synthesize a 45.0-second 1985 VHS commercial soundtrack + broadcast announcer for JES.

Produces:
  - /tmp/jes_promo_audio/music.wav     (1985 Juno/Moog/Linndrum + 9-bit chiptune score)
  - /tmp/jes_promo_audio/voice.wav     (1985 VHS broadcast-EQ announcer cues)
  - promo/jes_1985_soundtrack.wav      (Mastered 45.0s stereo 48kHz mix with VHS tape warmth)
"""
from __future__ import annotations

import math
import os
import subprocess
import wave
from pathlib import Path

import numpy as np

SR = 48000
DUR = 45.0
N = int(SR * DUR)
BPM = 116.0
BEAT = 60.0 / BPM  # ~0.51724s
STEP = BEAT / 4.0  # 16th note


def midi_to_hz(m: float) -> float:
    return 440.0 * (2.0 ** ((m - 69.0) / 12.0))


def write_wav_stereo(path: Path, left: np.ndarray, right: np.ndarray) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    peak = max(float(np.max(np.abs(left))), float(np.max(np.abs(right))), 1e-6)
    if peak > 0.96:
        scale = 0.96 / peak
        left = left * scale
        right = right * scale
    interleaved = np.empty(len(left) * 2, dtype=np.int16)
    interleaved[0::2] = np.clip(left * 32767.0, -32768, 32767).astype(np.int16)
    interleaved[1::2] = np.clip(right * 32767.0, -32768, 32767).astype(np.int16)
    with wave.open(str(path), "wb") as wf:
        wf.setnchannels(2)
        wf.setsampwidth(2)
        wf.setframerate(SR)
        wf.writeframes(interleaved.tobytes())


def add_slice(buf: np.ndarray, start_s: float, sig: np.ndarray, gain: float = 1.0) -> None:
    i0 = int(start_s * SR)
    if i0 >= len(buf) or i0 + len(sig) <= 0:
        return
    s0 = max(0, -i0)
    d0 = max(0, i0)
    count = min(len(sig) - s0, len(buf) - d0)
    if count > 0:
        buf[d0 : d0 + count] += sig[s0 : s0 + count] * gain


def saw_pad_note(freq: float, dur: float, detune_cents: float = 9.0) -> tuple[np.ndarray, np.ndarray]:
    n = int(dur * SR)
    t = np.arange(n) / SR
    # 3-voice analog chorus saw + warm lowpass rolloff via harmonic sum (bandlimited)
    def warm_saw(f: float, ph: float = 0.0) -> np.ndarray:
        out = np.zeros(n, dtype=np.float64)
        for k in range(1, 9):
            out += (1.0 / (k ** 1.15)) * np.sin(2.0 * math.pi * f * k * t + ph)
        return out * 0.42

    d1 = 2.0 ** (detune_cents / 1200.0)
    d2 = 2.0 ** (-detune_cents / 1200.0)
    l = warm_saw(freq, 0.0) + 0.75 * warm_saw(freq * d1, 1.1) + 0.45 * warm_saw(freq * d2, 2.3)
    r = warm_saw(freq, 0.4) + 0.45 * warm_saw(freq * d1, 1.9) + 0.75 * warm_saw(freq * d2, 0.7)
    # Lush ADSR envelope
    atk = min(int(0.18 * SR), n // 3)
    rel = min(int(0.35 * SR), n // 2)
    env = np.ones(n, dtype=np.float64)
    if atk > 0:
        env[:atk] = np.linspace(0.0, 1.0, atk) ** 1.4
    if rel > 0:
        env[-rel:] = np.linspace(1.0, 0.0, rel) ** 1.8
    return l * env, r * env


def moog_bass(freq: float, dur: float) -> np.ndarray:
    n = int(dur * SR)
    t = np.arange(n) / SR
    # Punchy resonant analog bass (harmonics decay with filter envelope)
    fenv = np.exp(-t * 9.5)
    out = np.sin(2.0 * math.pi * freq * t) * 0.75
    out += np.sin(2.0 * math.pi * freq * 2.0 * t) * (0.45 * fenv + 0.14)
    out += np.sin(2.0 * math.pi * freq * 3.0 * t) * (0.30 * (fenv ** 1.4) + 0.06)
    out += np.sin(2.0 * math.pi * freq * 4.0 * t) * (0.20 * (fenv ** 1.8))
    env = np.exp(-t * 4.8)
    atk = min(int(0.004 * SR), n)
    if atk > 0:
        env[:atk] *= np.linspace(0.0, 1.0, atk)
    return np.tanh(out * 1.4) * env * 0.72


def pulse_chip(freq: float, dur: float, duty: float = 0.25) -> np.ndarray:
    n = int(dur * SR)
    t = np.arange(n) / SR
    # Subtle 5.5 Hz 8-bit vibrato after initial attack
    vib = 1.0 + 0.0045 * np.sin(2.0 * math.pi * 5.6 * t) * np.clip((t - 0.06) * 8.0, 0.0, 1.0)
    phase = np.cumsum(freq * vib / SR) % 1.0
    sq = np.where(phase < duty, 1.0, -1.0)
    # Soften ultra-high aliasing slightly with 3-tap box smooth
    sq = np.convolve(sq, [0.25, 0.5, 0.25], mode="same")
    env = np.exp(-t * 4.2)
    atk = min(int(0.005 * SR), n)
    if atk > 0:
        env[:atk] *= np.linspace(0.0, 1.0, atk)
    rel = min(int(0.025 * SR), n)
    if rel > 0:
        env[-rel:] *= np.linspace(1.0, 0.0, rel)
    return sq * env * 0.42


def linndrum_kick() -> np.ndarray:
    n = int(0.32 * SR)
    t = np.arange(n) / SR
    f = 48.0 + 135.0 * np.exp(-t * 36.0)
    ph = 2.0 * math.pi * np.cumsum(f) / SR
    body = np.sin(ph) * np.exp(-t * 10.5)
    click = np.random.default_rng(7).normal(0, 1, n) * np.exp(-t * 140.0) * 0.35
    return np.tanh((body + click) * 1.5) * 0.88


def gated_snare(seed: int = 11) -> np.ndarray:
    rng = np.random.default_rng(seed)
    n = int(0.34 * SR)
    t = np.arange(n) / SR
    tone = np.sin(2.0 * math.pi * (190.0 + 50.0 * np.exp(-t * 40.0)) * t) * np.exp(-t * 22.0)
    noise = rng.normal(0, 1, n)
    # 1985 Gated reverb tail: loud up to 0.17s, then slammed shut!
    gate = np.where(t < 0.17, 0.55 + 0.45 * np.exp(-t * 8.0), np.exp(-(t - 0.17) * 55.0) * 0.65)
    # Band-shape noise mildly
    noise = noise - np.convolve(noise, np.ones(7) / 7.0, mode="same")
    return np.tanh((tone * 0.75 + noise * gate * 0.65) * 1.35) * 0.72


def hihat(open_hat: bool = False, seed: int = 23) -> np.ndarray:
    rng = np.random.default_rng(seed)
    dur = 0.16 if open_hat else 0.045
    n = int(dur * SR)
    t = np.arange(n) / SR
    noise = rng.normal(0, 1, n)
    # Simple high-pass differencing
    hp = np.diff(noise, prepend=0.0)
    decay = 16.0 if open_hat else 65.0
    return hp * np.exp(-t * decay) * 0.24


def vcr_mech_click(seed: int = 99) -> np.ndarray:
    rng = np.random.default_rng(seed)
    n = int(0.28 * SR)
    t = np.arange(n) / SR
    # Double plastic-metal mechanical clack of a 1985 top-loading VHS deck
    c1 = np.sin(2.0 * math.pi * 240.0 * t) * np.exp(-t * 60.0) + rng.normal(0, 0.6, n) * np.exp(-t * 95.0)
    c2 = np.roll(c1, int(0.085 * SR))
    c2[: int(0.085 * SR)] = 0.0
    return np.tanh((c1 * 0.7 + c2 * 0.9) * 1.3) * 0.55


def build_music() -> tuple[np.ndarray, np.ndarray]:
    L = np.zeros(N, dtype=np.float64)
    R = np.zeros(N, dtype=np.float64)

    # Subtle 1985 analog VHS tape bed (very gentle warm hiss)
    rng = np.random.default_rng(1985)
    hiss = rng.normal(0, 0.0045, N)
    # Gentle lowpass so hiss feels like magnetic tape, not harsh digital white noise
    hiss = np.convolve(hiss, [0.2, 0.3, 0.3, 0.2], mode="same")
    L += hiss
    R += np.roll(hiss, 13)

    # VCR tape engage click at 0.12s and stop click at 44.45s
    clk = vcr_mech_click(42)
    add_slice(L, 0.12, clk, 0.85)
    add_slice(R, 0.12, clk, 0.85)
    add_slice(L, 44.45, clk[::-1], 0.70)
    add_slice(R, 44.45, clk[::-1], 0.70)

    # Chord progression in D minor -> triumphant D major resolution!
    # 1 bar = 4 beats = 2.06897s; 45s ≈ 21.75 bars (use 21 bars ending cleanly at ~43.45s + reverb tail)
    chords = [
        # Intro (Bars 0..3 -> 0.0s .. 8.27s): Lush synth pads + arp build
        (50, [62, 65, 69, 72]),  # Dm7
        (46, [58, 62, 65, 69]),  # Bbmaj7
        (48, [60, 64, 67, 72]),  # C
        (45, [57, 61, 64, 69]),  # A (tension into drop!)
        # Shot 2 Dual-CPU Drop (Bars 4..7 -> 8.27s .. 16.55s)
        (50, [62, 65, 69, 74]),  # Dm
        (53, [65, 69, 72, 77]),  # F
        (55, [67, 70, 74, 79]),  # Gm
        (46, [58, 62, 65, 70]),  # Bb
        # Shot 3 9-Bit Arcade Euphoria (Bars 8..11 -> 16.55s .. 24.83s)
        (50, [62, 65, 69, 74]),  # Dm
        (48, [60, 64, 67, 72]),  # C
        (46, [58, 62, 65, 69]),  # Bbmaj7
        (48, [60, 64, 67, 74]),  # Csus2
        # Shot 4 Modular Cart Docks Bridge (Bars 12..15 -> 24.83s .. 33.10s)
        (46, [58, 62, 65, 70]),  # Bb
        (48, [60, 64, 67, 72]),  # C
        (50, [62, 65, 69, 74]),  # Dm
        (45, [57, 61, 64, 69]),  # A7
        # Shot 5 Hero Finale & Packshot (Bars 16..20 -> 33.10s .. 43.45s)
        (46, [58, 62, 65, 70]),  # Bb
        (48, [60, 64, 67, 72]),  # C
        (50, [62, 66, 69, 74]),  # D MAJOR heroic Picardy resolution!
        (50, [62, 66, 69, 74, 78]),  # Dmaj9 shimmer hold!
    ]

    kick = linndrum_kick()
    snare = gated_snare(1985)
    chh = hihat(False, 7)
    ohh = hihat(True, 9)

    for bar_idx, (bass_m, notes) in enumerate(chords):
        bar_t = 0.45 + bar_idx * 4.0 * BEAT
        is_final_hold = bar_idx == len(chords) - 1
        pad_dur = (4.0 * BEAT * 1.45) if is_final_hold else (4.0 * BEAT * 1.05)

        # Lush Juno-106 stereo synth pads
        for nm in notes:
            pl, pr = saw_pad_note(midi_to_hz(nm), pad_dur, detune_cents=10.5)
            pad_g = 0.24 if bar_idx < 4 else 0.19
            add_slice(L, bar_t, pl, pad_g)
            add_slice(R, bar_t, pr, pad_g)

        # Driving 8th-note / 16th-note Moog octave bass (enters bar 2 softly, full at bar 4!)
        if bar_idx >= 2 and not is_final_hold:
            for s in range(8):
                st = bar_t + s * (BEAT / 2.0)
                m = bass_m - 12 if (s % 2 == 0) else bass_m
                b = moog_bass(midi_to_hz(m), BEAT * 0.55)
                bg = 0.24 if bar_idx < 4 else 0.46
                add_slice(L, st, b, bg)
                add_slice(R, st, b, bg)
        elif is_final_hold:
            b = moog_bass(midi_to_hz(bass_m - 12), 2.4)
            add_slice(L, bar_t, b, 0.48)
            add_slice(R, bar_t, b, 0.48)

        # Sparkling 9-bit / 8-bit pulse arpeggio!
        arp_notes = notes + [notes[1] + 12, notes[0] + 12]
        n_steps = 8 if is_final_hold else 16
        for s in range(n_steps):
            st = bar_t + s * STEP
            nm = arp_notes[s % len(arp_notes)]
            sq = pulse_chip(midi_to_hz(nm), STEP * 1.45, duty=0.25 if bar_idx % 2 == 0 else 0.5)
            pan = 0.35 + 0.30 * math.sin(s * 0.8)
            ag = 0.15 if bar_idx < 4 else 0.19
            if is_final_hold:
                ag *= (1.0 - s / n_steps)
            add_slice(L, st, sq, ag * (1.0 - pan * 0.4))
            add_slice(R, st, sq, ag * (0.6 + pan * 0.4))

        # 1985 Linndrum / Gated Snare beat (drops cleanly at Bar 4 = ~8.7s!)
        if 4 <= bar_idx < len(chords) - 1:
            for beat_i in range(4):
                bt = bar_t + beat_i * BEAT
                if beat_i in (0, 2):
                    add_slice(L, bt, kick, 0.62)
                    add_slice(R, bt, kick, 0.62)
                if beat_i in (1, 3):
                    add_slice(L, bt, snare, 0.54)
                    add_slice(R, bt, snare, 0.54)
                # Crisp 8th hi-hats
                add_slice(L, bt, chh, 0.32)
                add_slice(R, bt, chh, 0.38)
                add_slice(L, bt + BEAT * 0.5, ohh if beat_i == 3 else chh, 0.36)
                add_slice(R, bt + BEAT * 0.5, ohh if beat_i == 3 else chh, 0.30)
            # Classic 80s snare pickup fill at bar 3, 7, 11, 15, 17
            if bar_idx in (7, 11, 15, 17):
                add_slice(L, bar_t + 3.5 * BEAT, snare, 0.48)
                add_slice(R, bar_t + 3.5 * BEAT, snare, 0.48)
                add_slice(L, bar_t + 3.75 * BEAT, snare, 0.54)
                add_slice(R, bar_t + 3.75 * BEAT, snare, 0.54)
        elif bar_idx == 3:
            # Intro riser snare roll into the Shot 2 Drop!
            for k_idx, frac in enumerate([2.5, 3.0, 3.25, 3.5, 3.75]):
                g = 0.24 + 0.08 * k_idx
                add_slice(L, bar_t + frac * BEAT, snare, g)
                add_slice(R, bar_t + frac * BEAT, snare, g)
        elif is_final_hold:
            # Final crash boom on the D-Major Picardy chord
            add_slice(L, bar_t, kick, 0.72)
            add_slice(R, bar_t, kick, 0.72)

    # Memorable 8-bit chiptune lead motif during Shot 3 (Bars 8..11) and Finale (Bars 16..18)
    melody = [
        # (bar_float, midi, dur_beats)
        (8.0, 74, 0.75), (8.75, 77, 0.75), (9.5, 81, 1.0), (10.5, 79, 0.5),
        (11.0, 77, 0.75), (11.75, 76, 0.75), (12.5, 74, 1.25),
        (16.0, 74, 0.75), (16.75, 77, 0.75), (17.5, 79, 0.75), (18.25, 81, 1.25),
        (18.75, 86, 1.75),
    ]
    for bar_f, m, db in melody:
        t0 = 0.45 + bar_f * 4.0 * BEAT
        lead = pulse_chip(midi_to_hz(m), db * BEAT, duty=0.25)
        add_slice(L, t0, lead, 0.25)
        add_slice(R, t0 + 0.018, lead, 0.23)  # lush stereo delay echo!

    # Gentle fade-in (0.2s) and warm tape fade-out (43.5s..44.8s)
    fin = int(0.2 * SR)
    L[:fin] *= np.linspace(0.0, 1.0, fin)
    R[:fin] *= np.linspace(0.0, 1.0, fin)
    fout0 = int(43.2 * SR)
    fout1 = int(44.9 * SR)
    fade = np.linspace(1.0, 0.0, fout1 - fout0) ** 1.6
    L[fout0:fout1] *= fade
    R[fout0:fout1] *= fade
    L[fout1:] = 0.0
    R[fout1:] = 0.0

    # Gentle analog tape soft-saturation
    L = np.tanh(L * 1.15) * 0.85
    R = np.tanh(R * 1.15) * 0.85
    return L, R


def synth_voiceover(tmp_dir: Path) -> Path:
    """Render crystal-clear British female commercial VO via neural edge-tts (en-GB-SoniaNeural)."""
    cues = [
        (1.4,  "Nineteen eighty-five never really ended. Introducing the Joki Entertainment System."),
        (9.2,  "Under the hood: real 6502 and Z80 silicon, working side by side."),
        (18.1, "Five hundred and twelve brilliant nine-bit colours, crisp digital HDMI output, and wireless Bluetooth control."),
        (27.0, "Snap in your real 72-pin NES and 50-pin Master System cartridges, through modular USB-C docks."),
        (36.2, "Real silicon, real cartridges, built for the future of eight-bit. The Joki Entertainment System."),
    ]
    voice_buf = np.zeros(N, dtype=np.float64)

    for idx, (start_s, text) in enumerate(cues):
        mp3 = tmp_dir / f"cue_{idx}.mp3"
        wav = tmp_dir / f"cue_{idx}.wav"
        subprocess.run(
            [
                "uvx", "edge-tts",
                "--voice", "en-GB-SoniaNeural",
                "--rate=+8%",
                "--text", text,
                "--write-media", str(mp3),
            ],
            check=True,
        )
        # Keep vocal clarity crisp & upfront (clean studio broadcast presence, NO muffled lowpass!)
        subprocess.run(
            [
                "ffmpeg", "-y", "-loglevel", "error", "-i", str(mp3),
                "-af",
                "highpass=f=95,lowpass=f=13500,"
                "equalizer=f=260:t=q:w=1.2:g=1.5,"
                "equalizer=f=3200:t=q:w=1.3:g=3.0,"
                "acompressor=threshold=-18dB:ratio=3.0:attack=5:release=70,"
                "loudnorm=I=-14:TP=-1.5:LRA=7",
                "-ac", "1", "-ar", str(SR), "-sample_fmt", "s16", str(wav),
            ],
            check=True,
        )
        with wave.open(str(wav), "rb") as wf:
            raw = np.frombuffer(wf.readframes(wf.getnframes()), dtype=np.int16).astype(np.float64) / 32768.0
        add_slice(voice_buf, start_s, raw, 1.0)
        end_s = start_s + len(raw) / SR
        print(f"Cue {idx} @ {start_s:4.1f}s -> {end_s:4.1f}s ({len(raw)/SR:.2f}s): {text}")

    out_voice = tmp_dir / "voice.wav"
    write_wav_stereo(out_voice, voice_buf, voice_buf)
    return out_voice


def main() -> int:
    tmp_dir = Path("/tmp/jes_promo_audio")
    tmp_dir.mkdir(parents=True, exist_ok=True)
    music_l, music_r = build_music()
    raw_music = tmp_dir / "music.wav"
    write_wav_stereo(raw_music, music_l, music_r)

    # Carve a clean vocal-presence pocket out of the synth music bed so every syllable cuts through!
    pocket_music = tmp_dir / "music_pocket.wav"
    subprocess.run(
        [
            "ffmpeg", "-y", "-loglevel", "error", "-i", str(raw_music),
            "-af",
            "equalizer=f=2400:t=q:w=0.9:g=-4.5,"
            "lowpass=f=9500",
            "-ar", str(SR), "-ac", "2", "-sample_fmt", "s16", str(pocket_music),
        ],
        check=True,
    )
    with wave.open(str(pocket_music), "rb") as wf:
        mraw = np.frombuffer(wf.readframes(wf.getnframes()), dtype=np.int16).astype(np.float64) / 32768.0
    music_l = mraw[0::2]
    music_r = mraw[1::2]

    voice_path = synth_voiceover(tmp_dir)
    with wave.open(str(voice_path), "rb") as wf:
        vraw = np.frombuffer(wf.readframes(wf.getnframes()), dtype=np.int16).astype(np.float64) / 32768.0
    v_mono = vraw[0::2]

    # Deep, smooth O(N) broadcast sidechain ducking + much quieter music bed (~12 dB below VO!)
    env = np.abs(v_mono)
    win = int(0.32 * SR)
    pad = win // 2
    padded = np.pad(env, (pad, win - pad), mode="constant")
    csum = np.cumsum(padded, dtype=np.float64)
    smooth_env = (csum[win:] - csum[:-win]) / float(win)
    speech_active = np.clip(smooth_env * 24.0, 0.0, 1.0)
    # Music rests gently at 0.30 in pauses and ducks smoothly down to 0.09 underneath narration!
    music_gain = 0.30 - 0.21 * speech_active

    mix_l = music_l * music_gain + v_mono * 1.15
    mix_r = music_r * music_gain + v_mono * 1.15

    out_master = Path("promo/jes_1985_soundtrack.wav")
    write_wav_stereo(out_master, mix_l, mix_r)

    # Clean broadcast final loudness normalization
    master_final = Path("promo/jes_1985_soundtrack_master.wav")
    subprocess.run(
        [
            "ffmpeg", "-y", "-loglevel", "error", "-i", str(out_master),
            "-af", "highpass=f=35,lowpass=f=13500,loudnorm=I=-15:TP=-1.5:LRA=8",
            "-ar", str(SR), "-ac", "2", str(master_final),
        ],
        check=True,
    )
    master_final.replace(out_master)
    print(f"Mastered 45.0s British-female VO + balanced synth mix -> {out_master} ({out_master.stat().st_size:,} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
