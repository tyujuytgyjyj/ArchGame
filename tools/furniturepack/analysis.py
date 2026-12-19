"""Mass, connectivity and fragment estimates for built assets (numpy only)."""
import math

import numpy as np

import palette as PL

VOX3 = 0.125 ** 3
_NB = ((1, 0, 0), (-1, 0, 0), (0, 1, 0), (0, -1, 0), (0, 0, 1), (0, 0, -1))


def mass_kg(a, mode):
    """Total mass: sum of effective density * voxel volume. mode: 'ext' or 'base'."""
    vals, cnt = np.unique(a[a > 0], return_counts=True)
    return float(sum(PL.density_of_palette(int(v), mode) * int(c) for v, c in zip(vals, cnt)) * VOX3)


def material_counts(a, mode="ext"):
    vals, cnt = np.unique(a[a > 0], return_counts=True)
    out = {}
    for v, c in zip(vals, cnt):
        m = PL.material_props(int(v), mode)["name"]
        out[m] = out.get(m, 0) + int(c)
    return out


def components(mask):
    """6-connected component labelling of a boolean [y,z,x] array. Returns (labels int32, sizes list)."""
    lab = np.zeros(mask.shape, dtype=np.int32)
    pts = np.argwhere(mask)
    sizes = []
    n = 0
    sy, sz, sx = mask.shape
    for (y, z, x) in pts:
        if lab[y, z, x]:
            continue
        n += 1
        stack = [(y, z, x)]
        lab[y, z, x] = n
        cnt = 0
        while stack:
            cy, cz, cx = stack.pop()
            cnt += 1
            for dx, dy, dz in _NB:
                ny, nz, nx = cy + dy, cz + dz, cx + dx
                if 0 <= ny < sy and 0 <= nz < sz and 0 <= nx < sx and mask[ny, nz, nx] and not lab[ny, nz, nx]:
                    lab[ny, nz, nx] = n
                    stack.append((ny, nz, nx))
        sizes.append(cnt)
    return lab, sizes


def component_sizes(a):
    return components(a > 0)[1]


def strength_map():
    s = np.zeros(256, dtype=np.float32)
    for i in range(len(PL.PAL)):
        s[i] = PL.strength_of(i)
    return s


_STR = strength_map()


def fragment_estimate(a, part):
    """Heuristic number of rigid pieces after the object is destroyed.

    * each logical part with >= 3 voxels is one piece (legs snap, tops fall, drawers separate)
    * parts made of weak material (strength < 0.10: glass, foam, fabric, paper, light) shatter
      or shred into ceil(n / 6) pieces (capped at 12 per part)
    * parts of 1-2 voxels become dust (0 rigid pieces)
    """
    frags = 0
    tiny = 0
    for pid in np.unique(part[part > 0]):
        m = part == pid
        n = int(m.sum())
        if n < 3:
            tiny += n
            continue
        weak = float(_STR[a[m]].mean()) < 0.10
        frags += min(12, math.ceil(n / 6)) if weak else 1
    return frags, tiny


def weak_split_pieces(a):
    """Second, independent estimate: remove every weak voxel (glass, fabric, foam, paper...) as if blown
    away and count the connected components with >= 3 voxels that remain."""
    strong = (_STR[a] >= 0.10) & (a > 0)
    _, sizes = components(strong)
    return sum(1 for s in sizes if s >= 3)


def top_surface(a):
    """Highest y (exclusive) of the largest horizontal top layer."""
    sy = a.shape[0]
    for y in range(sy - 1, -1, -1):
        if np.count_nonzero(a[y]) >= max(4, 0.25 * np.count_nonzero(a[0])):
            return y + 1
    return sy
