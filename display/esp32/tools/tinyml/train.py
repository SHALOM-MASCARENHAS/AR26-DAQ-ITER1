#!/usr/bin/env python3
"""
ARION GRAPHS predictor: trains the TinyML model and writes src/p3c_model.inc (weights + a test vector).

What it learns: from the last 0.9 s (10 samples at 10 Hz) of SPEED, THROTTLE, BRAKE, RPM, G LAT, G LONG,
predict the CHANGE of SPEED, THROTTLE, BRAKE, RPM at 0.25, 0.5 ... 2.0 s ahead (8 horizons), plus the
residual standard deviation of every output (drawn as the +-1.5 sd cone on the display).
Model: MLP 60 -> 24 (ReLU) -> 32, 2,264 float weights (~9 KB flash), ~2,200 multiply-adds per run.

Inputs (one or more CSV files):
  * DAQ / display SD logs (session CSV, 50 Hz): columns t_ms, speed_kmh, tps_pct, bps_front_kpa, rpm, ax_g, ay_g.
    Lines starting with '#' are skipped; empty fields = not available (windows touching them are dropped).
    G LAT = -ay_g (ISO 8855 +y = left; the display shows a right turn as +), G LONG = ax_g, BRAKE bar = kPa / 100.
  * the host SIM dump (t, spd, tps, brk, rpm, glat, glong), used for the shipped demo model.
Download the logs with PIT SYNC, then:   python3 tools/tinyml/train.py logs/*.csv
Then run tools/assemble.sh and build. Needs numpy + scikit-learn (PC only, nothing runs on the car).
"""
import argparse, csv, math, os, sys
import numpy as np

SC = np.array([150, 100, 100, 12000, 1.5, 1.5], dtype=np.float64)    # input / output normalisation
HZ_IN, N_LAG = 10, 10                                                 # 10 samples at 10 Hz = last 0.9 s
H_S = [0.25, 0.5, 0.75, 1.0, 1.25, 1.5, 1.75, 2.0]                    # horizons
GRID_MS = 20                                                          # resample everything to 50 Hz

def load(path):
    """-> list of continuous segments, each an [n, 6] array on a 20 ms grid (spd, tps, brk, rpm, glat, glong)."""
    rows = [l for l in open(path, newline='') if not l.startswith('#')]
    rd = csv.DictReader(rows)
    f = rd.fieldnames or []
    if 'speed_kmh' in f:      # SD session log
        get = lambda r: (r['t_ms'], r['speed_kmh'], r['tps_pct'], r['bps_front_kpa'], r['rpm'], r['ay_g'], r['ax_g'])
        conv = lambda v: (v[0], v[1], v[2], v[3] / 100.0, v[4], -v[5], v[6])
    elif 'spd' in f:          # host SIM dump
        get = lambda r: (r['t'], r['spd'], r['tps'], r['brk'], r['rpm'], r['glat'], r['glong'])
        conv = lambda v: v
    else:
        sys.exit('%s: unknown CSV columns %s' % (path, f[:8]))
    T, X = [], []
    for r in rd:
        try:
            v = [float(s) if s not in ('', None) else math.nan for s in get(r)]
        except (KeyError, ValueError):
            continue
        v = conv(v)
        T.append(v[0]); X.append(v[1:])
    T = np.array(T); X = np.array(X)
    segs, s0 = [], 0
    bad = np.isnan(X).any(1)
    for i in range(1, len(T) + 1):              # split on gaps > 100 ms, time going back, or missing fields
        if i == len(T) or T[i] - T[i - 1] > 100 or T[i] <= T[i - 1] or bad[i]:
            seg = slice(s0, i)
            if i - s0 > 200 and not bad[s0:i].any():
                t = T[seg]; g = np.arange(t[0], t[-1], GRID_MS)
                segs.append(np.stack([np.interp(g, t, X[seg][:, c]) for c in range(6)], 1))
            s0 = i + 1 if i < len(T) and bad[i] else i
    return segs

