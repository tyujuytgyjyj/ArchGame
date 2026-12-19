"""Voxel canvas used by every asset builder.

Axes (same as the project's prop templates): array index is [y, z, x].
  x = depth, the FRONT of an asset faces +x, its back is x = 0 (put the back against a wall)
  y = up
  z = width, left (z = 0) to right
One voxel = 12.5 cm. Every voxel carries a palette index (u8) and a 'part' id (u16)
used for the fragment estimate and for the connectivity checks.
"""
import random

import numpy as np

VOX = 0.125


def vox(cm):
    """cm -> voxel count (rounded, at least 1)."""
    return max(1, int(round(cm / 12.5)))


class Canvas:
    def __init__(self, D, H, W, seed=0):
        self.D, self.H, self.W = int(D), int(H), int(W)
        self.a = np.zeros((self.H, self.W, self.D), dtype=np.uint8)
        self.part_a = np.zeros((self.H, self.W, self.D), dtype=np.uint16)
        self.cur = 0
        self.nparts = 0
        self.rng = random.Random(seed)
        self.tags = {}          # free-form metadata a builder wants to expose (e.g. surface height)

    # ------------------------------------------------------------ parts --
    def part(self, name=None):
        """Start a new logical part (everything drawn next belongs to it)."""
        self.nparts += 1
        self.cur = self.nparts
        return self.cur

    # ------------------------------------------------------------ boxes --
    def _clip(self, x0, y0, z0, x1, y1, z1):
        x0, x1 = max(0, int(x0)), min(self.D, int(x1))
        y0, y1 = max(0, int(y0)), min(self.H, int(y1))
        z0, z1 = max(0, int(z0)), min(self.W, int(z1))
        return x0, y0, z0, x1, y1, z1

    def box(self, x0, y0, z0, x1, y1, z1, v):
        x0, y0, z0, x1, y1, z1 = self._clip(x0, y0, z0, x1, y1, z1)
        if x1 > x0 and y1 > y0 and z1 > z0:
            self.a[y0:y1, z0:z1, x0:x1] = v
            self.part_a[y0:y1, z0:z1, x0:x1] = self.cur if v else 0
        return self

    def clear(self, x0, y0, z0, x1, y1, z1):
        return self.box(x0, y0, z0, x1, y1, z1, 0)

    def shell(self, x0, y0, z0, x1, y1, z1, v, t=1, open_=()):
        """Hollow box with wall thickness t. open_ may contain top,bottom,front,back,left,right."""
        self.box(x0, y0, z0, x1, y1, z1, v)
        ix0 = x0 + (0 if "back" in open_ else t)
        ix1 = x1 - (0 if "front" in open_ else t)
        iy0 = y0 + (0 if "bottom" in open_ else t)
        iy1 = y1 - (0 if "top" in open_ else t)
        iz0 = z0 + (0 if "left" in open_ else t)
        iz1 = z1 - (0 if "right" in open_ else t)
        self.clear(ix0, iy0, iz0, ix1, iy1, iz1)
        return self

    def rounded(self, x0, y0, z0, x1, y1, z1, v, r=1, edges="all"):
        """Box with its corner voxels trimmed (top corners, plus bottom corners when tall) -> soft look."""
        self.box(x0, y0, z0, x1, y1, z1, v)
        if r <= 0 or x1 - x0 < 3 or z1 - z0 < 3:
            return self
        for x in (x0, x1 - 1):
            for z in (z0, z1 - 1):
                self.box(x, y1 - 1, z, x + 1, y1, z + 1, 0)
                if y1 - y0 > 2 and edges == "all":
                    self.box(x, y0, z, x + 1, y0 + 1, z + 1, 0)
        return self

    def cyl(self, cx, cz, r, y0, y1, v, inner=0.0):
        """Vertical cylinder centred at (cx, cz) in voxel units (may be .5), radius r voxels."""
        Z, X = np.ogrid[0:self.W, 0:self.D]
        d2 = (X + 0.5 - cx) ** 2 + (Z + 0.5 - cz) ** 2
        mask = (d2 <= r * r) & (d2 >= inner * inner)
        y0, y1 = max(0, int(y0)), min(self.H, int(y1))
        for y in range(y0, y1):
            sel = mask
            self.a[y][sel] = v
            self.part_a[y][sel] = self.cur if v else 0
        return self

    def cyl_x(self, cy, cz, r, x0, x1, v, inner=0.0):
        """Cylinder along x (e.g. pipes, rolled fabric)."""
        Y, Z = np.ogrid[0:self.H, 0:self.W]
        d2 = (Y + 0.5 - cy) ** 2 + (Z + 0.5 - cz) ** 2
        mask = (d2 <= r * r) & (d2 >= inner * inner)
        x0, x1 = max(0, int(x0)), min(self.D, int(x1))
        for x in range(x0, x1):
            self.a[:, :, x][mask] = v
            self.part_a[:, :, x][mask] = self.cur if v else 0
        return self

    def cyl_z(self, cy, cx, r, z0, z1, v, inner=0.0):
        """Cylinder along z (e.g. rails, barrels on their side, wheels)."""
        Y, X = np.ogrid[0:self.H, 0:self.D]
        d2 = (Y + 0.5 - cy) ** 2 + (X + 0.5 - cx) ** 2
        mask = (d2 <= r * r) & (d2 >= inner * inner)
        z0, z1 = max(0, int(z0)), min(self.W, int(z1))
        for z in range(z0, z1):
            self.a[:, z, :][mask] = v
            self.part_a[:, z, :][mask] = self.cur if v else 0
        return self

    def ellipsoid(self, cx, cy, cz, rx, ry, rz, v, hole=0.0, inner=0.0):
        Y, Z, X = np.ogrid[0:self.H, 0:self.W, 0:self.D]
        d = ((X + 0.5 - cx) / rx) ** 2 + ((Y + 0.5 - cy) / ry) ** 2 + ((Z + 0.5 - cz) / rz) ** 2
        mask = (d <= 1.0) & (d >= inner * inner)
        if hole > 0:
            nz = np.random.default_rng(self.rng.randrange(1 << 30)).random(mask.shape)
            mask &= ~((nz < hole) & (d > 0.5))
        self.a[mask] = v
        self.part_a[mask] = self.cur if v else 0
        return self

    # ------------------------------------------------- higher-level helpers --
    def legs(self, x0, z0, x1, z1, h, v, t=1, inset=0, y0=0):
        """Four legs (t x t) in the corners of the rectangle."""
        for (x, z) in ((x0 + inset, z0 + inset), (x1 - inset - t, z0 + inset),
                       (x0 + inset, z1 - inset - t), (x1 - inset - t, z1 - inset - t)):
            self.box(x, y0, z, x + t, y0 + h, z + t, v)
        return self

    def hbar(self, x0, y, z0, x1, z1, v, t=1):
        return self.box(x0, y, z0, x1, y + t, z1, v)

    def grooves(self, x, y0, z0, y1, z1, rows, cols, depth=1):
        """Cut shallow drawer/door grooves into the front face at x (front = x+depth side).
        Cuts air lines only `depth` deep so the front panels stay attached to the carcass."""
        ys = np.linspace(y0, y1, rows + 1).astype(int)
        zs = np.linspace(z0, z1, cols + 1).astype(int)
        for r in range(1, rows):
            self.clear(x, ys[r], z0, x + depth, ys[r] + 1, z1)
        for c in range(1, cols):
            self.clear(x, y0, zs[c], x + depth, y1, zs[c] + 1)
        return self

    def handles(self, x, y0, z0, y1, z1, rows, cols, v, vertical=False):
        ys = np.linspace(y0, y1, rows + 1)
        zs = np.linspace(z0, z1, cols + 1)
        for r in range(rows):
            for c in range(cols):
                cy = int((ys[r] + ys[r + 1]) / 2)
                cz = int((zs[c] + zs[c + 1]) / 2)
                if vertical:
                    self.box(x, cy, cz, x + 1, cy + 2, cz + 1, v)
                else:
                    self.box(x, cy, cz, x + 1, cy + 1, cz + 2, v)
        return self

    def prune(self, min_size=3):
        """Drop tiny disconnected specks (noise from procedural foliage)."""
        import analysis as AN
        lab, sizes = AN.components(self.a > 0)
        for i, s in enumerate(sizes, 1):
            if s < min_size:
                m = lab == i
                self.a[m] = 0
                self.part_a[m] = 0
        return self

    def keep_largest(self):
        """Keep only the biggest connected component."""
        import analysis as AN
        lab, sizes = AN.components(self.a > 0)
        if len(sizes) > 1:
            keep = 1 + sizes.index(max(sizes))
            m = (lab != keep) & (lab > 0)
            self.a[m] = 0
            self.part_a[m] = 0
        return self

    def keep_grounded(self):
        """Keep only the components that touch the floor layer (y = 0)."""
        import analysis as AN
        lab, sizes = AN.components(self.a > 0)
        ground = set(int(v) for v in np.unique(lab[0]) if v)
        for i in range(1, len(sizes) + 1):
            if i not in ground:
                m = lab == i
                self.a[m] = 0
                self.part_a[m] = 0
        return self

    def count(self):
        return int(np.count_nonzero(self.a))
