"""Residential kitchen + bathroom sets. 1 voxel = 12.5 cm. Axes: x depth (front +x), y up, z width."""
import numpy as np

from registry import asset, RES
from palette import IDX as I
from assets_home import _split, KIT, BATH

LAUN = ["kitchen", "bathroom", "laundry"]


def _top_col(p):
    return [I["lam_grey"], I["lam_black"], I["lam_white"]][p["var"] % 3]


def _door_col(S, p, i=0):
    return [S.wood2, S.panel, S.wood][(p["var"] + i) % 3]


def _kbase(c, S, p, ndoors=None, drawers=0, top=True, y_top=7):
    D, H, W = c.D, c.H, c.W
    body = I["fp_white"]
    c.part(); c.box(1, 0, 1, D - 1, 1, W - 1, I["pc_black"])                       # plinth
    c.part(); c.shell(0, 1, 0, D - 1, y_top - 1, W, body, t=1, open_=("front",))   # carcass
    if drawers:
        ys = _split(1, y_top - 1, drawers)
        for r in range(drawers):
            c.part(); c.box(D - 1, ys[r], 0, D, ys[r + 1] - (1 if r < drawers - 1 else 0), W, _door_col(S, p, r))
            zc = W // 2
            c.box(D - 1, ys[r + 1] - 2 if r < drawers - 1 else y_top - 3, max(0, zc - 1), D,
                  (ys[r + 1] - 1 if r < drawers - 1 else y_top - 2), min(W, zc + 1), S.metal)
    else:
        nd = ndoors or (1 if W <= 6 else 2)
        zs = _split(0, W, nd)
        for i in range(nd):
            z1 = zs[i + 1] - (1 if i < nd - 1 else 0)
            c.part(); c.box(D - 1, 1, zs[i], D, y_top - 1, z1, _door_col(S, p, i))
            hz = z1 - 1 if i % 2 == 0 else zs[i]
            c.box(D - 1, y_top - 3, hz, D, y_top - 2, hz + 1, S.metal)
    if top:
        c.part(); c.box(0, y_top - 1, 0, D, y_top, W, _top_col(p))
    c.tags["surface"] = y_top


@asset("counter_base_60", "kitchen", (62, 87, 62), 30, KIT, RES, group="kitchen_unit", clearance_cm=90, surface=True)
def counter_base_60(c, S, p): _kbase(c, S, p, ndoors=1)


@asset("counter_base_90", "kitchen", (87, 87, 62), 38, KIT, RES, group="kitchen_unit", clearance_cm=90, surface=True)
def counter_base_90(c, S, p): _kbase(c, S, p, ndoors=2)


@asset("counter_drawers_60", "kitchen", (62, 87, 62), 34, KIT, RES, group="kitchen_unit", clearance_cm=90, surface=True)
def counter_drawers_60(c, S, p): _kbase(c, S, p, drawers=3)


@asset("counter_base_120", "kitchen", (125, 87, 62), 50, KIT, RES, group="kitchen_unit", clearance_cm=90, surface=True)
def counter_base_120(c, S, p): _kbase(c, S, p, ndoors=3)


