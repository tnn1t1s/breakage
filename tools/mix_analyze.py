#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Production Mix Engineer Audio Analyzer for FM-1 / Volt 2 recordings.

Computes deep mixing/mastering diagnostics tailored for jungle / drum & bass:
  - True peak (4x oversampled), sample peak, RMS, K-weighted LUFS estimate, Crest Factor, L/R skew, DC offset
  - Click / clipping / dropout detector
  - 8-band linear + IEC 61672 A-weighted perceived spectral balance (with explicit 400-800 Hz Mud/Box band!)
  - Exact harmonic peaks (sub fundamentals + upper narrowband tonal spikes)
  - Band-by-band Stereo Correlation, Mid/Side ratio (dB), Mono Sum Loss, and Breathing/Modulation Depth
  - Optional A/B comparison against a baseline mix_report.json (--compare)
  - High-resolution 4-panel visual diagnostic PNG

Usage:
    uv run --offline --with numpy --with soundfile --with pillow python tools/mix_analyze.py IN.wav OUT_DIR [--bpm 164] [--compare PREV.json]
"""
import argparse
import json
import pathlib

import numpy as np
import soundfile as sf
from PIL import Image, ImageDraw, ImageFont

BANDS = [
    ("Sub",        20,    60),
    ("Bass",       60,    150),
    ("Low-Mid",    150,   400),
    ("Mud/Box",    400,   800),
    ("Upper-Mid",  800,   2000),
    ("Presence",   2000,  4500),
    ("Brilliance", 4500,  10000),
    ("Air",        10000, 20000),
]


def db(x, floor=-120.0):
    return float(20.0 * np.log10(max(float(x), 10.0 ** (floor / 20.0))))


def a_weight_gain(f):
    """IEC 61672 A-weighting linear amplitude gain for frequency array f (Hz)."""
    f2 = f ** 2
    num = (12194.0 ** 2) * (f2 ** 2)
    den = (f2 + 20.6 ** 2) * np.sqrt((f2 + 107.7 ** 2) * (f2 + 737.9 ** 2)) * (f2 + 12194.0 ** 2)
    # Normalize to 1.0 at 1000 Hz
    ra = num / (den + 1e-30)
    f1k = 1000.0 ** 2
    ra1k = (12194.0 ** 2 * f1k ** 2) / ((f1k + 20.6 ** 2) * np.sqrt((f1k + 107.7 ** 2) * (f1k + 737.9 ** 2)) * (f1k + 12194.0 ** 2))
    return ra / ra1k


def true_peak_4x(x):
    n = len(x)
    bs = 16384
    tp = 0.0
    for i in range(0, n, bs):
        seg = x[i:i + bs]
        if len(seg) < 64:
            tp = max(tp, float(np.max(np.abs(seg))))
            continue
        X = np.fft.rfft(seg, axis=0)
        m = len(seg)
        pad = np.zeros((m * 2 + 1, seg.shape[1]), dtype=np.complex128)
        pad[:len(X)] = X
        up = np.fft.irfft(pad, n=m * 4, axis=0) * 4.0
        tp = max(tp, float(np.max(np.abs(up))))
    return tp


def k_weight_approx(x, sr):
    n = len(x)
    f = np.fft.rfftfreq(n, 1.0 / sr)
    hpf = (f ** 2) / (f ** 2 + 38.0 ** 2 + 1e-12)
    shelf = 1.0 + 0.585 * (f ** 2) / (f ** 2 + 1500.0 ** 2 + 1e-12)
    W = (hpf * shelf)[:, None]
    X = np.fft.rfft(x, axis=0) * W
    y = np.fft.irfft(X, n=n, axis=0)
    ms = np.mean(y ** 2, axis=0)
    return float(-0.691 + 10.0 * np.log10(max(float(np.sum(ms)), 1e-12)))


def bandpass_fft(x, sr, f_lo, f_hi):
    n = len(x)
    f = np.fft.rfftfreq(n, 1.0 / sr)
    X = np.fft.rfft(x, axis=0)
    mask = ((f >= f_lo) & (f < f_hi))[:, None]
    return np.fft.irfft(X * mask, n=n, axis=0)


def analyze(wav_path, out_dir, expected_bpm=None, compare_path=None):
    out_dir = pathlib.Path(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    x, sr = sf.read(wav_path)
    if x.ndim == 1:
        x = np.stack([x, x], axis=1)
    x = x.astype(np.float64)
    n = len(x)
    dur = n / sr

    L, R = x[:, 0], x[:, 1]
    M = 0.5 * (L + R)
    S = 0.5 * (L - R)

    pk_l, pk_r = float(np.max(np.abs(L))), float(np.max(np.abs(R)))
    tp = true_peak_4x(x)
    rms_l, rms_r = float(np.sqrt(np.mean(L ** 2))), float(np.sqrt(np.mean(R ** 2)))
    rms_tot = float(np.sqrt(0.5 * (rms_l ** 2 + rms_r ** 2)))
    crest_db = db(max(pk_l, pk_r)) - db(rms_tot)
    lufs = k_weight_approx(x, sr)
    dc_l, dc_r = float(np.mean(L)), float(np.mean(R))
    lr_skew_db = db(rms_l) - db(rms_r)
    corr_all = float(np.corrcoef(L, R)[0, 1]) if rms_l > 1e-9 and rms_r > 1e-9 else 0.0
    ms_ratio_db = db(np.sqrt(np.mean(S ** 2))) - db(np.sqrt(np.mean(M ** 2)))

    hop400 = int(sr * 0.4)
    st_rms = np.array([db(np.sqrt(np.mean(x[i:i + hop400] ** 2))) for i in range(0, n - hop400, hop400 // 2)])
    lra_db = float(np.percentile(st_rms, 95) - np.percentile(st_rms, 10))
    st_min, st_max = float(st_rms.min()), float(st_rms.max())

    clipped = int(np.sum(np.abs(x) >= 0.995))
    near_clip = int(np.sum(np.abs(x) >= 0.95))
    hop50 = int(sr * 0.05)
    w50 = np.array([np.sqrt(np.mean(x[i:i + hop50] ** 2)) for i in range(0, n - hop50, hop50)])
    dropouts = int(np.sum(w50 < rms_tot * 0.05))
    clicks = int(np.sum(np.abs(np.diff(x, axis=0)) > max(0.35, max(pk_l, pk_r) * 0.85)))

    def avg_psd(sig, nfft=8192):
        hop = nfft // 2
        win = np.hanning(nfft)
        wsum = np.sum(win ** 2)
        acc = np.zeros(nfft // 2 + 1)
        cnt = 0
        for i in range(0, len(sig) - nfft, hop):
            sp = np.abs(np.fft.rfft(sig[i:i + nfft] * win)) ** 2 / wsum
            acc += sp
            cnt += 1
        return np.fft.rfftfreq(nfft, 1.0 / sr), acc / max(cnt, 1)

    freqs, psd_l = avg_psd(L, 8192)
    _, psd_r = avg_psd(R, 8192)
    _, psd_m = avg_psd(M, 8192)
    _, psd_s = avg_psd(S, 8192)
    psd_tot = 0.5 * (psd_l + psd_r)
    aw2 = a_weight_gain(freqs) ** 2
    psd_aw = psd_tot * aw2
    f_hi, psd_sub = avg_psd(M, 32768)

    tot_energy = float(np.sum(psd_tot[(freqs >= 20) & (freqs < 20000)])) + 1e-18
    tot_aw_energy = float(np.sum(psd_aw[(freqs >= 20) & (freqs < 20000)])) + 1e-18
    band_stats = []
    for name, lo, hi in BANDS:
        bx = bandpass_fft(x, sr, lo, hi)
        bL, bR = bx[:, 0], bx[:, 1]
        bM, bS = 0.5 * (bL + bR), 0.5 * (bL - bR)
        eL, eR = float(np.mean(bL ** 2)), float(np.mean(bR ** 2))
        eM, eS = float(np.mean(bM ** 2)), float(np.mean(bS ** 2))
        b_rms = np.sqrt(0.5 * (eL + eR))
        b_pk = float(np.max(np.abs(bx)))
        b_corr = float(np.corrcoef(bL, bR)[0, 1]) if eL > 1e-15 and eR > 1e-15 else 0.0
        b_ms = db(np.sqrt(eS)) - db(np.sqrt(eM))
        mono_loss = db(np.sqrt(eM)) - db(b_rms)
        mask = (freqs >= lo) & (freqs < hi)
        pct = float(100.0 * np.sum(psd_tot[mask]) / tot_energy)
        aw_pct = float(100.0 * np.sum(psd_aw[mask]) / tot_aw_energy)
        b_env = np.array([db(np.sqrt(np.mean(bx[i:i + hop50] ** 2))) for i in range(0, n - hop50, hop50)])
        mod_depth = float(np.percentile(b_env, 90) - np.percentile(b_env, 10))
        band_stats.append({
            "band": name, "hz": f"{lo}-{hi}",
            "rms_dbfs": round(db(b_rms), 2),
            "rel_to_full_db": round(db(b_rms) - db(rms_tot), 2),
            "energy_pct": round(pct, 2),
            "perceived_a_pct": round(aw_pct, 2),
            "crest_db": round(db(b_pk) - db(b_rms), 2),
            "corr": round(b_corr, 3),
            "side_vs_mid_db": round(b_ms, 2),
            "mono_loss_db": round(mono_loss, 2),
            "mod_depth_db": round(mod_depth, 2),
        })

    def top_peaks(f_arr, p_arr, lo, hi, k=6, min_sep_hz=8.0):
        idx = np.where((f_arr >= lo) & (f_arr <= hi))[0]
        p_db = 10.0 * np.log10(p_arr[idx] + 1e-18)
        f_sub = f_arr[idx]
        out = []
        for oi in np.argsort(p_db)[::-1]:
            if oi < 2 or oi >= len(p_db) - 2:
                continue
            if not (p_db[oi] >= p_db[oi - 1] and p_db[oi] >= p_db[oi + 1]):
                continue
            if all(abs(f_sub[oi] - o["hz"]) >= min_sep_hz for o in out):
                w0, w1 = max(0, oi - 15), min(len(p_db), oi + 16)
                prom = float(p_db[oi] - np.median(p_db[w0:w1]))
                out.append({"hz": round(float(f_sub[oi]), 1), "db": round(float(p_db[oi]), 1), "prominence_db": round(prom, 1)})
                if len(out) >= k:
                    break
        return out

    sub_peaks = top_peaks(f_hi, psd_sub, 28, 140, k=6, min_sep_hz=6.0)
    hi_peaks = top_peaks(freqs, psd_tot, 1000, 10000, k=8, min_sep_hz=120.0)

    hop_e = sr // 200
    ne = n // hop_e
    env_m = np.sqrt(np.mean(M[:ne * hop_e].reshape(ne, hop_e) ** 2, axis=1))
    env_c = env_m - env_m.mean()
    lags = np.arange(40, 600)
    ac = np.array([np.dot(env_c[:-l], env_c[l:]) / (np.linalg.norm(env_c[:-l]) * np.linalg.norm(env_c[l:]) + 1e-12) for l in lags])
    beat_mask = (lags / 200.0 >= 0.30) & (lags / 200.0 <= 0.48)
    best_beat_lag = lags[beat_mask][int(np.argmax(ac[beat_mask]))] / 200.0
    bar_mask = (lags / 200.0 >= 1.20) & (lags / 200.0 <= 1.90)
    best_bar_lag = lags[bar_mask][int(np.argmax(ac[bar_mask]))] / 200.0
    measured_bpm = round(240.0 / best_bar_lag, 2)

    nfft_s = 1024
    hop_s = int(sr * 0.01)
    win_s = np.hanning(nfft_s)
    f_s = np.fft.rfftfreq(nfft_s, 1.0 / sr)
    spec_cols = []
    bleep_frames = 0
    bleep_max_prom = 0.0
    bmask = (f_s >= 1800) & (f_s <= 7000)
    for i in range(0, min(n, int(sr * 12.0)) - nfft_s, hop_s):
        sp = 20.0 * np.log10(np.abs(np.fft.rfft(M[i:i + nfft_s] * win_s)) + 1e-8)
        spec_cols.append(sp)
        bs_slice = sp[bmask]
        prom = float(np.max(bs_slice) - np.median(bs_slice))
        if prom > 24.0:
            bleep_frames += 1
            bleep_max_prom = max(bleep_max_prom, prom)

    # Render 4-panel dashboard PNG (1440x1020)
    W, H = 1440, 1020
    img = Image.new("RGB", (W, H), (14, 15, 19))
    draw = ImageDraw.Draw(img)
    try:
        f_title = ImageFont.truetype("/System/Library/Fonts/Supplemental/DIN Alternate Bold.ttf", 22)
        f_sm = ImageFont.truetype("/System/Library/Fonts/SFNSMono.ttf", 13)
    except OSError:
        f_title = f_sm = ImageFont.load_default()

    draw.text((24, 14), f"MIX ENGINEER AUDIT  /  {pathlib.Path(wav_path).name}  ({dur:.1f}s @ {sr}Hz, {measured_bpm} BPM)",
              font=f_title, fill=(242, 238, 230))
    hdr_stat = (f"TruePeak {db(tp):.2f} dBTP | Peak {db(max(pk_l,pk_r)):.2f} dBFS | RMS {db(rms_tot):.2f} dBFS | "
                f"LUFS ~{lufs:.1f} | Crest {crest_db:.1f} dB | L/R {lr_skew_db:+.2f} dB | Corr {corr_all:+.2f}")
    draw.text((24, 44), hdr_stat, font=f_sm, fill=(242, 168, 102))

    # Panel A: Waveform
    ax0, ay0, aw, ah = 24, 76, 680, 270
    draw.rectangle([ax0, ay0, ax0 + aw, ay0 + ah], fill=(20, 22, 27), outline=(55, 58, 66))
    draw.text((ax0 + 8, ay0 + 6), "WAVEFORM (0..10s, L=amber R=teal)", font=f_sm, fill=(170, 174, 184))
    n10 = min(n, int(10.0 * sr))
    step = max(1, n10 // aw)
    cy = ay0 + ah // 2 + 8
    scale_y = (ah - 38) * 0.45 / max(pk_l, pk_r, 0.01)
    draw.line([ax0, cy, ax0 + aw, cy], fill=(45, 48, 56))
    for px in range(aw):
        s0 = px * step
        s1 = min(n10, s0 + step)
        if s1 <= s0:
            break
        draw.line([ax0 + px, int(cy - float(L[s0:s1].max()) * scale_y), ax0 + px, int(cy - float(L[s0:s1].min()) * scale_y)], fill=(242, 138, 90))
        draw.line([ax0 + px, int(cy - float(R[s0:s1].max()) * scale_y), ax0 + px, int(cy - float(R[s0:s1].min()) * scale_y)], fill=(76, 195, 182))

    # Panel B: Log Spectrogram
    bx0, by0, bw, bh = 728, 76, 688, 270
    draw.rectangle([bx0, by0, bx0 + bw, by0 + bh], fill=(20, 22, 27), outline=(55, 58, 66))
    Smat = np.array(spec_cols).T
    sp_h, sp_w = bh - 26, bw - 2
    log_f = np.geomspace(16000.0, 30.0, sp_h)
    f_idx = np.clip(np.round(log_f * nfft_s / sr).astype(int), 0, Smat.shape[0] - 1)
    t_idx = np.linspace(0, Smat.shape[1] - 1, sp_w).astype(int)
    G = Smat[np.ix_(f_idx, t_idx)]
    hi_g = float(np.percentile(G, 99.2))
    lo_g = hi_g - 65.0
    gn = np.clip((G - lo_g) / (hi_g - lo_g), 0.0, 1.0)
    rgb = np.zeros((sp_h, sp_w, 3), dtype=np.uint8)
    rgb[:, :, 0] = np.clip(gn * 1.6, 0, 1) * 255
    rgb[:, :, 1] = np.clip((gn - 0.35) * 1.5, 0, 1) * 240
    rgb[:, :, 2] = np.clip(np.sin(gn * np.pi) * 0.7 + np.clip((gn - 0.75) * 4, 0, 1), 0, 1) * 220
    img.paste(Image.fromarray(rgb), (bx0 + 1, by0 + 25))
    draw.text((bx0 + 8, by0 + 6), "LOG SPECTROGRAM (0..12s, 30Hz..16kHz)", font=f_sm, fill=(170, 174, 184))
    for flab in (50, 100, 400, 800, 2000, 5000, 10000):
        ry = by0 + 25 + int(sp_h * (np.log(16000.0 / flab) / np.log(16000.0 / 30.0)))
        col = (242, 160, 90) if flab in (400, 800) else (65, 70, 80)
        draw.line([bx0 + 1, ry, bx0 + bw - 1, ry], fill=col)
        draw.text((bx0 + 6, ry - 14), f"{flab}Hz" if flab < 1000 else f"{flab//1000}k", font=f_sm, fill=(235, 235, 240))

    # Panel C: Spectrum with 400-800 Hz Mud zone highlighted
    cx0, cy0, cw, ch = 24, 368, 840, 628
    draw.rectangle([cx0, cy0, cx0 + cw, cy0 + ch], fill=(20, 22, 27), outline=(55, 58, 66))
    draw.text((cx0 + 10, cy0 + 8), "SPECTRUM (20Hz..20kHz) | MID=white, SIDE=teal, 400-800Hz MUD ZONE shaded", font=f_sm, fill=(170, 174, 184))
    px0, py0, pw, ph = cx0 + 48, cy0 + 36, cw - 68, ch - 68
    gx_400 = px0 + int(pw * (np.log(400.0 / 20.0) / np.log(20000.0 / 20.0)))
    gx_800 = px0 + int(pw * (np.log(800.0 / 20.0) / np.log(20000.0 / 20.0)))
    draw.rectangle([gx_400, py0, gx_800, py0 + ph], fill=(42, 28, 26))

    m_db = 10.0 * np.log10(psd_m + 1e-18)
    s_db = 10.0 * np.log10(psd_s + 1e-18)
    valid = (freqs >= 20) & (freqs <= 20000)
    top_db = float(np.ceil(np.max(m_db[valid]) / 10.0) * 10.0)
    bot_db = top_db - 70.0
    for flab in (20, 43.7, 60, 100, 150, 400, 800, 1200, 2000, 4000, 10000, 16000):
        gx = px0 + int(pw * (np.log(flab / 20.0) / np.log(20000.0 / 20.0)))
        col = (150, 85, 50) if flab in (43.7, 400, 800) else (42, 45, 54)
        draw.line([gx, py0, gx, py0 + ph], fill=col)
        lbl = "F1" if flab == 43.7 else (f"{int(flab)}" if flab < 1000 else f"{int(flab)//1000}k")
        draw.text((gx - 10, py0 + ph + 6), lbl, font=f_sm, fill=(242, 160, 90) if flab in (43.7, 400, 800) else (140, 144, 154))
    for dval in range(int(bot_db), int(top_db) + 1, 10):
        gy = py0 + int(ph * (top_db - dval) / (top_db - bot_db))
        draw.line([px0, gy, px0 + pw, gy], fill=(38, 40, 48))
        draw.text((cx0 + 6, gy - 7), f"{dval:3d}", font=f_sm, fill=(130, 134, 144))

    def draw_curve(vals_db, color):
        pts = []
        for fi in np.where(valid)[0]:
            gx = px0 + int(pw * (np.log(freqs[fi] / 20.0) / np.log(20000.0 / 20.0)))
            gy = py0 + int(np.clip((top_db - vals_db[fi]) / (top_db - bot_db), 0.0, 1.0) * ph)
            pts.append((gx, gy))
        if len(pts) > 1:
            draw.line(pts, fill=color, width=2)

    draw_curve(s_db, (76, 195, 182))
    draw_curve(m_db, (242, 240, 234))

    # Panel D: 8-band Linear + A-Weighted Perceived Balance + Stereo + Breathing
    dx0, dy0, dw, dh = 888, 368, 528, 628
    draw.rectangle([dx0, dy0, dx0 + dw, dy0 + dh], fill=(20, 22, 27), outline=(55, 58, 66))
    draw.text((dx0 + 10, dy0 + 8), "8-BAND AUDIT (amber=Linear%, gold=A-Weighted Perceived%)", font=f_sm, fill=(170, 174, 184))
    y = dy0 + 38
    for b in band_stats:
        hi_col = (255, 130, 110) if b["band"] == "Mud/Box" else (235, 232, 226)
        draw.text((dx0 + 12, y), f"{b['band']:10s} ({b['hz']:>11s})", font=f_sm, fill=hi_col)
        draw.text((dx0 + 235, y), f"Lin {b['energy_pct']:4.1f}% | Perc(A) {b['perceived_a_pct']:4.1f}%", font=f_sm, fill=(255, 212, 92))
        bw_lin = int(min(1.0, b["energy_pct"] / 45.0) * 210)
        bw_aw = int(min(1.0, b["perceived_a_pct"] / 45.0) * 210)
        draw.rectangle([dx0 + 12, y + 18, dx0 + 222, y + 25], fill=(35, 38, 46))
        draw.rectangle([dx0 + 12, y + 18, dx0 + 12 + bw_lin, y + 25], fill=(242, 138, 90))
        draw.rectangle([dx0 + 12, y + 27, dx0 + 222, y + 34], fill=(35, 38, 46))
        draw.rectangle([dx0 + 12, y + 27, dx0 + 12 + bw_aw, y + 34], fill=(255, 212, 92))
        ccol = (76, 210, 160) if b["corr"] > 0.7 else ((242, 200, 90) if b["corr"] > 0.2 else (255, 95, 95))
        draw.text((dx0 + 235, y + 18), f"rel {b['rel_to_full_db']:+5.1f}dB | corr {b['corr']:+.2f}", font=f_sm, fill=ccol)
        draw.text((dx0 + 12, y + 39), f"mod {b['mod_depth_db']:4.1f}dB | crest {b['crest_db']:4.1f}dB | mono {b['mono_loss_db']:+.2f}dB",
                  font=f_sm, fill=(145, 150, 162))
        y += 72

    dash_path = out_dir / "mix_dashboard.png"
    img.save(dash_path)

    report = {
        "file": str(wav_path),
        "sr": sr, "duration_s": round(dur, 3),
        "measured_bpm": measured_bpm,
        "levels": {
            "true_peak_dbtp": round(db(tp), 2),
            "peak_l_dbfs": round(db(pk_l), 2),
            "peak_r_dbfs": round(db(pk_r), 2),
            "rms_dbfs": round(db(rms_tot), 2),
            "lufs_est": round(lufs, 2),
            "crest_factor_db": round(crest_db, 2),
            "lra_short_term_db": round(lra_db, 2),
            "lr_skew_db": round(lr_skew_db, 2),
        },
        "stereo": {"correlation": round(corr_all, 3), "side_vs_mid_db": round(ms_ratio_db, 2)},
        "integrity": {
            "clipped_samples": clipped,
            "dropout_windows_50ms": dropouts,
            "sharp_clicks": clicks,
            "narrowband_bleep_frames_10ms": bleep_frames,
            "narrowband_bleep_max_prom_db": round(bleep_max_prom, 1),
        },
        "bands": band_stats,
        "sub_peaks_hz": sub_peaks,
        "upper_peaks_hz": hi_peaks,
        "dashboard": str(dash_path),
    }

    if compare_path:
        prev = json.load(open(compare_path))
        p_bands = {b["band"]: b for b in prev.get("bands", [])}
        delta = {}
        for b in band_stats:
            pb = p_bands.get(b["band"])
            if pb:
                delta[b["band"]] = {
                    "rel_db_delta": round(b["rel_to_full_db"] - pb["rel_to_full_db"], 2),
                    "perceived_a_pct_delta": round(b["perceived_a_pct"] - pb.get("perceived_a_pct", 0), 2),
                    "mod_depth_db_delta": round(b["mod_depth_db"] - pb["mod_depth_db"], 2),
                }
        report["ab_delta_vs_prev"] = {
            "prev_file": prev.get("file"),
            "bleep_frames_delta": bleep_frames - prev.get("integrity", {}).get("narrowband_bleep_frames_10ms", 0),
            "bleep_max_prom_delta_db": round(bleep_max_prom - prev.get("integrity", {}).get("narrowband_bleep_max_prom_db", 0), 1),
            "bands": delta,
        }

    json.dump(report, open(out_dir / "mix_report.json", "w"), indent=2)
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("wav")
    ap.add_argument("out_dir")
    ap.add_argument("--bpm", type=float, default=None)
    ap.add_argument("--compare", default=None)
    a = ap.parse_args()
    analyze(a.wav, a.out_dir, a.bpm, a.compare)
