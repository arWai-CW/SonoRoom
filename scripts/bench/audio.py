#!/usr/bin/env python3
import numpy as np
from scipy.signal import correlate

RATE = 48000
TONES = (30, 40, 55, 80, 110, 160, 200)
MARKER_AT = RATE // 4
WARMUP = 3
TRIAL_SECONDS = 25


def stimulus():
    t = np.arange(RATE * TRIAL_SECONDS) / RATE
    wave = sum(0.035 * np.sin(2 * np.pi * f * t) for f in TONES)
    marker = np.random.default_rng(53).choice([-0.25, 0.25], 384) * np.hanning(384)
    for i in range(MARKER_AT, len(t), RATE):
        wave[i:i + len(marker)] += marker
    return wave.astype(np.float32)


def measure(reference, captured):
    if reference.shape != captured.shape or len(reference) != RATE * TRIAL_SECONDS:
        raise ValueError("Unexpected capture length")
    marker = np.diff(reference[MARKER_AT:MARKER_AT + 384]).astype(np.float64)
    lags = []
    blocks = []
    strongest = 0.0
    for second in range(WARMUP, TRIAL_SECONDS - 1):
        start = second * RATE + MARKER_AT
        window = np.diff(captured[start:start + RATE // 2]).astype(np.float64)
        corr = correlate(window, marker, mode="valid")
        energy = correlate(window**2, np.ones(len(marker)), mode="valid")
        scores = corr / np.sqrt(np.maximum(energy * (marker @ marker), 1e-15))
        lag = int(np.argmax(scores))
        strongest = max(strongest, float(scores[lag]))
        if scores[lag] >= 0.35:
            lags.append(1000 * lag / RATE)
            offset = second * RATE + lag
            blocks.append(captured[offset + RATE // 2:offset + RATE])

    steady = captured[WARMUP * RATE:(TRIAL_SECONDS - 1) * RATE]
    rms = np.sqrt(np.mean(steady.reshape(-1, RATE // 100)**2, axis=1))
    received = np.median(rms) >= 0.002
    result = {
        "markers": len(lags),
        "expected_markers": TRIAL_SECONDS - WARMUP - 1,
        "strongest_marker_corr": round(strongest, 3),
        "received": bool(received),
        "median_ms": round(float(np.median(lags)), 2) if lags else None,
        "p95_ms": round(float(np.percentile(lags, 95)), 2) if lags else None,
        "quiet_10ms_pct": round(100 * float(np.mean(rms < np.median(rms) / 10)), 3)
        if received else None,
    }
    if blocks:
        window = np.hanning(RATE // 2)
        t = np.arange(len(window)) / RATE
        basis = np.exp(-2j * np.pi * np.outer(t, TONES))
        amplitudes = abs((np.array(blocks) * window) @ basis) * 2 / window.sum()
        gains = 20 * np.log10(np.maximum(np.median(amplitudes, axis=0), 1e-9) / 0.035)
        result["tone_db"] = dict(zip(TONES, np.round(gains, 2).tolist()))
    return result