def windows(seg):
    step_in = 1000 // HZ_IN // GRID_MS                      # 5 grid rows per input sample
    lags = [-(N_LAG - 1 - k) * step_in for k in range(N_LAG)]   # oldest first
    hz = [int(round(h * 1000 / GRID_MS)) for h in H_S]
    x6 = seg / SC
    idx = np.arange(-lags[0], len(seg) - hz[-1], 2)
    if not len(idx): return None, None
    X = np.concatenate([x6[idx + l] for l in lags], 1)                       # [n, 60] channel-minor
    cur = x6[idx][:, :4]
    Y = np.stack([x6[idx + h][:, :4] - cur for h in hz], 2).reshape(len(idx), 32)   # [n, 4, 8] -> channel-major
    return X, Y

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('csv', nargs='+'); ap.add_argument('--out', default=os.path.join(os.path.dirname(__file__), '../../src/p3c_model.inc'))
    ap.add_argument('--label', default=None, help='text stored in the model (default: file names)')
    a = ap.parse_args()
    from sklearn.neural_network import MLPRegressor
    Xs, Ys = [], []
    for p in a.csv:
        for s in load(p):
            X, Y = windows(s)
            if X is not None: Xs.append(X); Ys.append(Y)
    if not Xs: sys.exit('no usable data (need continuous runs > 4 s with all 6 channels)')
    X = np.concatenate(Xs); Y = np.concatenate(Ys)
    n = len(X); tr = int(n * 0.8)                 # time-ordered split: test = the last 20 % (no leakage)
    rng = np.random.default_rng(1)
    m = MLPRegressor(hidden_layer_sizes=(24,), activation='relu', max_iter=400, early_stopping=True, random_state=1, alpha=1e-4)
    m.fit(X[:tr] + rng.normal(0, 0.01, X[:tr].shape), Y[:tr])   # sensor-noise augmentation
    res = m.predict(X[tr:]) - Y[tr:]
    sd = res.std(0); base = Y[tr:].std(0)
    names = ['SPEED km/h', 'THROTTLE %', 'BRAKE bar', 'RPM']
    print('%d windows (%d train / %d test)' % (n, tr, n - tr))
    for c in range(4):
        print('%-11s error sd 0.5/1/2 s: %7.2f %7.2f %7.2f   (hold-value baseline at 2 s: %.2f)' %
              (names[c], sd[c * 8 + 1] * SC[c], sd[c * 8 + 3] * SC[c], sd[c * 8 + 7] * SC[c], base[c * 8 + 7] * SC[c]))
    W1, W2 = m.coefs_; b1, b2 = m.intercepts_
    xt = X[tr + (n - tr) // 2]; yt = m.predict(xt[None])[0]       # test vector: the C code must reproduce this
    label = a.label or ' '.join(os.path.basename(p) for p in a.csv)[:60]
    def flit(x):                                             # C float literal: "0.0f", "-1.25f", "3e-05f"
        t = '%.8g' % x
        return (t if ('.' in t or 'e' in t) else t + '.0') + 'f'
    def arr(name, v):
        v = np.where(np.abs(v) < 1e-30, 0.0, v)             # float32 has no room for denormal junk
        return 'static const float %s[%d] = {\n  %s};\n' % (name, v.size, ',\n  '.join(
            ', '.join(flit(x) for x in v.ravel()[i:i + 8]) for i in range(0, v.size, 8)))
    with open(a.out, 'w') as f:
        f.write('// AUTO-GENERATED by tools/tinyml/train.py - do not edit. GRAPHS predictor weights (MLP 60-24-32).\n')
        f.write('// Trained on: %s (%d windows). Error sd at 2 s: speed %.1f km/h, throttle %.1f %%, brake %.1f bar, rpm %.0f.\n' %
                (label, n, sd[7] * SC[0], sd[15] * SC[1], sd[23] * SC[2], sd[31] * SC[3]))
        f.write('static constexpr int PM_NI = 60, PM_NH = 24, PM_NO = 32;\n')
        f.write('static const char PM_LABEL[] = "%s";\n' % label.replace('"', "'"))
        f.write(arr('PM_W1', W1) + arr('PM_B1', b1) + arr('PM_W2', W2) + arr('PM_B2', b2) + arr('PM_SD', sd))
        f.write(arr('PM_TEST_X', xt) + arr('PM_TEST_Y', yt))
    print('wrote', os.path.normpath(a.out), '-', W1.size + b1.size + W2.size + b2.size, 'parameters')

if __name__ == '__main__':
    main()
