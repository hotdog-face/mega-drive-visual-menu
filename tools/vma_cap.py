#!/usr/bin/env python3
"""vma_cap.py MAX FILE.vma ...: keep a .vma picture within MAX unique tiles by merging look-alike tiles.

Broadcast keeps two full-screen pictures in a 900-tile VRAM ring so the next one loads beside the one on
screen and swaps in a single frame; a picture over 450 tiles forced a black screen while it loaded.
Tiles are compared as they look (RGB through the palette each cell uses), clustered with k-means
weighted by how many cells use them, and every cell is pointed at its cluster's most typical tile.
The original is kept in ../full-orig/ (beside the kind folder) the first time."""
import os, struct, sys
import numpy as np

LEVELS = [0, 52, 87, 116, 144, 172, 206, 255]


# Broadcast lays its list rail (left RAIL columns), the top strip (TOP rows) and the bottom band (from
# row BAND) over the picture with a dark dither, so only the window between them shows the picture
# clearly. Tiles seen there stay exact; the merging happens under the dither. (src/th_broadcast.c)
RAIL, TOP, BAND = 18, 2, 23


def clear_cell(i, w):
    x, y = i % w, i // w
    return x >= RAIL and TOP <= y < BAND


def cap(path, limit):
    keep = os.path.join(os.path.dirname(os.path.dirname(path)), "full-orig", os.path.basename(path))
    b = open(keep if os.path.exists(keep) else path, "rb").read()      # always start from the original
    w, h, npal = b[4], b[5], b[6]
    n_cells = w * h
    pals = [[(LEVELS[(c >> 1) & 7], LEVELS[(c >> 5) & 7], LEVELS[(c >> 9) & 7])
             for c in struct.unpack(">16H", b[8 + p * 32:40 + p * 32])] for p in range(3)]
    tmap = list(struct.unpack(f">{n_cells}H", b[104:104 + n_cells * 2]))
    tiles = b[104 + n_cells * 2:]
    nt = len(tiles) // 32
    if nt <= limit:
        return nt, nt
    px = np.frombuffer(tiles, np.uint8).reshape(nt, 8, 4)
    idx = np.stack([px >> 4, px & 15], -1).reshape(nt, 64)           # palette index per pixel
    units, uses = {}, {}
    for m in tmap:
        key = (m & 0x7FF, (m >> 13) & 3)
        uses[key] = uses.get(key, 0) + 1
    keys = list(uses)
    pal_np = np.array(pals, np.float32)
    X = np.stack([pal_np[p][idx[t]].reshape(-1) for t, p in keys])   # n x 192 RGB
    wts = np.array([uses[k] for k in keys], np.float32)
    clear_keys = {(m & 0x7FF, (m >> 13) & 3) for i, m in enumerate(tmap) if clear_cell(i, w)}
    fixed_tiles = {t for t, _ in clear_keys}
    if len(fixed_tiles) <= limit - 8:
        # keep every tile of the clear window; spend the spare slots on the covered parts' most used looks
        fixed = [i for i, kk in enumerate(keys) if kk[0] in fixed_tiles]
        cov = [i for i, kk in enumerate(keys) if kk[0] not in fixed_tiles]
        spare = limit - len(fixed_tiles)
        reps = []
        if cov and spare:
            Xc, wc = X[cov], wts[cov]
            rng = np.random.default_rng(1)
            k = min(spare, len(cov))
            C = Xc[rng.choice(len(Xc), k, replace=False, p=wc / wc.sum())]
            x2 = (Xc * Xc).sum(1)[:, None]
            for _ in range(10):
                lab = (x2 - 2 * Xc @ C.T + (C * C).sum(1)[None, :]).argmin(1)
                W = np.zeros((len(C), len(Xc)), np.float32)
                W[lab, np.arange(len(Xc))] = wc
                tot = W.sum(1)
                ok = tot > 0
                C[ok] = (W @ Xc)[ok] / tot[ok, None]
            for c in set(lab.tolist()):
                mem = np.where(lab == c)[0]
                reps.append(cov[mem[((Xc[mem] - C[c]) ** 2).sum(1).argmin()]])
        cand = np.array(fixed + reps)
        Y = X[cand]
        near = ((X * X).sum(1)[:, None] - 2 * X @ Y.T + (Y * Y).sum(1)[None, :]).argmin(1)
        fixed_set = set(fixed)
        to = {i: (i if i in fixed_set else int(cand[near[i]])) for i in range(len(keys))}
        used_tiles = {keys[j][0] for j in to.values()}
        unit_to = {keys[i]: keys[to[i]] for i in range(len(keys))}
    else:
        unit_to, used_tiles = kmeans_all(X, wts, keys, limit, clear_keys)
    order = sorted(used_tiles)
    new_index = {t: i for i, t in enumerate(order)}
    out_map = []
    for m in tmap:
        t, p = unit_to[(m & 0x7FF, (m >> 13) & 3)]
        out_map.append((m & ~0x67FF) | (p << 13) | new_index[t])
    new_tiles = b"".join(tiles[t * 32:t * 32 + 32] for t in order)
    os.makedirs(os.path.dirname(keep), exist_ok=True)
    if not os.path.exists(keep):
        os.replace(path, keep)
    open(path, "wb").write(b[:104] + struct.pack(f">{n_cells}H", *out_map) + new_tiles)
    return nt, len(order)


