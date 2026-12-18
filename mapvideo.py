import cv2, numpy as np, glob, json, sys
fs = sorted(glob.glob("photos/frames/*.jpg"))
def load(i): return cv2.imread(fs[i])
def lum(img):   # brightness of LED light: green-dominant, saturating
    b, g, r = [img[:, :, k].astype(np.float32) for k in range(3)]
    ge = cv2.GaussianBlur(g - (r + b) / 2, (0, 0), 6.0)          # green glow marks where LED light is
    L = cv2.GaussianBlur(g * 0.6 + b * 0.2 + r * 0.2, (0, 0), 2.0)
    L[ge < 25] = 0
    L[:420] = 0; L[1150:] = 0
    return L
def peaks(L, thr, mind):
    k = cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (mind, mind))
    mx = cv2.dilate(L, k)
    ys, xs = np.where((L >= mx) & (L > thr))
    return np.stack([xs, ys], 1).astype(np.float32)

if __name__ == "__main__":
    ref = load(30)
    L = lum(ref)
    # restrict to the board: bounding box of the very bright area
    ys, xs = np.where(L > 120)
    print("bright bbox", xs.min(), xs.max(), ys.min(), ys.max())
    p = peaks(L, 120, 15)
    print("peaks", len(p))
    vis = ref.copy()
    for x, y in p: cv2.circle(vis, (int(x), int(y)), 4, (0, 0, 255), 1)
    x0, x1, y0, y1 = xs.min() - 20, xs.max() + 20, ys.min() - 20, ys.max() + 20
    cv2.imwrite("photos/ref_peaks.png", cv2.resize(vis[y0:y1, x0:x1], None, fx=2, fy=2))
    np.save("photos/ref_peaks.npy", p)

def fit_grid(p, L):
    v = L[p[:, 1].astype(int), p[:, 0].astype(int)]
    q = p[v > 200]
    # drop stragglers: keep points that have >=3 neighbours within 1.6 * median nearest distance
    d = np.linalg.norm(q[:, None] - q[None], axis=2); np.fill_diagonal(d, 1e9)
    nn = np.median(d.min(1)); q = q[(d < 1.7 * nn).sum(1) >= 3]
    s, df = q[:, 0] + q[:, 1], q[:, 0] - q[:, 1]
    corners = np.float32([q[s.argmin()], q[df.argmax()], q[s.argmax()], q[df.argmin()]])   # TL, TR, BR, BL
    H = cv2.getPerspectiveTransform(np.float32([[0, 0], [15, 0], [15, 14], [0, 14]]), corners)
    for _ in range(3):
        uv = cv2.perspectiveTransform(q[None], np.linalg.inv(H))[0]
        r = np.round(uv)
        ok = (np.abs(uv - r).max(1) < 0.35) & (r[:, 0] >= 0) & (r[:, 0] <= 15) & (r[:, 1] >= 0) & (r[:, 1] <= 14)
        H, _ = cv2.findHomography(r[ok].astype(np.float32), q[ok])
    cells = {(int(a), int(b)) for a, b in r[ok]}
    return H, len(q), int(ok.sum()), len(cells)

def grid_pts(H, off):
    g = np.float32([[x + off[0], y + off[1]] for y in range(15) for x in range(16)])
    return cv2.perspectiveTransform(g[None], H)[0]

def analyse():
    ref_i = 30
    Lr = lum(load(ref_i))
    H, nq, nok, ncell = fit_grid(peaks(Lr, 120, 15), Lr)
    print("grid fit: candidates", nq, "matched", nok, "distinct cells", ncell)
    Hi = np.linalg.inv(H)
    n = len(fs); offs = np.zeros((n, 2)); lit = np.zeros((n, 240), bool); val = np.zeros((n, 240))
    def step(i, o):
        L = lum(load(i))
        p = peaks(L, 150, 15)
        if len(p) >= 3:
            uv = cv2.perspectiveTransform(p[None], Hi)[0] - o
            res = uv - np.round(uv)
            o = o + np.median(res, 0)
        pts = grid_pts(H, o)
        xs = np.clip(pts[:, 0].round().astype(int), 0, L.shape[1] - 1); ys = np.clip(pts[:, 1].round().astype(int), 0, L.shape[0] - 1)
        v = cv2.GaussianBlur(L, (0, 0), 1.5)[ys, xs]
        return o, v
    o = np.zeros(2)
    for i in range(ref_i, n): o, val[i] = step(i, o); offs[i] = o
    o = np.zeros(2)
    for i in range(ref_i - 1, -1, -1): o, val[i] = step(i, o); offs[i] = o
    lit = val > 170
    np.save("photos/val.npy", val); np.save("photos/offs.npy", offs)
    cnt = lit.sum(1)
    print("lit counts:", cnt.tolist())
    print("max |offset| (grid units):", np.abs(offs).max(0))
    return H, offs, val, lit

if __name__ == "__main__" and len(sys.argv) > 1:
    analyse()
