"""Asset registry: every asset is a builder function + metadata; variants are parameter sets.

    @asset("sofa_3seat", "living", dims=(215, 85, 90), mass=65, rooms=[...], bt=[...], ...)
    def sofa_3seat(c, S, p): ...

c = Canvas sized from dims (+variant scaling), S = colour Scheme, p = dict of variant params.
"""
import zlib
from dataclasses import dataclass, field

import numpy as np

from canvas import Canvas, vox
import palette as PL

ASSETS = {}          # id -> Spec
ORDER = []           # registration order

ALL_BT = ["apartment", "house"]
RES = ["apartment", "house"]
OFF = ["office", "tower"]
SHOP = ["shop"]
WARE = ["warehouse", "hangar"]
CTRL = ["hq", "atc_tower"]


@dataclass
class Spec:
    id: str
    category: str
    fn: object
    dims_cm: tuple              # (width z, height y, depth x)
    mass: float                 # real-world mass of the object (kg)
    rooms: list
    bt: list
    wall: str = "wall"          # wall | corner | free | wall_mount | ceiling
    clearance_cm: int = 60
    sset: str = "home"
    variants: list = None
    name: str = ""
    surface: bool = False       # offers a usable top surface (tables, shelves, counters)
    stack_on: tuple = ("floor",)
    mount_y_cm: int = 0         # wall/ceiling mounted: height of the bottom edge above the floor
    min_room_m2: float = 0.0
    rotations: tuple = (0, 90, 180, 270)
    default_flags: int = 1      # instance flags: 1 static, 2 dynamic
    group: str = ""             # family name (for variants of structure)
    placement_weight: float = 1.0
    notes: str = ""


def asset(id, category, dims, mass, rooms, bt, **kw):
    def deco(fn):
        assert id not in ASSETS, id
        assert len(id) <= 27, f"asset id too long for 31-char template names: {id}"
        spec = Spec(id=id, category=category, fn=fn, dims_cm=tuple(dims), mass=float(mass), rooms=list(rooms),
                    bt=list(bt), **kw)
        if not spec.name:
            spec.name = id.replace("_", " ")
        ASSETS[id] = spec
        ORDER.append(id)
        return fn
    return deco


def default_variants(n=3):
    return [dict(s=k, p=dict(var=k)) for k in range(n)]


def variants_of(spec):
    return spec.variants if spec.variants else default_variants(3)


@dataclass
class Built:
    spec: Spec
    k: int
    name: str
    a: np.ndarray               # [y, z, x] ext palette indices
    part: np.ndarray            # [y, z, x] uint16
    scheme: str
    params: dict
    declared: tuple             # (D, H, W) voxels requested
    tags: dict = field(default_factory=dict)

    @property
    def shape_xyz(self):
        sy, sz, sx = self.a.shape
        return sx, sy, sz

    @property
    def pivot(self):
        sy, sz, sx = self.a.shape
        return (sx / 2.0, sz / 2.0)


def build(spec, k):
    vs = variants_of(spec)
    v = vs[k % len(vs)]
    W_cm, H_cm, D_cm = spec.dims_cm
    W_cm = W_cm * v.get("w", 1.0)
    H_cm = H_cm * v.get("h", 1.0)
    D_cm = D_cm * v.get("d", 1.0)
    W, H, D = vox(W_cm), vox(H_cm), vox(D_cm)
    schemes = PL.SCHEME_SETS[spec.sset]
    n = len(schemes)
    off = zlib.crc32(spec.id.encode()) % n
    step = 2 if n % 2 == 1 else 1
    S = schemes[(off + v.get("s", k) * step) % n]
    c = Canvas(D, H, W, seed=zlib.crc32(f"{spec.id}:{k}".encode()))
    c.W, c.H, c.D = W, H, D
    p = dict(v.get("p", {}))
    p.setdefault("var", k)
    p["_mass"] = v.get("mass", spec.mass)
    spec.fn(c, S, p)
    # crop to the actual content box (x, z only; the y origin stays the floor / mount line)
    ys, zs, xs = np.nonzero(c.a)
    if len(ys) == 0:
        raise RuntimeError(f"{spec.id} v{k}: empty asset")
    x0, x1 = xs.min(), xs.max() + 1
    z0, z1 = zs.min(), zs.max() + 1
    y0, y1 = ys.min(), ys.max() + 1
    a = np.ascontiguousarray(c.a[y0:y1, z0:z1, x0:x1])
    pt = np.ascontiguousarray(c.part_a[y0:y1, z0:z1, x0:x1])
    tags = dict(c.tags)
    tags["crop_origin"] = (int(x0), int(y0), int(z0))
    return Built(spec=spec, k=k, name=f"{spec.id}_v{k}", a=a, part=pt, scheme=S.name, params=p,
                 declared=(D, H, W), tags=tags)


def all_built():
    for aid in ORDER:
        spec = ASSETS[aid]
        for k in range(len(variants_of(spec))):
            yield build(spec, k)