def kmeans_all(X, wts, keys, limit, clear_keys):
    """Busy windows: merge everywhere, but a clear-window tile counts 20 times as much."""
    wts = wts * np.array([20.0 if kk in clear_keys else 1.0 for kk in keys], np.float32)
    k = limit
    for _ in range(6):
        rng = np.random.default_rng(1)
        C = X[rng.choice(len(X), min(k, len(X)), replace=False, p=wts / wts.sum())]
        x2 = (X * X).sum(1)[:, None]
        for _ in range(10):
            lab = (x2 - 2 * X @ C.T + (C * C).sum(1)[None, :]).argmin(1)
            W = np.zeros((len(C), len(X)), np.float32)
            W[lab, np.arange(len(X))] = wts
            tot = W.sum(1)
            ok = tot > 0
            C[ok] = (W @ X)[ok] / tot[ok, None]
        rep = {}
        for c in set(lab.tolist()):
            mem = np.where(lab == c)[0]
            rep[c] = mem[((X[mem] - C[c]) ** 2).sum(1).argmin()]
        used = {keys[r][0] for r in rep.values()}
        if len(used) <= limit:
            break
        k -= len(used) - limit + 4
    return {keys[i]: keys[rep[lab[i]]] for i in range(len(keys))}, used


def _one(a):
    return a[1], cap(a[1], a[0])


# ---- 2026-12-17: split budget (the rail no longer gets flat 8x8 blocks)
def _units(b):
    w, h = b[4], b[5]
    n = w * h
    pals = np.array([[(LEVELS[(c >> 1) & 7], LEVELS[(c >> 5) & 7], LEVELS[(c >> 9) & 7])
                      for c in struct.unpack(">16H", b[8 + p * 32:40 + p * 32])] for p in range(3)], np.float32)
    tmap = list(struct.unpack(f">{n}H", b[104:104 + n * 2]))
    tiles = b[104 + n * 2:]
    nt = len(tiles) // 32
    px = np.frombuffer(tiles, np.uint8).reshape(nt, 8, 4)
    idx = np.stack([px >> 4, px & 15], -1).reshape(nt, 64)
    return w, h, pals, tmap, tiles, idx


def _km(X, wt, k, seed=1, it=12):
    """-> index (into X) of the representative of each row"""
    if len(X) <= k:
        return np.arange(len(X))
    rng = np.random.default_rng(seed)
    C = X[rng.choice(len(X), k, replace=False, p=wt / wt.sum())].copy()
    x2 = (X * X).sum(1)[:, None]
    for _ in range(it):
        lab = (x2 - 2 * X @ C.T + (C * C).sum(1)[None]).argmin(1)
        W = np.zeros((k, len(X)), np.float32)
        W[lab, np.arange(len(X))] = wt
        tot = W.sum(1)
        ok = tot > 0
        C[ok] = (W @ X)[ok] / tot[ok, None]
    rep = {}
    for c in set(lab.tolist()):
        mem = np.where(lab == c)[0]
        rep[c] = mem[((X[mem] - C[c]) ** 2).sum(1).argmin()]
    return np.array([rep[l] for l in lab])


