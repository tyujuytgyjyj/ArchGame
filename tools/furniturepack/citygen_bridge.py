"""Read-only bridge to tools/citygen: builds real city buildings and rasterises them to a solid grid.

citygen is located through $FURNITURE_CITYGEN or ../citygen (when this pack is dropped into tools/). It is only
imported and called; nothing in it is modified.
"""
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))


def _find_citygen():
    for p in (os.environ.get("FURNITURE_CITYGEN"), os.path.join(HERE, "..", "citygen"),
              os.path.join(HERE, "..", "..", "tools", "citygen")):
        if p and os.path.exists(os.path.join(p, "buildings.py")):
            return os.path.abspath(p)
    return None


def available():
    return _find_citygen() is not None


def _import():
    path = _find_citygen()
    if path is None:
        raise RuntimeError("citygen not found: set FURNITURE_CITYGEN=/path/to/tools/citygen")
    if path not in sys.path:
        sys.path.insert(0, path)
    import buildings
    import layout
    return buildings, layout


# typical footprints (metres) taken from layout.py's max sizes
SAMPLE = {
    "apartment": dict(w=30.0, d=18.0, params=dict(floors=5)),
    "house": dict(w=13.0, d=11.0, params=dict(floors=2)),
    "office": dict(w=40.0, d=28.0, params=dict(floors=4)),
    "tower": dict(w=36.0, d=36.0, params=dict(height=48.0)),
    "shop": dict(w=26.0, d=20.0, params=dict(floors=2)),
    "warehouse": dict(w=60.0, d=40.0, params={}),
    "hangar": dict(w=68.0, d=48.0, params={}),
    "hq": dict(w=24.0, d=20.0, params={}),
    "atc_tower": dict(w=12.0, d=12.0, params={}),
}


def build_solid(kind, seed=1, w=None, d=None, params=None):
    """Return (solid bool [y, z, x] in 25 cm voxels, ops_origin) for one generated building."""
    buildings, layout = _import()
    s = SAMPLE[kind]
    w = w or s["w"]
    d = d or s["d"]
    spec = layout.BuildingSpec(id=seed, kind=kind, zone=0, x0=0.0, z0=0.0, x1=w, z1=d, front="-z", base_y=0.0,
                               found_y=-1.5, seed=seed, params=dict(params or s["params"]))
    ops, lod, floors, top = buildings.build(spec)
    ops = np.asarray(ops)
    x0, y0, z0 = ops[:, 0].min(), ops[:, 1].min(), ops[:, 2].min()
    X1, Y1, Z1 = ops[:, 3].max(), ops[:, 4].max(), ops[:, 5].max()
    solid = np.zeros((Y1 - y0, Z1 - z0, X1 - x0), dtype=bool)
    for (a0, b0, c0, a1, b1, c1, v) in ops:
        solid[b0 - y0:b1 - y0, c0 - z0:c1 - z0, a0 - x0:a1 - x0] = v != 0
    return solid, (int(x0), int(y0), int(z0)), floors
