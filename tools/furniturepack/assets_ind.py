"""Warehouse / hangar / workshop assets. 1 voxel = 12.5 cm. Axes: x depth (front +x), y up, z width."""
import math

from registry import asset, WARE
from palette import IDX as I
from assets_home import _split

WH = ["warehouse_floor", "storage"]
HG = ["hangar_floor", "workshop"]
WHHG = WH + HG
CARTON = ["bk_brown", "bk_cream", "bk_brown", "cb_brown"]


def _pallet(c, x0, y0, z0, D, W, wood):
    """Euro-pallet style: 3 stringers along x + deck boards along z (each a separate part). Height 2 voxels."""
    for off in (0, W // 2, W - 1):
        c.part(); c.box(x0, y0, z0 + off, x0 + D, y0 + 1, z0 + off + 1, wood)
    for off in range(0, D, 2):
        c.part(); c.box(x0 + off, y0 + 1, z0, x0 + off + 1, y0 + 2, z0 + W, wood)
    if (D - 1) % 2:
        c.part(); c.box(x0 + D - 1, y0 + 1, z0, x0 + D, y0 + 2, z0 + W, wood)


def _carton_load(c, x0, y0, z0, D, W, layers, rng, bh=3):
    """Cartons stacked in a 2 x 2 pattern; each carton is its own part."""
    nx, nz = 2, 2
    xs = _split(x0, x0 + D, nx)
    zs = _split(z0, z0 + W, nz)
    for L in range(layers):
        for i in range(nx):
            for j in range(nz):
                c.part()
                c.box(xs[i], y0 + L * bh, zs[j], xs[i + 1], y0 + (L + 1) * bh, zs[j + 1],
                      I[CARTON[(i + j + L + rng.randrange(2)) % 4]])
                if xs[i + 1] - xs[i] > 1 and zs[j + 1] - zs[j] > 1:
                    c.clear(xs[i], y0 + (L + 1) * bh - 1, zs[j], xs[i] + 1, y0 + (L + 1) * bh, zs[j] + 1) if L < layers - 1 else None


@asset("pallet", "pallet", (125, 25, 87), 22, WHHG, WARE, group="pallet", wall="free", sset="industrial",
       clearance_cm=30, default_flags=2, stack_on=("floor", "pallet"))
def pallet(c, S, p):
    _pallet(c, 0, 0, 0, c.D, c.W, [S.wood, S.wood2, S.wood][p["var"] % 3])


@asset("pallet_load_2", "pallet", (125, 100, 87), 300, WHHG, WARE, group="pallet_load", wall="free", sset="industrial",
       clearance_cm=60, default_flags=2)
def pallet_load_2(c, S, p):
    _pallet(c, 0, 0, 0, c.D, c.W, S.wood)
    _carton_load(c, 0, 2, 0, c.D, c.W, 2, c.rng)


@asset("pallet_load_4", "pallet", (125, 150, 87), 550, WHHG, WARE, group="pallet_load", wall="free", sset="industrial",
       clearance_cm=60, default_flags=2, min_room_m2=12)
def pallet_load_4(c, S, p):
    _pallet(c, 0, 0, 0, c.D, c.W, S.wood)
    _carton_load(c, 0, 2, 0, c.D, c.W, 4, c.rng)


def _rack(c, S, p, levels, pitch=12):
    D, H, W = c.D, c.H, c.W
    post = I["tube_yellow"] if p["var"] % 3 == 0 else (I["tube_grey"] if p["var"] % 3 == 1 else S.metal)
    beam = [I["container_orange"], I["container_blue"], I["container_orange"]][p["var"] % 3]
    for x in (0, D - 1):
        for z in (0, W - 1):
            c.part(); c.box(x, 0, z, x + 1, H, z + 1, post)
    ys = [2 + k * pitch for k in range(levels)]
    for y in ys:
        for x in (0, D - 1):
            c.part(); c.box(x, y, 1, x + 1, y + 1, W - 1, beam)
    for y in (H - 1, ys[levels // 2]):
        for z in (0, W - 1):
            c.part(); c.box(1, y, z, D - 1, y + 1, z + 1, post)
    fill = p.get("fill", p["var"] % 3)
    rng = c.rng
    pw = (W - 3) // 2
    for y in ys:
        for k in range(2):
            if fill == 0 or (fill == 1 and rng.random() < 0.5):
                continue
            z0 = 1 + k * (pw + 1)
            _pallet(c, 1, y + 1, z0, D - 1, pw, S.wood)
            _carton_load(c, 1, y + 3, z0, D - 1, pw, 2 if levels < 3 else rng.choice((1, 2)), rng)


@asset("rack_bay_2", "rack", (275, 300, 100), 160, WH, WARE, group="pallet_rack", wall="wall", sset="industrial",
       clearance_cm=250, min_room_m2=20,
       variants=[dict(s=0, p=dict(fill=0, var=0), mass=160), dict(s=1, p=dict(fill=1, var=1), mass=1100),
                 dict(s=2, p=dict(fill=2, var=2), mass=2000)])
def rack_bay_2(c, S, p): _rack(c, S, p, 2)


@asset("rack_bay_3", "rack", (275, 450, 100), 230, WH, WARE, group="pallet_rack", wall="wall", sset="industrial",
       clearance_cm=250, min_room_m2=30,
       variants=[dict(s=0, p=dict(fill=0, var=0), mass=230), dict(s=1, p=dict(fill=1, var=1), mass=900),
                 dict(s=2, p=dict(fill=2, var=2), mass=1600)])
def rack_bay_3(c, S, p): _rack(c, S, p, 3)


@asset("rack_bay_4", "rack", (275, 600, 100), 300, WH, WARE, group="pallet_rack", wall="wall", sset="industrial",
       clearance_cm=250, min_room_m2=40,
       variants=[dict(s=0, p=dict(fill=0, var=0), mass=300), dict(s=1, p=dict(fill=1, var=1), mass=2400),
                 dict(s=2, p=dict(fill=2, var=2), mass=2000)])
def rack_bay_4(c, S, p): _rack(c, S, p, 4, pitch=12)


@asset("shelf_steel_unit", "rack", (120, 200, 50), 45, WHHG, WARE, group="steel_shelf", wall="wall", sset="industrial",
       clearance_cm=80)
def shelf_steel_unit(c, S, p):
    D, H, W = c.D, c.H, c.W
    post = [I["tube_yellow"], I["tube_grey"], S.metal][p["var"] % 3]
    for x in (0, D - 1):
        for z in (0, W - 1):
            c.part(); c.box(x, 0, z, x + 1, H, z + 1, post)
    for y in range(1, H, 4):
        c.part(); c.box(0, y, 0, D, y + 1, W, I["pt_grey"])
    c.part(); c.box(0, 1, 0, 1, H, W, I["pt_grey"]) if p["var"] % 3 == 2 else None
    rng = c.rng
    cols = ["cb_brown", "pt_white", "pt_grey", "tx_blue", "tx_red", "pt_black"]
    for y in range(2, H - 1, 4):
        c.part()
        for z in range(1, W - 1, 2):
            if rng.random() < 0.75:
                c.box(1, y, z, D - 1, y + 2, z + 2 if z + 2 <= W - 1 else z + 1, I[cols[rng.randrange(6)]])
    c.keep_largest()


def _barrel(c, S, p, r, h, cols, lid=True):
    cx, cz = c.W / 2.0, c.D / 2.0
    col = I[cols[p["var"] % len(cols)]]
    c.part(); c.cyl(cz, cx, r, 0, h, col, inner=r - 1)
    c.part(); c.cyl(cz, cx, r, 0, 1, col)
    c.part(); c.cyl(cz, cx, r, h - 1, h, col)
    c.part(); c.cyl(cz, cx, r, 2, 3, I["tube_dark"], inner=r - 1) if h > 5 else None
    c.part(); c.cyl(cz, cx, r, h - 3, h - 2, I["tube_dark"], inner=r - 1) if h > 6 else None


@asset("barrel_steel", "barrel", (62, 87, 62), 60, WHHG + ["storage"], WARE, group="barrel", wall="free",
       sset="industrial", clearance_cm=20, default_flags=2, stack_on=("floor", "pallet"))
def barrel_steel(c, S, p): _barrel(c, S, p, 2.5, c.H, ["container_blue", "container_green", "container_orange"])


@asset("barrel_plastic", "barrel", (62, 87, 62), 10, WHHG + ["storage"], WARE, group="barrel", wall="free",
       sset="industrial", clearance_cm=20, default_flags=2, stack_on=("floor", "pallet"))
def barrel_plastic(c, S, p):
    cx, cz = c.W / 2.0, c.D / 2.0
    col = I[["pt_white", "pt_grey", "pt_black"][p["var"] % 3]]
    c.part(); c.cyl(cz, cx, 2.5, 0, c.H, col, inner=1.5)
    c.part(); c.cyl(cz, cx, 2.5, 0, 1, col)
    c.part(); c.cyl(cz, cx, 2.5, c.H - 1, c.H, I["container_blue"] if p["var"] % 3 == 0 else col)


@asset("fuel_drum", "barrel", (58, 87, 58), 70, HG + WH, WARE, group="drum", wall="free", sset="industrial",
       clearance_cm=60, default_flags=2, stack_on=("floor", "pallet"),
       variants=[dict(s=0, p=dict(var=0)), dict(s=1, p=dict(var=1)), dict(s=2, p=dict(var=2))])
def fuel_drum(c, S, p): _barrel(c, S, p, 2.4, c.H, ["container_red", "container_orange", "container_green"])


@asset("fuel_drum_pallet_4", "barrel", (125, 100, 125), 250, HG + WH, WARE, group="drum", wall="free",
       sset="industrial", clearance_cm=100, default_flags=2, min_room_m2=10)
def fuel_drum_pallet_4(c, S, p):
    D, W = c.D, c.W
    _pallet(c, 0, 0, 0, D, W, S.wood)
    col = I[["container_red", "container_orange", "container_green"][p["var"] % 3]]
    for (cz, cx) in ((2.5, 2.5), (2.5, W - 2.5), (D - 2.5, 2.5), (D - 2.5, W - 2.5)):
        c.part(); c.cyl(cz, cx, 2.3, 2, c.H, col, inner=1.3)
        c.part(); c.cyl(cz, cx, 2.3, 2, 3, col)
        c.part(); c.cyl(cz, cx, 2.3, c.H - 1, c.H, col)


def _crate(c, S, p, n):
    D, H, W = c.D, c.H, c.W
    col = [S.wood, S.wood2, S.wood][p["var"] % 3]
    c.part(); c.box(0, 0, 0, D, 1, W, col)                                    # bottom
    c.part(); c.box(0, H - 1, 0, D, H, W, col)                                # lid
    c.part(); c.box(0, 1, 0, D, H - 1, 1, col)                                # sides
    c.part(); c.box(0, 1, W - 1, D, H - 1, W, col)
    c.part(); c.box(0, 1, 1, 1, H - 1, W - 1, col)                            # ends
    c.part(); c.box(D - 1, 1, 1, D, H - 1, W - 1, col)
    # slat windows on the 4 vertical faces keep the frame edges
    for y in range(2, H - 2, 2):
        for z in range(1, W - 1, 2):
            c.clear(0, y, z, 1, y + 1, z + 1)
            c.clear(D - 1, y, z, D, y + 1, z + 1)
        for x in range(1, D - 1, 2):
            c.clear(x, y, 0, x + 1, y + 1, 1)
            c.clear(x, y, W - 1, x + 1, y + 1, W)
    c.keep_largest()


@asset("crate_wood_s", "crate", (50, 50, 50), 12, WHHG + ["storage"], WARE + ["shop"], group="crate", wall="free",
       sset="industrial", clearance_cm=0, default_flags=2, stack_on=("floor", "pallet", "crate"))
def crate_wood_s(c, S, p): _crate(c, S, p, 4)


@asset("crate_wood_m", "crate", (75, 62, 75), 28, WHHG + ["storage"], WARE + ["shop"], group="crate", wall="free",
       sset="industrial", clearance_cm=0, default_flags=2, stack_on=("floor", "pallet", "crate"))
def crate_wood_m(c, S, p): _crate(c, S, p, 6)


@asset("crate_wood_l", "crate", (125, 100, 100), 70, WHHG + ["storage"], WARE, group="crate", wall="free",
       sset="industrial", clearance_cm=20, default_flags=2, stack_on=("floor", "pallet"))
def crate_wood_l(c, S, p): _crate(c, S, p, 8)


@asset("forklift", "vehicle", (100, 215, 250), 2800, WH + ["hangar_floor"], WARE, group="forklift", wall="free",
       sset="industrial", clearance_cm=200, default_flags=2, min_room_m2=40, rotations=(0, 90, 180, 270),
       notes="Counter-balance forklift; forks point +x. Mass uses the base 'steel' material on purpose.")
def forklift(c, S, p):
    D, H, W = c.D, c.H, c.W
    body = [I["steel_yellow"], I["steel_red"], I["steel_white"]][p["var"] % 3]
    dark = I["steel_dark_1"]
    rub = I["rubber_black"]
    for (cy, cx, r, z0, z1) in ((2.0, 12.0, 2.0, 0, 2), (2.0, 12.0, 2.0, W - 2, W),
                                (1.5, 3.5, 1.5, 1, 3), (1.5, 3.5, 1.5, W - 3, W - 1)):
        c.part(); c.cyl_z(cy, cx, r, z0, z1, rub)
    c.part(); c.box(0, 2, 1, 3, 7, W - 1, dark)                                           # counterweight
    c.part(); c.shell(3, 2, 2, 13, 5, W - 2, body, t=1)                                   # chassis
    c.part(); c.box(4, 5, 3, 8, 6, W - 3, I["up_charcoal"])                               # seat
    c.part(); c.box(4, 6, 3, 5, 9, W - 3, I["up_charcoal"])                               # backrest
    for (x, z) in ((3, 2), (3, W - 3), (9, 2), (9, W - 3)):
        c.part(); c.box(x, 5, z, x + 1, 14, z + 1, dark)                                   # cage posts
    c.part(); c.box(3, 14, 1, 11, 15, W - 1, I["pt_grey"])                                # roof
    c.part(); c.box(9, 5, W // 2, 10, 8, W // 2 + 1, I["tube_dark"]); c.box(8, 8, W // 2 - 1, 11, 9, W // 2 + 2, I["pt_black"])
    for z in (2, W - 3):
        c.part(); c.box(13, 2, z, 14, 16, z + 1, dark)                                    # mast
    c.part(); c.box(13, 15, 2, 14, 16, W - 2, dark)
    c.part(); c.box(14, 2, 2, 15, 4, W - 2, dark)                                         # carriage
    for z in (2, W - 3):
        c.part(); c.box(15, 0, z, D, 1, z + 1, dark); c.box(14, 0, z, 15, 4, z + 1, dark)  # forks
    c.part(); c.box(2, 14, 1, 3, 16, 2, I["light_amber"])                                  # beacon


@asset("pallet_jack", "vehicle", (55, 125, 160), 75, WH, WARE, group="jack", wall="free", sset="industrial",
       clearance_cm=80, default_flags=2)
def pallet_jack(c, S, p):
    D, H, W = c.D, c.H, c.W
    col = [I["tube_yellow"], I["tube_grey"], I["tube_dark"]][p["var"] % 3]
    for z in (0, W - 2):
        c.part(); c.box(2, 0, z, D, 1, z + 2, col)                                         # forks
    c.part(); c.box(0, 1, 0, 3, 3, W, col)                                                 # head
    zc = W // 2 - 1
    c.part(); c.box(0, 3, zc, 1, H - 2, zc + 2, col)                                       # shaft
    c.part(); c.box(0, H - 2, zc - 1, 2, H - 1, zc + 3, I["pt_black"])                     # handle
    c.part(); c.box(0, 0, 0, 2, 1, 2, I["pt_black"]); c.box(0, 0, W - 2, 2, 1, W, I["pt_black"])


@asset("workbench", "workshop", (180, 90, 75), 95, HG + WH, WARE, group="workbench", wall="wall", sset="industrial",
       surface=True, clearance_cm=100)
def workbench(c, S, p):
    D, H, W = c.D, c.H, c.W
    for x in (0, D - 1):
        for z in (0, W - 1):
            c.part(); c.box(x, 0, z, x + 1, H - 1, z + 1, I["tube_dark"] if p["var"] % 2 else I["tube_yellow"])
    c.part(); c.box(0, 2, 0, D, 3, W, S.wood)                                              # lower shelf
    c.part(); c.box(0, H - 1, 0, D, H, W, I["lam_grey"] if p["var"] % 3 else I["lam_black"])
    c.tags["surface"] = H


@asset("workbench_drawers", "workshop", (150, 90, 70), 120, HG + WH, WARE, group="workbench", wall="wall",
       sset="industrial", surface=True, clearance_cm=100)
def workbench_drawers(c, S, p):
    D, H, W = c.D, c.H, c.W
    col = I[["container_blue", "container_orange", "container_green"][p["var"] % 3]]
    c.part(); c.shell(0, 0, W - 5, D - 1, H - 1, W, col, t=1, open_=("front",))
    for r in range(3):
        c.part(); c.box(D - 1, r * 2, W - 5, D, r * 2 + 2 - (1 if r < 2 else 0), W, col)
        c.box(D - 1, r * 2 + 1, W - 3, D, r * 2 + 2, W - 2, I["tube_grey"])
    for x in (0, D - 1):
        c.part(); c.box(x, 0, 0, x + 1, H - 1, 1, I["tube_dark"])
    c.part(); c.box(0, 2, 0, D, 3, W - 5, S.wood)
    c.part(); c.box(0, H - 1, 0, D, H, W, I["lam_grey"])
    c.tags["surface"] = H


@asset("tool_chest", "workshop", (70, 100, 50), 55, HG + WH, WARE, group="tool_chest", wall="wall", sset="industrial",
       surface=True, clearance_cm=80, default_flags=2)
def tool_chest(c, S, p):
    D, H, W = c.D, c.H, c.W
    col = I[["container_red", "container_blue", "container_orange"][p["var"] % 3]]
    c.part(); c.box(1, 0, 1, D - 1, 1, 2, I["pt_black"]); c.box(1, 0, W - 2, D - 1, 1, W - 1, I["pt_black"])   # castors
    c.part(); c.shell(0, 1, 0, D - 1, H, W, col, t=1, open_=("front",))
    ys = _split(1, H, 4)
    for r in range(4):
        c.part(); c.box(D - 1, ys[r], 0, D, ys[r + 1] - (1 if r < 3 else 0), W, col)
        c.box(D - 1, ys[r + 1] - 2 if r < 3 else H - 2, 1, D, ys[r + 1] - 1 if r < 3 else H - 1, W - 1, I["tube_grey"])
    c.tags["surface"] = H


@asset("tool_rack_wall", "workshop", (125, 100, 25), 12, HG + WH, WARE, group="tool_rack", wall="wall_mount",
       mount_y_cm=110, sset="industrial", clearance_cm=0)
def tool_rack_wall(c, S, p):
    D, H, W = c.D, c.H, c.W
    c.part(); c.box(0, 0, 0, 1, H, W, I["pt_grey"])
    cols = ["tube_grey", "tube_yellow", "tube_dark", "tx_red", "tx_blue"]
    rng = c.rng
    c.part()
    for z in range(1, W - 1, 2):
        y = H - 1 - rng.randrange(3)
        c.box(1, y - rng.randrange(2, 5), z, 2, y, z + 1, I[cols[rng.randrange(5)]])
        c.box(1, y, z, 2, y + 1, z + 1, I["tube_dark"]) if y < H else None
    c.part(); c.box(1, 2, 0, 3 if D >= 3 else 2, 3, W, I["tube_dark"])                    # tool tray
    c.keep_largest()


@asset("tool_cart_aircraft", "workshop", (90, 112, 60), 70, HG, ["hangar"], group="tool_cart", wall="free",
       sset="industrial", clearance_cm=100, default_flags=2, surface=True)
def tool_cart_aircraft(c, S, p):
    D, H, W = c.D, c.H, c.W
    col = I[["container_orange", "container_blue", "container_green"][p["var"] % 3]]
    for (x, z) in ((0, 0), (D - 1, 0), (0, W - 1), (D - 1, W - 1)):
        c.part(); c.box(x, 0, z, x + 1, 1, z + 1, I["pt_black"])
    c.part(); c.shell(0, 1, 0, D, H - 3, W, col, t=1, open_=("front",))
    for r in range(2):
        c.part(); c.box(D - 1, 1 + r * 2, 0, D, 3 + r * 2 - (1 if r == 0 else 0), W, col)
        c.box(D - 1, 2 + r * 2, W // 2 - 1, D, 3 + r * 2, W // 2 + 1, I["tube_grey"])
    c.part(); c.box(0, H - 3, 0, D, H - 2, W, I["lam_grey"])
    c.part(); c.box(0, H - 2, 0, 1, H, W, I["tube_dark"])
    c.part()
    for z in range(1, W - 1, 2):
        c.box(1, H - 2, z, D - 1, H - 1, z + 1, I[["tube_grey", "tube_yellow", "tx_red"][z % 3]])
    c.tags["surface"] = H - 2


@asset("tow_bar", "ground_equipment", (300, 25, 30), 60, HG, ["hangar"], group="gse", wall="free", sset="industrial",
       clearance_cm=60, default_flags=2, rotations=(0, 90, 180, 270))
def tow_bar(c, S, p):
    D, H, W = c.D, c.H, c.W
    col = I[["tube_yellow", "tube_grey", "tube_dark"][p["var"] % 3]]
    c.part(); c.box(D // 2, 1, 1, D // 2 + 1, 2, W - 1, col)                                  # bar (steel tube)
    c.part(); c.box(0, 0, 0, D, 2, 1, I["steel_dark_1"]); c.box(0, 0, W - 1, D, 2, W, I["steel_dark_1"])   # solid steel eyes


@asset("gas_cylinder", "workshop", (25, 150, 25), 25, HG + WH, WARE, group="cylinder", wall="free",
       sset="industrial", clearance_cm=20, default_flags=2)
def gas_cylinder(c, S, p):
    D, H, W = c.D, c.H, c.W
    col = I[["container_blue", "container_green", "container_red"][p["var"] % 3]]
    c.part(); c.cyl(D / 2, W / 2, 1.0, 0, H - 2, col)
    c.part(); c.cyl(D / 2, W / 2, 0.75, H - 2, H, I["tube_dark"])


@asset("ladder_step", "ground_equipment", (60, 200, 100), 18, HG + WH, WARE, group="ladder", wall="free",
       sset="industrial", clearance_cm=80, default_flags=2)
def ladder_step(c, S, p):
    D, H, W = c.D, c.H, c.W
    col = I[["tube_yellow", "tube_grey", "tube_dark"][p["var"] % 3]]
    n = H // 2
    c.part()
    for z in (0, W - 1):                                              # two slanted rails (3 voxels tall per step: face-connected)
        for k in range(n):
            x = D - 1 - (k * (D - 1)) // max(1, n - 1)
            c.box(x, k * 2, z, x + 1, min(H, k * 2 + 3), z + 1, col)
    c.part()
    for k in range(n):                                                # treads
        x = D - 1 - (k * (D - 1)) // max(1, n - 1)
        c.box(x, k * 2 + 1, 0, x + 1, k * 2 + 2, W, col)
    c.keep_largest()


@asset("generator_set", "machine", (120, 100, 75), 320, HG + WH, WARE, group="generator", wall="wall",
       sset="industrial", clearance_cm=100)
def generator_set(c, S, p):
    D, H, W = c.D, c.H, c.W
    col = I[["container_orange", "container_green", "container_blue"][p["var"] % 3]]
    c.part(); c.box(0, 0, 0, D, 1, W, I["tube_dark"])
    c.part(); c.shell(0, 1, 0, D, H, W, col, t=1)
    c.part(); c.box(2, 1, 2, D - 2, 4, W - 2, I["steel_dark_1"])                           # engine block (solid steel)
    c.part(); c.box(D - 1, 3, W - 3, D, 5, W - 1, I["light_green"])
    c.part(); c.box(0, H - 1, 1, 2, H, 3, I["tube_dark"])


@asset("air_compressor", "machine", (100, 112, 45), 45, HG, ["hangar"], group="compressor", wall="wall",
       sset="industrial", clearance_cm=80, default_flags=2)
def air_compressor(c, S, p):
    D, H, W = c.D, c.H, c.W
    col = I[["container_red", "container_blue", "container_green"][p["var"] % 3]]
    c.part(); c.cyl_z(3.5, D / 2, 2.2, 1, W - 1, col)
    c.part()
    for z in (1, W - 3):
        c.box(0, 0, z, D, 2, z + 2, I["tube_dark"])                    # feet
    c.part(); c.box(D // 2, 6, 1, D // 2 + 1, 8, 2, I["tube_dark"]); c.box(D // 2, 6, W - 2, D // 2 + 1, 8, W - 1, I["tube_dark"])
    c.box(D // 2, 8, 1, D // 2 + 1, 9, W - 1, I["tube_dark"])          # carry handle
    c.keep_largest()


@asset("wheel_chock", "ground_equipment", (30, 25, 40), 4, HG + WH, WARE, group="gse", wall="free", sset="industrial",
       clearance_cm=0, default_flags=2)
def wheel_chock(c, S, p):
    D, H, W = c.D, c.H, c.W
    c.part()
    for x in range(D):
        c.box(x, 0, 0, x + 1, max(1, H - x * H // max(1, D)), W, I["pc_black"])


@asset("fire_extinguisher", "workshop", (25, 62, 25), 7, WHHG + ["control_room", "lobby", "office_open"],
       WARE + ["hq", "atc_tower", "office", "tower", "shop"], group="extinguisher", wall="wall", sset="industrial",
       clearance_cm=0, default_flags=2)
def fire_extinguisher(c, S, p):
    D, H, W = c.D, c.H, c.W
    c.part(); c.cyl(D / 2, W / 2, 1.0, 0, H - 1, I["container_red"])
    c.part(); c.box(0, H - 1, 0, D, H, W, I["tube_dark"])


@asset("parts_bin_shelf", "rack", (120, 175, 40), 40, HG + WH, WARE, group="steel_shelf", wall="wall",
       sset="industrial", clearance_cm=80)
def parts_bin_shelf(c, S, p):
    D, H, W = c.D, c.H, c.W
    post = [I["tube_yellow"], I["tube_grey"], I["tube_dark"]][p["var"] % 3]
    for x in (0, D - 1):
        for z in (0, W - 1):
            c.part(); c.box(x, 0, z, x + 1, H, z + 1, post)
    cols = ["pt_white", "pt_grey", "pt_black", "tx_blue", "tx_red", "tx_green"]
    for y in range(2, H, 3):
        c.part(); c.box(0, y, 0, D, y + 1, W, I["pt_grey"])
        c.part()
        for z in range(1, W - 1, 2):
            c.box(1, y + 1, z, D - 1, y + 2, z + 2 if z + 2 <= W - 1 else z + 1, I[cols[(z + y + p["var"]) % 6]])
    c.keep_largest()