def _greedy(X, wt, ks, budget, used):
    """Merge the closest pair of looks (the less used one into the other, kept exact) until the
    tiles not already in `used` fit `budget`. -> index of each row's representative."""
    n = len(X)
    rep = np.arange(n)
    x2 = (X * X).sum(1)
    D = x2[:, None] - 2 * X @ X.T + x2[None, :]
    np.fill_diagonal(D, np.inf)
    w = wt.astype(np.float64).copy()
    alive = np.ones(n, bool)
    def count():
        return len({ks[i][0] for i in np.where(alive)[0]} - used)
    c = count()
    while c > budget:
        cost = D * np.minimum(w[:, None], w[None, :])
        i, j = np.unravel_index(np.argmin(cost), cost.shape)
        if w[j] > w[i]:
            i, j = j, i
        rep[rep == j] = i            # j (and what it absorbed) now shows i
        w[i] += w[j]
        alive[j] = False
        D[j, :] = np.inf
        D[:, j] = np.inf
        if ks[j][0] not in {ks[a][0] for a in np.where(alive)[0]}:
            c -= 0 if ks[j][0] in used else 1
    return rep


def cap_blob(b, limit, cover_tiles=None):
    """A VMA1 blob within `limit` unique tiles. With cover_tiles, the clear window keeps up to
    limit - cover_tiles of its own tiles and the covered parts (rail, strip, band) get cover_tiles more
    (they may also reuse window tiles); without it every cell counts the same."""
    w, h, pal, tmap, tiles, idx = _units(b)
    keys = [(m & 0x7FF, (m >> 13) & 3) for m in tmap]
    part = [clear_cell(i, w) if cover_tiles is not None else True for i in range(w * h)]
    to, used = {}, set()
    for side, budget in ((True, limit - (cover_tiles or 0)), (False, None)):
        cnt = {}
        for k, c in zip(keys, part):
            if c == side:
                cnt[k] = cnt.get(k, 0) + 1
        if not cnt:
            continue
        ks = sorted(cnt)
        wt = np.array([cnt[k] for k in ks], np.float32)
        X = np.stack([pal[p][idx[t]].reshape(-1) for t, p in ks])
        if budget is None:
            budget = limit - len(used)
        n_new = len({k[0] for k in ks} - used)
        if n_new <= budget:
            rep = np.arange(len(ks))
        elif n_new <= budget * 1.4:            # a small trim: merge only the closest looks
            rep = _greedy(X, wt, ks, budget, used)
        else:
            kk = budget
            for _ in range(10):
                rep = _km(X, wt, max(1, kk))
                new = {ks[r][0] for r in rep} - used
                if len(new) <= budget:
                    break
                kk -= len(new) - budget + 2
        for i, k in enumerate(ks):
            to[(side, k)] = ks[rep[i]]
        used |= {ks[r][0] for r in rep}
    order = sorted(used)
    ni = {t: i for i, t in enumerate(order)}
    out = []
    for i, m in enumerate(tmap):
        t, p = to[(part[i], keys[i])]
        out.append((m & ~0x67FF) | (p << 13) | ni[t])
    return b[:104] + struct.pack(f">{len(tmap)}H", *out) + b"".join(tiles[t * 32:t * 32 + 32] for t in order)


if __name__ == "__main__":
    import multiprocessing as mp
    limit = int(sys.argv[1])
    with mp.Pool() as pool:
        done = 0
        for f, (a, z) in pool.imap_unordered(_one, [(limit, f) for f in sys.argv[2:]]):
            done += a != z
    print(f"{done} pictures merged down to {limit} tiles")
