import numpy as np, sys
from sklearn.neural_network import MLPRegressor
d = np.genfromtxt('/tmp/cc2/sim.csv', delimiter=',', names=True)
sc = np.array([150, 100, 100, 12000, 1.5, 1.5], dtype=np.float32)
X6 = np.stack([d['spd'], d['tps'], d['brk'], d['rpm'], d['glat'], d['glong']], 1) / sc
H = [13, 25, 38, 50, 63, 75, 88, 100]            # 50 Hz rows -> 0.25 .. 2.0 s ahead
lags = list(range(-45, 1, 5))                     # 10 samples at 10 Hz (last 0.9 s)
idx = np.arange(45, len(X6) - 100, 2)
X = np.concatenate([X6[idx + l] for l in lags], 1)           # [n, 60], oldest first, channel-minor
cur = X6[idx][:, :4]
Y = np.concatenate([X6[idx + h][:, :4] - cur for h in H], 1)  # [n, 32] h-minor -> reorder channel-major
Y = Y.reshape(len(idx), len(H), 4).transpose(0, 2, 1).reshape(len(idx), 32)
n = len(idx); tr = int(n * 0.8)
rng = np.random.default_rng(1)
Xtr = X[:tr] + rng.normal(0, 0.01, X[:tr].shape)   # sensor-noise augmentation
m = MLPRegressor(hidden_layer_sizes=(24,), activation='relu', max_iter=400, early_stopping=True, random_state=1, alpha=1e-4)
m.fit(Xtr, Y[:tr])
res = m.predict(X[tr:]) - Y[tr:]
sd = res.std(0)
sdc = sd.reshape(4, 8)
names = ['SPEED km/h', 'THROTTLE %', 'BRAKE bar', 'RPM']
for c in range(4): print(names[c], 'err sd at 0.5/1/2 s:', ' '.join('%.2f' % (sdc[c, k] * sc[c]) for k in (1, 3, 7)))
# persistence baseline (no change)
bs = Y[tr:].std(0).reshape(4, 8)
for c in range(4): print(names[c], 'baseline (hold value) sd 2 s: %.2f' % (bs[c, 7] * sc[c]))
W1, W2 = m.coefs_; b1, b2 = m.intercepts_
def arr(name, a): return 'static const float %s[%d] = {%s};\n' % (name, a.size, ','.join('%.6ff' % v for v in a.ravel()))
with open('/tmp/w/host/pred_model.h', 'w') as f:
    f.write('// TinyML concept model: MLP 60-24-32, trained on SIM laps (train.py). Host concept only.\n')
    f.write('#define PM_NI 60\n#define PM_NH 24\n#define PM_NO 32\n')
    f.write(arr('pm_w1', W1) + arr('pm_b1', b1) + arr('pm_w2', W2) + arr('pm_b2', b2) + arr('pm_sd', sd))
print('params', W1.size + b1.size + W2.size + b2.size)