@asset("counter_sink_120", "kitchen", (125, 112, 62), 55, KIT, RES, group="kitchen_unit", clearance_cm=90)
def counter_sink_120(c, S, p):
    D, H, W = c.D, c.H, c.W
    _kbase(c, S, p, ndoors=3)
    c.part(); c.clear(2, 6, 2, D - 1, 7, W // 2 + 1)                              # basin cut-out
    c.box(2, 5, 2, D - 1, 6, W // 2 + 1, I["sheet_grey_1"])                       # stainless basin floor
    zm = W // 4 + 1
    c.part(); c.box(1, 7, zm, 2, 9, zm + 1, I["tube_grey"]); c.box(2, 8, zm, 3, 9, zm + 1, I["tube_grey"])   # tap
    c.tags["surface"] = None


@asset("counter_stove_60", "kitchen", (62, 87, 62), 55, KIT, RES, group="kitchen_unit", clearance_cm=100)
def counter_stove_60(c, S, p):
    D, H, W = c.D, c.H, c.W
    body = I[["sheet_white_1", "sheet_grey_0", "sheet_grey_1"][p["var"] % 3]]
    c.part(); c.shell(0, 0, 0, D - 1, 6, W, body, t=1, open_=("front",))
    c.part(); c.box(D - 1, 0, 0, D, 5, W, I["sheet_grey_2"])                      # oven door
    c.part(); c.box(D - 1, 1, 1, D, 4, W - 1, I["glass_dark"])                    # window
    c.part(); c.box(D - 1, 5, 0, D, 6, W, body)                                   # control strip
    for z in (1, W - 2):
        c.box(D - 1, 5, z, D, 6, z + 1, I["tube_dark"])                          # knobs
    c.part(); c.box(0, 6, 0, D, 7, W, I["glass_dark"])                            # hob glass
    for (x, z) in ((1, 1), (1, W - 2), (D - 2, 1), (D - 2, W - 2)):
        c.box(x, 6, z, x + 1, 7, z + 1, I["sheet_grey_0"])                       # burners
    c.tags["surface"] = None


@asset("counter_corner", "kitchen", (125, 87, 125), 55, KIT, RES, group="kitchen_unit", wall="corner",
       clearance_cm=90, surface=True, min_room_m2=8)
def counter_corner(c, S, p):
    D, H, W = c.D, c.H, c.W
    c.part(); c.shell(0, 1, 0, 5, 6, W, I["fp_white"], t=1, open_=("front",))
    c.part(); c.shell(5, 1, 0, D, 6, 5, I["fp_white"], t=1, open_=("right",))
    c.part(); c.box(1, 0, 1, 4, 1, W - 1, I["pc_black"]); c.box(5, 0, 1, D - 1, 1, 4, I["pc_black"])
    c.part(); c.box(4, 1, 5, 5, 6, W - 1, _door_col(S, p, 0))
    c.part(); c.box(5, 1, 4, D - 1, 6, 5, _door_col(S, p, 1))
    c.part(); c.box(0, 6, 0, 5, 7, W, _top_col(p)); c.box(5, 6, 0, D, 7, 5, _top_col(p))
    c.tags["surface"] = 7


@asset("kitchen_island", "kitchen", (150, 87, 87), 85, KIT, RES, group="kitchen_unit", wall="free",
       clearance_cm=100, surface=True, min_room_m2=16)
def kitchen_island(c, S, p):
    D, H, W = c.D, c.H, c.W
    c.part(); c.box(1, 0, 1, D - 1, 1, W - 1, I["pc_black"])
    c.part(); c.shell(1, 1, 1, D, 6, W - 1, I["fp_white"], t=1, open_=("front",))
    nd = 3
    zs = _split(1, W - 1, nd)
    for i in range(nd):
        z1 = zs[i + 1] - (1 if i < nd - 1 else 0)
        c.part(); c.box(D - 1, 1, zs[i], D, 6, z1, _door_col(S, p, i))
    c.part(); c.box(0, 6, 0, D, 7, W, _top_col(p))
    c.tags["surface"] = 7


def _wall_cab(c, S, p):
    D, H, W = c.D, c.H, c.W
    c.part(); c.shell(0, 0, 0, D - 1, H, W, I["fp_white"], t=1, open_=("front",))
    nd = 1 if W <= 5 else 2
    zs = _split(0, W, nd)
    for i in range(nd):
        z1 = zs[i + 1] - (1 if i < nd - 1 else 0)
        c.part(); c.box(D - 1, 0, zs[i], D, H, z1, _door_col(S, p, i))
        c.box(D - 1, 1, z1 - 1 if i % 2 == 0 else zs[i], D, 3, (z1 if i % 2 == 0 else zs[i] + 1), S.metal)


@asset("cabinet_wall_60", "kitchen", (62, 75, 35), 14, KIT, RES, group="wall_cabinet", wall="wall_mount",
       mount_y_cm=140, clearance_cm=0)
def cabinet_wall_60(c, S, p): _wall_cab(c, S, p)


@asset("cabinet_wall_120", "kitchen", (125, 75, 35), 26, KIT, RES, group="wall_cabinet", wall="wall_mount",
       mount_y_cm=140, clearance_cm=0)
def cabinet_wall_120(c, S, p): _wall_cab(c, S, p)


@asset("range_hood", "kitchen", (62, 87, 50), 14, KIT, RES, group="hood", wall="wall_mount", mount_y_cm=150,
       clearance_cm=0)
def range_hood(c, S, p):
    D, H, W = c.D, c.H, c.W
    col = I[["sheet_grey_1", "sheet_white_1", "sheet_grey_0"][p["var"] % 3]]
    c.part(); c.shell(0, 0, 0, D, 2, W, col, t=1, open_=("bottom",))
    c.part(); c.box(0, 2, 1, 2, H, W - 1, col)


def _fridge(c, S, p, W2=False):
    D, H, W = c.D, c.H, c.W
    body = I[["sheet_white_1", "sheet_grey_1", "sheet_white_0"][p["var"] % 3]]
    c.part(); c.shell(0, 0, 0, D - 1, H, W, body, t=1, open_=("front",))
    c.part(); c.box(1, 3, 1, D - 1, 4, W - 1, body); c.box(1, 7, 1, D - 1, 8, W - 1, body)       # shelves
    if W2:
        zm = W // 2
        c.part(); c.box(D - 1, 0, 0, D, H, zm - 1, body)
        c.part(); c.box(D - 1, 0, zm, D, H, W, body)
        c.box(D - 1, 4, zm - 2, D, 9, zm - 1, S.metal); c.box(D - 1, 4, zm, D, 9, zm + 1, S.metal)
    else:
        c.part(); c.box(D - 1, 0, 0, D, H - 5, W, body)
        c.part(); c.box(D - 1, H - 4, 0, D, H, W, body)
        c.box(D - 1, H - 8, W - 2, D, H - 5, W - 1, S.metal)
        c.box(D - 1, H - 4, W - 2, D, H - 1, W - 1, S.metal)


@asset("fridge_tall", "kitchen", (70, 175, 70), 75, KIT, RES, group="fridge", clearance_cm=100)
def fridge_tall(c, S, p): _fridge(c, S, p)


@asset("fridge_double", "kitchen", (90, 175, 80), 110, KIT, RES, group="fridge", clearance_cm=110, min_room_m2=10)
def fridge_double(c, S, p): _fridge(c, S, p, W2=True)


@asset("fridge_small", "kitchen", (55, 87, 55), 30, KIT + ["office_private", "meeting_room"], RES + ["office", "tower"],
       group="fridge", clearance_cm=70, surface=True)
def fridge_small(c, S, p):
    D, H, W = c.D, c.H, c.W
    body = I[["sheet_white_1", "sheet_grey_1", "sheet_white_0"][p["var"] % 3]]
    c.part(); c.shell(0, 0, 0, D - 1, H, W, body, t=1, open_=("front",))
    c.part(); c.box(D - 1, 0, 0, D, H, W, body)
    c.box(D - 1, 2, W - 2, D, 5, W - 1, S.metal)
    c.tags["surface"] = H


@asset("microwave", "kitchen", (50, 37, 37), 12, KIT + ["office_private", "meeting_room"], RES + ["office", "tower"],
       group="appliance", wall="free", stack_on=("counter", "desk", "table", "fridge_small"), default_flags=2,
       clearance_cm=0)
def microwave(c, S, p):
    D, H, W = c.D, c.H, c.W
    body = [S.pc, I["pc_white"], I["pc_grey"]][p["var"] % 3]
    c.part(); c.shell(0, 0, 0, D - 1, H, W, body, t=1, open_=("front",))
    c.part(); c.box(D - 1, 0, 0, D, H, W - 1, I["glass_dark"])
    c.part(); c.box(D - 1, 0, W - 1, D, H, W, body)
    c.box(D - 1, 1, W - 1, D, 2, W, I["screen_green"])


@asset("dishwasher", "kitchen", (62, 87, 62), 45, KIT, RES, group="appliance", clearance_cm=100)
def dishwasher(c, S, p):
    D, H, W = c.D, c.H, c.W
    body = I["sheet_grey_1"] if p["var"] % 2 == 0 else I["sheet_white_1"]
    c.part(); c.shell(0, 0, 0, D - 1, H, W, body, t=1, open_=("front",))
    c.part(); c.box(D - 1, 0, 0, D, H, W, body)
    c.box(D - 1, H - 2, 1, D, H - 1, W - 1, S.metal)
    c.box(D - 1, H - 1, 1, D, H, 2, I["screen_green"])


def _washer(c, S, p, dryer=False):
    D, H, W = c.D, c.H, c.W
    body = I[["sheet_white_1", "sheet_white_0", "sheet_grey_0"][p["var"] % 3]]
    c.part(); c.shell(0, 0, 0, D - 1, H, W, body, t=1, open_=("front",))
    c.part(); c.box(D - 1, 0, 0, D, H, W, body)
    cy, cz = 3.0, W / 2.0
    c.part(); c.cyl_x(cy, cz, 2.2, D - 1, D, I["tube_dark"])
    c.part(); c.cyl_x(cy, cz, 1.5, D - 1, D, I["glass_dark"] if dryer else I["glass_clear"])
    c.box(D - 1, H - 1, 1, D, H, W - 1, I["pc_white"])
    c.box(D - 1, H - 1, W - 2, D, H, W - 1, I["light_blue"])
    c.tags["surface"] = H


@asset("washing_machine", "kitchen", (62, 87, 62), 70, LAUN, RES, group="appliance", clearance_cm=80,
       surface=True)
def washing_machine(c, S, p): _washer(c, S, p)


@asset("dryer", "kitchen", (62, 87, 62), 45, LAUN, RES, group="appliance", clearance_cm=80, surface=True)
def dryer(c, S, p): _washer(c, S, p, dryer=True)


@asset("kitchen_table", "kitchen", (100, 75, 65), 18, KIT, RES, group="kitchen_table", wall="wall", clearance_cm=70,
       surface=True)
def kitchen_table(c, S, p):
    from assets_home import _table
    _table(c, 0, 0, c.D, c.W, c.H, [S.wood, S.lam, S.wood2][p["var"] % 3], S.metal if p["var"] else S.wood2)


# ----------------------------------------------------------------- bathroom ---
@asset("toilet", "bathroom", (40, 75, 70), 28, BATH, RES, group="toilet", clearance_cm=60)
def toilet(c, S, p):
    D, H, W = c.D, c.H, c.W
    cer = I["cer_white"] if p["var"] % 2 == 0 else I["cer_white"]
    c.part(); c.box(1, 0, 0, D - 1, 2, W, cer)
    c.part(); c.box(2, 2, 0, D, 3, W, cer); c.clear(3, 2, W // 2, D - 1, 3, W // 2 + 1)
    c.part(); c.box(2, 3, 0, D, 4, W, I["pc_white"] if p["var"] != 2 else I["pc_black"])
    c.part(); c.box(0, 2, 0, 2, H, W, cer)
    c.box(0, H - 1, W // 2, 1, H, W // 2 + 1, I["tube_grey"])


@asset("sink_pedestal", "bathroom", (50, 100, 45), 18, BATH, RES, group="sink", clearance_cm=60)
def sink_pedestal(c, S, p):
    D, H, W = c.D, c.H, c.W
    cer = I["cer_white"] if p["var"] % 2 == 0 else I["cer_white"]
    c.part(); c.box(1, 0, 1, D - 1, 5, W - 1, cer)
    c.part(); c.box(0, 5, 0, D, 7, W, cer); c.clear(1, 6, 1, D - 1, 7, W - 1)
    c.part(); c.box(0, 7, W // 2, 1, H, W // 2 + 1, I["tube_grey"]); c.box(1, H - 1, W // 2, 2, H, W // 2 + 1, I["tube_grey"])


def _vanity(c, S, p, nb):
    D, H, W = c.D, c.H, c.W
    c.part(); c.box(1, 0, 1, D - 1, 1, W - 1, I["pc_black"])
    c.part(); c.shell(0, 1, 0, D - 1, 5, W, S.wood if p["var"] % 2 == 0 else S.panel, t=1, open_=("front",))
    zs = _split(0, W, 2 if nb == 1 else 4)
    nd = len(zs) - 1
    for i in range(nd):
        z1 = zs[i + 1] - (1 if i < nd - 1 else 0)
        c.part(); c.box(D - 1, 1, zs[i], D, 5, z1, _door_col(S, p, i))
    c.part(); c.box(0, 5, 0, D, 6, W, I["cer_white"])
    bz = _split(1, W - 1, nb)
    for i in range(nb):
        c.clear(1, 5, bz[i] + 1, D - 1, 6, bz[i + 1] - 1)
        c.box(1, 4, bz[i] + 1, D - 1, 5, bz[i + 1] - 1, I["cer_white"])
        zc = (bz[i] + bz[i + 1]) // 2
        c.part(); c.box(0, 6, zc, 1, H, zc + 1, I["tube_grey"]); c.box(1, H - 1, zc, 2, H, zc + 1, I["tube_grey"])


@asset("vanity_sink_75", "bathroom", (75, 100, 50), 35, BATH, RES, group="sink", clearance_cm=70)
def vanity_sink_75(c, S, p): _vanity(c, S, p, 1)


@asset("vanity_sink_120", "bathroom", (125, 100, 50), 55, BATH, RES, group="sink", clearance_cm=70, min_room_m2=7)
def vanity_sink_120(c, S, p): _vanity(c, S, p, 2)


@asset("bathtub", "bathroom", (75, 62, 175), 100, BATH, RES, group="bathtub", clearance_cm=70, min_room_m2=5,
       rotations=(0, 90, 180, 270), notes="enamelled steel/cast iron class; breaks into floor, 2 sides, 2 ends, rim")
def bathtub(c, S, p):
    D, H, W = c.D, c.H, c.W
    cer = I["cer_white"]
    c.part(); c.box(0, 0, 0, D, 1, W, cer)                                   # floor
    c.part(); c.box(0, 1, 0, D, H - 1, 1, cer)                                # side
    c.part(); c.box(0, 1, W - 1, D, H - 1, W, cer)                            # side
    c.part(); c.box(0, 1, 1, 1, H - 1, W - 1, cer)                            # tap end
    c.part(); c.box(D - 1, 1, 1, D, H - 1, W - 1, cer)                        # foot end
    c.part(); c.box(0, H - 1, 0, D, H, W, cer); c.clear(1, H - 1, 1, D - 1, H, W - 1)   # rim
    c.part(); c.box(0, H - 1, W // 2 - 1, 1, H, W // 2 + 1, I["tube_grey"])   # tap


@asset("shower_cabin", "bathroom", (100, 215, 100), 70, BATH, RES, group="shower", clearance_cm=80, wall="corner",
       min_room_m2=5)
def shower_cabin(c, S, p):
    D, H, W = c.D, c.H, c.W
    c.part(); c.box(0, 0, 0, D, 1, W, I["cer_white"]); c.clear(D // 2 - 1, 0, W // 2 - 1, D // 2 + 1, 1, W // 2 + 1)
    c.box(D // 2 - 1, 0, W // 2 - 1, D // 2 + 1, 1, W // 2 + 1, I["tube_grey"])
    c.part(); c.box(D - 1, 1, 0, D, H - 1, W, I["glass_clear"]); c.clear(D - 1, 1, 2, D, H - 1, 4)   # door opening
    c.part(); c.box(0, 1, W - 1, D, H - 1, W, I["glass_clear"])
    for (x, z) in ((D - 1, 0), (D - 1, W - 1), (0, W - 1), (D - 1, 4), (D - 1, 1)):
        c.part(); c.box(x, 1, z, x + 1, H, z + 1, I["tube_white"])
    c.part(); c.box(D - 1, H - 1, 0, D, H, W, I["tube_white"]); c.box(0, H - 1, W - 1, D, H, W, I["tube_white"])
    c.part(); c.box(0, H - 4, W - 2, 1, H - 1, W - 1, I["tube_grey"]); c.box(0, H - 4, W - 4, 2, H - 3, W - 1, I["tube_grey"])


@asset("mirror_bath", "bathroom", (75, 62, 12.5), 6, BATH + ["bedroom"], RES, group="mirror", wall="wall_mount",
       mount_y_cm=110, clearance_cm=0)
def mirror_bath(c, S, p):
    D, H, W = c.D, c.H, c.W
    fr = [I["pc_white"], S.wood, S.metal][p["var"] % 3]
    c.part(); c.box(0, 0, 0, 1, H, W, fr)
    c.part(); c.box(0, 1, 1, 1, H - 1, W - 1, I["mirror"])


@asset("towel_rack", "bathroom", (75, 37, 25), 2, BATH, RES, group="towel", wall="wall_mount", mount_y_cm=110,
       clearance_cm=0, default_flags=2)
def towel_rack(c, S, p):
    D, H, W = c.D, c.H, c.W
    c.part(); c.box(0, H - 1, 0, 1, H, W, I["tube_grey"])
    cols = [I["tx_blue"], I["tx_cream"], I["tx_red"]]
    for k, z0 in enumerate((1, W // 2 + 1)):
        c.part(); c.box(1, 0, z0, 2, H, min(W - 1, z0 + 2), cols[(p["var"] + k) % 3])


@asset("laundry_basket", "bathroom", (50, 62, 50), 3, BATH + ["bedroom"], RES, group="basket", wall="free",
       clearance_cm=0, default_flags=2)
def laundry_basket(c, S, p):
    cx = c.W / 2.0
    c.part(); c.cyl(cx, c.D / 2, min(c.W, c.D) / 2, 0, c.H, [I["pt_white"], I["pt_grey"], I["pt_black"]][p["var"] % 3], inner=min(c.W, c.D) / 2 - 1)
    c.part(); c.cyl(cx, c.D / 2, min(c.W, c.D) / 2 - 1, 0, 1, I["pt_white"])
    c.part(); c.cyl(cx, c.D / 2, min(c.W, c.D) / 2 - 1, 1, 3, [I["fabric_blue"], I["fabric_red"], I["fabric_stripe_white"]][p["var"] % 3])


@asset("bathroom_cabinet", "bathroom", (62, 75, 15), 8, BATH, RES, group="wall_cabinet", wall="wall_mount",
       mount_y_cm=130, clearance_cm=0)
def bathroom_cabinet(c, S, p):
    D, H, W = c.D, c.H, c.W
    c.part(); c.shell(0, 0, 0, D, H, W, S.wood if p["var"] % 2 == 0 else I["pc_white"], t=1, open_=("front",))
    c.part(); c.box(D - 1, 0, 0, D, H, W, I["mirror"])
