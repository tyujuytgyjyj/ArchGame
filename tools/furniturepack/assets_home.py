"""Residential furniture: living room, dining, bedroom, decor. 1 voxel = 12.5 cm.
Axes: x = depth (front +x, back x=0), y = up, z = width."""
import numpy as np

from registry import asset, RES
from palette import IDX as I

LIV, BED, KIT, BATH = ["living_room"], ["bedroom"], ["kitchen"], ["bathroom"]
LIVKIT = ["living_room", "kitchen"]


def _split(a, b, n):
    return [int(v) for v in np.linspace(a, b, n + 1)]


# ------------------------------------------------------------------ sofas ----
def _sofa(c, S, p, n):
    D, H, W = c.D, c.H, c.W
    cov = [S.up, S.lea, S.up2][p["var"] % 3]
    leg = S.metal if p["var"] != 1 else S.wood
    c.part(); c.legs(0, 0, D, W, 1, leg)
    c.part(); c.box(0, 1, 0, D, 2, W, S.wood)
    zs = _split(2, W - 2, n)
    for i in range(n):
        c.part(); c.rounded(0, 2, zs[i], 2, H, zs[i + 1], cov)             # back cushion
        c.part(); c.rounded(2, 2, zs[i], D, 4, zs[i + 1], cov)             # seat cushion
    for z0, z1 in ((0, 2), (W - 2, W)):
        c.part(); c.rounded(0, 2, z0, D, 5, z1, cov)                       # arm
    if p["var"] >= 1 and n >= 1:
        c.part(); c.rounded(2, 4, 2, 4, 6, 4 if W > 8 else 3, S.up2 if p["var"] == 1 else S.acc)
    if p["var"] == 2 and n >= 2:
        c.part(); c.rounded(2, 4, W - 4, 4, 6, W - 2, S.acc)


@asset("sofa_2seat", "living", (160, 87, 88), 45, LIV, RES, group="sofa", clearance_cm=80, notes="2-seater sofa")
def sofa_2seat(c, S, p): _sofa(c, S, p, 2)


@asset("sofa_3seat", "living", (212, 87, 88), 60, LIV, RES, group="sofa", clearance_cm=80, min_room_m2=12)
def sofa_3seat(c, S, p): _sofa(c, S, p, 3)


@asset("sofa_loveseat", "living", (137, 87, 88), 38, LIV + BED, RES, group="sofa", clearance_cm=70)
def sofa_loveseat(c, S, p): _sofa(c, S, p, 2)


@asset("armchair", "living", (87, 87, 88), 22, LIV + BED, RES, group="armchair", wall="free", clearance_cm=50)
def armchair(c, S, p): _sofa(c, S, p, 1)


@asset("armchair_wing", "living", (87, 112, 88), 25, LIV + BED, RES, group="armchair", wall="free", clearance_cm=50)
def armchair_wing(c, S, p):
    _sofa(c, S, p, 1)
    cov = [S.up, S.lea, S.up2][p["var"] % 3]
    c.part(); c.rounded(0, 5, 0, 2, c.H, 2, cov)
    c.part(); c.rounded(0, 5, c.W - 2, 2, c.H, c.W, cov)
    c.part(); c.rounded(0, 7, 2, 2, c.H, c.W - 2, cov)


@asset("sofa_corner", "living", (275, 87, 200), 90, LIV, RES, group="sofa", wall="corner", clearance_cm=80,
       min_room_m2=18)
def sofa_corner(c, S, p):
    D, H, W = c.D, c.H, c.W
    cov = [S.up, S.lea, S.up2][p["var"] % 3]
    arm = 7                                         # chaise leg width in z
    for (x, z) in ((0, 0), (6, 0), (0, W - 1), (D - 1, W - 1), (6, W - 7), (D - 1, W - 7), (0, W - 7)):
        c.part(); c.box(x, 0, z, x + 1, 1, z + 1, S.metal)
    c.part(); c.box(0, 1, 0, 7, 2, W, S.wood)       # main run along z
    c.part(); c.box(0, 1, W - arm, D, 2, W, S.wood)  # chaise leg along x
    zs = _split(2, W - arm, 3)
    for i in range(3):
        c.part(); c.rounded(0, 2, zs[i], 2, H, zs[i + 1], cov)
        c.part(); c.rounded(2, 2, zs[i], 7, 4, zs[i + 1], cov)
    c.part(); c.rounded(0, 2, W - arm, 2, H, W, cov)
    c.part(); c.rounded(2, 2, W - arm, D, 4, W - 2, cov)
    c.part(); c.rounded(0, 2, 0, 7, 5, 2, cov)       # left arm
    c.part(); c.rounded(2, 2, W - 2, D, 5, W, cov)    # outer chaise arm
    c.part(); c.rounded(2, 4, 2, 4, 6, 4, S.up2)


@asset("pouf", "living", (50, 38, 50), 4, LIV + BED, RES, wall="free", clearance_cm=30, group="pouf")
def pouf(c, S, p):
    cov = [S.up2, S.acc, S.up][p["var"] % 3]
    c.part(); c.cyl(c.W / 2, c.D / 2, min(c.W, c.D) / 2, 0, c.H, cov)


# ----------------------------------------------------------------- tables ----
def _table(c, x0, z0, x1, z1, h, top, leg, top_t=1, apron=True, leg_t=1, apron_mat=None, glass=False):
    """Generic 4-leg table; top surface at y = h. Parts: apron, each leg, top. Legs are drawn after the apron so
    they keep their full length (a leg shorter than 3 voxels would turn into dust)."""
    short = (h - top_t) < 3                       # legs under 3 voxels: one shared "base" part
    if apron and (x1 - x0) > 3 and (z1 - z0) > 3:
        c.part()
        a = apron_mat or leg
        ay = h - top_t - 1
        c.box(x0, ay, z0, x1, ay + 1, z0 + 1, a); c.box(x0, ay, z1 - 1, x1, ay + 1, z1, a)
        c.box(x0, ay, z0, x0 + 1, ay + 1, z1, a); c.box(x1 - 1, ay, z0, x1, ay + 1, z1, a)
    if short:
        c.part()
    for (x, z) in ((x0, z0), (x1 - leg_t, z0), (x0, z1 - leg_t), (x1 - leg_t, z1 - leg_t)):
        if not short:
            c.part()
        c.box(x, 0, z, x + leg_t, h - top_t, z + leg_t, leg)
    c.part(); c.box(x0, h - top_t, z0, x1, h, z1, top)
    c.tags["surface"] = h


@asset("coffee_table", "living", (112, 50, 62), 18, LIV, RES, wall="free", clearance_cm=40, surface=True,
       group="coffee_table")
def coffee_table(c, S, p):
    D, W = c.D, c.W
    v = p["var"] % 3
    top = [S.wood, I["glass_clear"], S.lam][v]
    _table(c, 0, 0, D, W, c.H, top, S.metal if v == 1 else S.wood2, apron=(v != 1), leg_t=1)
    if v == 0:      # lower shelf
        c.part(); c.box(0, 1, 0, D, 2, W, S.wood2)


@asset("coffee_table_round", "living", (87, 50, 87), 15, LIV, RES, wall="free", clearance_cm=40, surface=True,
       group="coffee_table")
def coffee_table_round(c, S, p):
    D, W = c.D, c.W
    v = p["var"] % 3
    c.part(); c.cyl(W / 2, D / 2, 1.0, 0, c.H - 1, S.metal if v else S.wood2)
    c.part(); c.cyl(W / 2, D / 2, min(W, D) / 2, c.H - 1, c.H, [S.wood, I["glass_clear"], S.lam][v])
    c.part(); c.cyl(W / 2, D / 2, 2.5, 0, 1, S.metal if v else S.wood2)
    c.tags["surface"] = c.H


@asset("side_table", "living", (50, 62, 50), 6, LIV + BED, RES, wall="free", clearance_cm=30, surface=True,
       group="side_table")
def side_table(c, S, p):
    _table(c, 0, 0, c.D, c.W, c.H, [S.wood, S.lam, S.wood2][p["var"] % 3], S.metal, apron=False)


# --------------------------------------------------------------- TV stands ----
def _tv(c, x0, y0, z0, w, h, S, big=False):
    """Flat TV, 1 voxel thick screen on a short neck + foot. Front +x."""
    c.part(); c.box(x0 + 1, y0, z0 + w // 2 - 2, x0 + 2, y0 + 1, z0 + w // 2 + 2, S.pc)           # foot
    c.part(); c.box(x0 + 1, y0 + 1, z0 + w // 2 - 1, x0 + 2, y0 + 2, z0 + w // 2 + 1, S.pc)       # neck
    c.part(); c.box(x0, y0 + 2, z0, x0 + 1, y0 + 2 + h, z0 + w, S.pc)                             # bezel
    c.part(); c.box(x0 + 1, y0 + 2, z0 + 1, x0 + 2, y0 + 1 + h, z0 + w - 1, I["glass_dark"])      # screen


def _stand(c, S, p, W, H, D):
    body = [S.wood, S.wood2, S.panel][p["var"] % 3]
    c.part(); c.legs(0, 0, D, W, 1, S.metal if p["var"] % 3 == 1 else body)
    c.part(); c.shell(0, 1, 0, D, H, W, body, t=1, open_=("front",))
    mid = W // 2
    c.part(); c.box(1, 1, mid, D - 1, H - 1, mid + 1, body)              # divider
    c.part(); c.box(1, 2, 1, D - 1, 3, W - 1, body) if H > 4 else None   # shelf
    c.tags["surface"] = H


@asset("tv_stand_low", "living", (150, 50, 40), 30, LIV + BED, RES, group="tv_stand", surface=True, clearance_cm=60,
       stack_on=("floor",))
def tv_stand_low(c, S, p):
    _stand(c, S, p, c.W, 4, c.D)


@asset("tv_stand_tv_32", "living", (150, 100, 40), 45, LIV + BED, RES, group="tv_stand", clearance_cm=150)
def tv_stand_tv_32(c, S, p):
    D, W = c.D, c.W
    _stand(c, S, p, W, 4, D)
    _tv(c, 1, 4, W // 2 - 3, 6, 4, S)


@asset("tv_stand_tv_55", "living", (170, 125, 40), 55, LIV, RES, group="tv_stand", clearance_cm=200, min_room_m2=14)
def tv_stand_tv_55(c, S, p):
    D, W = c.D, c.W
    _stand(c, S, p, W, 4, D)
    _tv(c, 1, 4, W // 2 - 6, 12, 7, S)


@asset("tv_32", "living", (75, 50, 25), 6, LIV + BED, RES, wall="wall", surface=False,
       stack_on=("tv_stand", "dresser", "sideboard", "desk"), default_flags=2, group="tv")
def tv_32(c, S, p):
    _tv(c, 0, 0, 0, c.W, 4, S)


@asset("tv_55", "living", (125, 75, 25), 14, LIV, RES, wall="wall", stack_on=("tv_stand", "sideboard"),
       default_flags=2, group="tv")
def tv_55(c, S, p):
    _tv(c, 0, 0, 0, c.W, 7, S)


# ---------------------------------------------------------------- shelves ----
def _books(c, x0, x1, y0, h, z0, z1, rng):
    """One row of books = one part (a row falls as a clump)."""
    cols = ["bk_red", "bk_blue", "bk_green", "bk_brown", "bk_cream", "bk_black"]
    c.part()
    z = z0
    while z < z1:
        w = rng.choice((1, 1, 2))
        w = min(w, z1 - z)
        if rng.random() < 0.12:
            z += 1                                  # gap
            continue
        bh = max(1, min(h, rng.choice((h, h, h - 1))))
        c.box(x0, y0, z, x1, y0 + bh, z + w, I[rng.choice(cols)])
        z += w


def _bookshelf(c, S, p, books=True, full=True):
    D, H, W = c.D, c.H, c.W
    body = [S.wood, S.wood2, S.panel][p["var"] % 3]
    c.part(); c.box(0, 0, 0, D, 1, W, body)                              # plinth/base
    c.part(); c.box(0, 1, 0, D, H, 1, body); c.box(0, 1, W - 1, D, H, W, body)   # sides
    c.part(); c.box(0, 1, 1, 1, H, W - 1, body)                          # thin back
    c.part(); c.box(0, H - 1, 1, D, H, W - 1, body)                      # top
    gap = 4
    ys = list(range(1, H - 1, gap))
    for y in ys[1:]:
        c.part(); c.box(1, y, 1, D, y + 1, W - 1, body)                   # shelf boards
    rows = [1] + ys[1:]
    if books:
        for i, y in enumerate(rows):
            top = (ys[i + 1] if i + 1 < len(ys) else H - 1)
            if not full and i % 2 == 1:
                continue
            _books(c, 1, D - 1, y + (0 if i == 0 else 1), min(3, top - y - 2 if i else top - y - 1), 1, W - 1, c.rng)
    c.tags["surface"] = H


@asset("bookshelf_tall", "living", (87, 200, 32), 55, LIV + BED, RES, group="bookshelf", clearance_cm=60)
def bookshelf_tall(c, S, p): _bookshelf(c, S, p)


@asset("bookshelf_wide", "living", (150, 175, 32), 65, LIV + BED, RES, group="bookshelf", clearance_cm=60)
def bookshelf_wide(c, S, p): _bookshelf(c, S, p, full=(p["var"] != 2))


@asset("bookshelf_low", "living", (100, 87, 32), 28, LIV + BED, RES, group="bookshelf", surface=True)
def bookshelf_low(c, S, p): _bookshelf(c, S, p)


@asset("bookshelf_empty", "living", (87, 150, 32), 30, LIV + BED, RES, group="bookshelf")
def bookshelf_empty(c, S, p): _bookshelf(c, S, p, books=False)


# ------------------------------------------------------------------- dining ---
@asset("dining_table_4", "dining", (125, 75, 85), 28, LIVKIT, RES, wall="free", clearance_cm=90, surface=True,
       group="dining_table", min_room_m2=9)
def dining_table_4(c, S, p):
    _table(c, 0, 0, c.D, c.W, c.H, [S.wood, S.lam, I["glass_clear"]][p["var"] % 3],
           S.wood2 if p["var"] % 3 != 2 else S.metal, leg_t=1)


@asset("dining_table_6", "dining", (175, 75, 90), 40, LIVKIT, RES, wall="free", clearance_cm=90, surface=True,
       group="dining_table", min_room_m2=14)
def dining_table_6(c, S, p):
    _table(c, 0, 0, c.D, c.W, c.H, [S.wood, S.lam, S.wood2][p["var"] % 3], S.wood2 if p["var"] != 1 else S.metal)


def _chair(c, S, p, seat_h=4, back_h=8, up_seat=True, legm=None):
    D, W = c.D, c.W
    legm = legm or (S.wood2 if p["var"] % 3 != 1 else S.metal)
    for (x, z) in ((0, 0), (D - 1, 0), (0, W - 1), (D - 1, W - 1)):
        c.part(); c.box(x, 0, z, x + 1, seat_h - 1, z + 1, legm)
    c.part(); c.box(0, seat_h - 1, 0, D, seat_h, W, S.wood)                     # seat board
    c.part(); c.box(0, seat_h, 0, 1, back_h, 1, legm); c.box(0, seat_h, W - 1, 1, back_h, W, legm)   # back posts
    c.part(); c.box(0, seat_h + 2, 1, 1, back_h - 1, W - 1, [S.wood, S.up, S.wood2][p["var"] % 3])   # back panel


@asset("dining_chair", "dining", (50, 100, 50), 6, LIVKIT, RES, wall="free", clearance_cm=45, group="chair")
def dining_chair(c, S, p): _chair(c, S, p)


@asset("dining_chair_padded", "dining", (50, 100, 50), 7, LIVKIT, RES, wall="free", clearance_cm=45, group="chair")
def dining_chair_padded(c, S, p):
    _chair(c, S, p)
    c.part(); c.rounded(1, 4, 1, c.D, 5, c.W - 1, [S.up, S.up2, S.lea][p["var"] % 3])


@asset("bar_stool", "dining", (40, 75, 40), 6, LIVKIT, RES, wall="free", clearance_cm=40, group="stool")
def bar_stool(c, S, p):
    c.part(); c.cyl(c.W / 2, c.D / 2, 1.6, c.H - 1, c.H, [S.up, S.lea, S.up2][p["var"] % 3])
    c.part(); c.cyl(c.W / 2, c.D / 2, 0.6, 1, c.H - 1, S.metal)
    c.part(); c.cyl(c.W / 2, c.D / 2, 2.2, 0, 1, S.metal)
    c.part(); c.cyl(c.W / 2, c.D / 2, 1.6, 3, 4, S.metal, inner=0.8)


@asset("sideboard", "dining", (160, 87, 45), 55, LIVKIT, RES, group="sideboard", surface=True, clearance_cm=70)
def sideboard(c, S, p):
    D, H, W = c.D, c.H, c.W
    body = [S.wood, S.wood2, S.panel][p["var"] % 3]
    c.part(); c.legs(0, 0, D, W, 1, body)
    c.part(); c.shell(0, 1, 0, D, H, W, body, t=1, open_=("front",))
    n = 3 if W >= 12 else 2
    zs = _split(1, W - 1, n)
    for i in range(n):
        c.part(); c.box(D - 1, 2, zs[i], D, H - 1, zs[i + 1], [S.wood2, S.wood, S.panel][(p["var"] + i) % 3])
        c.clear(D - 1, 2, zs[i], D, H - 1, zs[i] + 1) if i else None
    c.tags["surface"] = H


# ---------------------------------------------------------------- bedroom -----
def _bed(c, S, p, head_h, rails=True):
    D, H, W = c.D, c.H, c.W
    var = p["var"] % 3
    body = [S.wood, S.wood2, S.panel][var]
    for (x, z) in ((0, 0), (D - 1, 0), (0, W - 1), (D - 1, W - 1)):
        c.part(); c.box(x, 0, z, x + 1, 1, z + 1, body)
    c.part(); c.box(0, 1, 0, D, 2, W, body)                                    # slat base
    c.part(); c.box(0, 1, 0, 1, head_h, W, body)                               # headboard
    c.part(); c.box(D - 1, 1, 0, D, 3, W, body)                                # footboard
    c.part(); c.rounded(1, 2, 0, D - 1, 4, W, S.up if var == 0 else I["up_cream"], r=1)   # mattress
    npil = max(1, W // 5)
    zs = _split(1, W - 1, npil)
    for i in range(npil):
        c.part(); c.rounded(1, 4, zs[i], 3, 5, zs[i + 1], [S.up2, I["up_cream"], S.up][(var + i) % 3])
    c.part(); c.box(5, 4, 0, D - 1, 5, W, [S.acc, I["fabric_stripe_white"], I["fabric_blue"]][var])   # blanket
    c.tags["surface"] = 4


@asset("bed_single", "bedroom", (90, 87, 200), 45, BED, RES, group="bed", clearance_cm=60, min_room_m2=7)
def bed_single(c, S, p): _bed(c, S, p, 7)


@asset("bed_double", "bedroom", (160, 87, 205), 75, BED, RES, group="bed", clearance_cm=70, min_room_m2=10)
def bed_double(c, S, p): _bed(c, S, p, 8)


@asset("bed_king", "bedroom", (180, 100, 210), 90, BED, RES, group="bed", clearance_cm=70, min_room_m2=13)
def bed_king(c, S, p): _bed(c, S, p, 8)


@asset("bed_bunk", "bedroom", (100, 175, 205), 85, BED, RES, group="bed", clearance_cm=70, min_room_m2=8)
def bed_bunk(c, S, p):
    D, H, W = c.D, c.H, c.W
    body = [S.wood, S.wood2, S.metal][p["var"] % 3]
    for (x, z) in ((0, 0), (D - 1, 0), (0, W - 1), (D - 1, W - 1)):
        c.part(); c.box(x, 0, z, x + 1, H, z + 1, body)                      # posts
    for y0 in (1, 8):
        c.part(); c.box(0, y0, 0, D, y0 + 1, W, body)                        # slat bases
        c.part(); c.rounded(1, y0 + 1, 1, D - 1, y0 + 3, W - 1, S.up)        # mattress
        c.part(); c.rounded(1, y0 + 3, 1, 3, y0 + 4, W - 1, S.up2)           # pillow
    c.part(); c.box(1, 10, W - 1, D - 1, 12, W, body)                         # top guard rail
    c.part(); c.box(D - 1, 3, 1, D, 8, 2, body)                               # ladder rails
    for y in (4, 6):
        c.box(D - 1, y, 1, D, y + 1, 3, body)


@asset("wardrobe_2door", "bedroom", (100, 200, 55), 70, BED, RES, group="wardrobe", clearance_cm=80)
def wardrobe_2door(c, S, p): _wardrobe(c, S, p, 2)


@asset("wardrobe_3door", "bedroom", (150, 200, 58), 95, BED, RES, group="wardrobe", clearance_cm=90, min_room_m2=9)
def wardrobe_3door(c, S, p): _wardrobe(c, S, p, 3)


def _wardrobe(c, S, p, nd):
    D, H, W = c.D, c.H, c.W
    body = [S.wood, S.wood2, S.panel][p["var"] % 3]
    door = [S.wood2, S.wood, I["fp_white"]][p["var"] % 3]
    c.part(); c.shell(0, 0, 0, D - 1, H, W, body, t=1, open_=("front",))
    c.part(); c.box(1, 11, 1, D - 1, 12, W - 1, body)                          # shelf
    c.part(); c.cyl_z(10.5, D / 2 - 0.5, 0.5, 1, W - 1, S.metal)             # hanging rail
    c.part()                                                                   # clothes
    zs = _split(1, W - 1, nd)
    for i in range(nd):
        if i % 2 == 0 or nd == 2:
            for k in range(2):
                za = zs[i] + 1 + k * max(1, (zs[i + 1] - zs[i]) // 2)
                c.box(2, 6, za, D - 2, 10, min(za + 1, W - 1), I[["fabric_blue", "fabric_red", "fabric_stripe_white"][(i + k) % 3]])
    for i in range(nd):
        z1 = zs[i + 1] - (1 if i < nd - 1 else 0)
        c.part(); c.box(D - 1, 0, zs[i], D, H, z1, door)
        c.box(D - 1, 7, z1 - 2 if i % 2 == 0 else zs[i] + 1, D, 9, z1 - 1 if i % 2 == 0 else zs[i] + 2, S.metal)  # handle


@asset("nightstand", "bedroom", (50, 55, 40), 12, BED, RES, group="nightstand", surface=True, clearance_cm=40)
def nightstand(c, S, p):
    D, H, W = c.D, c.H, c.W
    body = [S.wood, S.wood2, S.panel][p["var"] % 3]
    c.part(); c.legs(0, 0, D, W, 1, S.metal if p["var"] == 1 else body)
    c.part(); c.shell(0, 1, 0, D, H, W, body, t=1, open_=("front",))
    c.part(); c.box(D - 1, 1, 1, D, 3, W - 1, S.wood2)
    c.part(); c.box(D - 1, 3, 1, D, H - 1, W - 1, S.wood)
    c.clear(D - 1, 3, 1, D, 4, W - 1) if H > 5 else None
    c.tags["surface"] = H


def _dresser(c, S, p, rows):
    D, H, W = c.D, c.H, c.W
    body = [S.wood, S.wood2, S.panel][p["var"] % 3]
    c.part(); c.legs(0, 0, D, W, 1, S.metal if p["var"] == 1 else body)
    c.part(); c.shell(0, 1, 0, D, H, W, body, t=1, open_=("front",))
    ys = _split(1, H - 1, rows)
    cols = 2 if W >= 8 else 1
    zs = _split(1, W - 1, cols)
    for r in range(rows):
        for k in range(cols):
            c.part(); c.box(D - 1, ys[r], zs[k], D, ys[r + 1], zs[k + 1], [S.wood2, S.wood, S.panel][(p["var"] + r) % 3])
            c.clear(D - 1, ys[r], zs[k], D, ys[r] + 1, zs[k + 1]) if r else None
            c.box(D - 1, (ys[r] + ys[r + 1]) // 2, (zs[k] + zs[k + 1]) // 2, D, (ys[r] + ys[r + 1]) // 2 + 1,
                  (zs[k] + zs[k + 1]) // 2 + 1, S.metal)
    c.tags["surface"] = H


@asset("dresser_6", "bedroom", (120, 100, 50), 55, BED, RES, group="dresser", surface=True, clearance_cm=70)
def dresser_6(c, S, p): _dresser(c, S, p, 3)


@asset("dresser_low", "bedroom", (150, 75, 45), 48, BED + LIV, RES, group="dresser", surface=True, clearance_cm=70)
def dresser_low(c, S, p): _dresser(c, S, p, 2)


@asset("dresser_tall", "bedroom", (75, 125, 45), 40, BED, RES, group="dresser", surface=True, clearance_cm=70)
def dresser_tall(c, S, p): _dresser(c, S, p, 4)


@asset("desk_home", "bedroom", (120, 75, 60), 25, BED + LIV, RES, group="desk", surface=True, clearance_cm=90)
def desk_home(c, S, p):
    D, H, W = c.D, c.H, c.W
    _table(c, 0, 0, D, W, H, [S.lam, S.wood, S.wood2][p["var"] % 3], S.metal, apron=False)
    c.part(); c.box(0, 0, W - 4, D, H - 1, W - 3, S.wood)                       # drawer side panel
    c.part(); c.box(0, 3, 0, 1, H - 1, W - 4, S.wood)                           # modesty panel


@asset("chest_trunk", "bedroom", (100, 50, 50), 20, BED + LIV, RES, group="chest", wall="wall", surface=True,
       clearance_cm=60)
def chest_trunk(c, S, p):
    c.part(); c.shell(0, 0, 0, c.D, c.H - 1, c.W, [S.wood, S.wood2, S.lea][p["var"] % 3], t=1, open_=("top",))
    c.part(); c.box(0, c.H - 1, 0, c.D, c.H, c.W, [S.wood2, S.wood, S.lea][p["var"] % 3])
    c.part(); c.box(c.D - 1, 2, c.W // 2, c.D, 3, c.W // 2 + 1, S.metal)
    c.tags["surface"] = c.H


@asset("mirror_standing", "bedroom", (62, 170, 25), 12, BED, RES, group="mirror", wall="wall", clearance_cm=60)
def mirror_standing(c, S, p):
    D, H, W = c.D, c.H, c.W
    fr = [S.wood, S.wood2, S.metal][p["var"] % 3]
    c.part(); c.box(0, 0, 0, 2, 1, W, fr)                                     # foot
    c.part(); c.box(0, 1, 0, 1, H, 1, fr); c.box(0, 1, W - 1, 1, H, W, fr); c.box(0, H - 1, 0, 1, H, W, fr)
    c.box(0, 1, 0, 1, 2, W, fr)
    c.part(); c.box(0, 2, 1, 1, H - 1, W - 1, I["mirror"])
    c.part(); c.box(1, 0, 0, 2, 1, 1, fr); c.box(1, 0, W - 1, 2, 1, W, fr)


# ------------------------------------------------------------------- decor ----
def _plant(c, S, p, pot_h, pot_r, crown_ry, crown_r, trunk=0):
    D, W, H = c.D, c.W, c.H
    cx, cz = W / 2.0, D / 2.0
    pot = [I["pt_white"], I["pt_grey"], I["pt_black"]][p["var"] % 3]
    c.part(); c.cyl(cz, cx, pot_r, 0, pot_h, pot, inner=pot_r - 1)
    c.part(); c.cyl(cz, cx, pot_r, 0, 1, pot)
    c.cyl(cz, cx, pot_r - 1, pot_h - 1, pot_h, I["pt_black"])
    c.part(); c.cyl(cz, cx, 0.75, pot_h, pot_h + trunk + int(crown_ry), I["bark_0"] if trunk else I["foliage_green_0"])   # stem to crown centre
    c.part()
    fol = I[["foliage_green_1", "foliage_palm_1", "grass_hedge_1"][p["var"] % 3]]
    c.ellipsoid(cx, pot_h + trunk + crown_ry, cz, crown_r, crown_ry, crown_r, fol, hole=0.15, inner=0.6)
    c.keep_grounded()


@asset("plant_small", "decor", (50, 62, 50), 4, LIV + BED + ["office_open", "office_private", "lobby"],
       RES + ["office", "tower", "shop"], wall="free", clearance_cm=20,
       stack_on=("floor", "table", "shelf", "desk", "counter", "dresser"), default_flags=2, group="plant")
def plant_small(c, S, p): _plant(c, S, p, 2, 1.8, 1.8, 1.9)


@asset("plant_medium", "decor", (100, 125, 100), 18, LIV + BED + ["office_open", "office_private", "lobby", "shop_floor"],
       RES + ["office", "tower", "shop"], wall="free", clearance_cm=30, group="plant")
def plant_medium(c, S, p): _plant(c, S, p, 3, 2.6, 2.6, 3.2, trunk=1)


@asset("plant_large", "decor", (125, 200, 125), 40, LIV + ["lobby", "shop_floor", "office_open"],
       RES + ["office", "tower", "shop"], wall="free", clearance_cm=40, group="plant", min_room_m2=12)
def plant_large(c, S, p): _plant(c, S, p, 4, 3.6, 4.0, 4.4, trunk=3)


@asset("floor_lamp", "decor", (37, 160, 37), 8, LIV + BED, RES, wall="free", clearance_cm=20, group="lamp",
       default_flags=2)
def floor_lamp(c, S, p):
    cx = c.W / 2.0
    c.part(); c.cyl(cx, cx, 1.8, 0, 1, S.metal)
    c.part(); c.cyl(cx, cx, 0.5, 1, c.H - 3, S.metal)
    c.part(); c.cyl(cx, cx, 2.4, c.H - 3, c.H - 1, [S.up2, I["up_cream"], S.acc][p["var"] % 3], inner=1.4)
    c.part(); c.cyl(cx, cx, 1.2, c.H - 3, c.H - 2, I["light_warm"])


@asset("table_lamp", "decor", (30, 50, 30), 5, LIV + BED, RES, wall="free", clearance_cm=10, group="lamp",
       stack_on=("table", "desk", "dresser", "nightstand", "shelf", "sideboard"), default_flags=2)
def table_lamp(c, S, p):
    cx = c.W / 2.0
    c.part(); c.cyl(cx, cx, 1.2, 0, 2, [S.wood2, I["cer_white"], S.metal][p["var"] % 3])
    c.part(); c.cyl(cx, cx, 1.9, 2, c.H, [I["up_cream"], S.up2, S.acc][p["var"] % 3], inner=1.0)
    c.part(); c.cyl(cx, cx, 0.8, 2, 3, I["light_warm"])


@asset("curtain_pair", "decor", (150, 225, 12), 6, LIV + BED, RES, wall="wall_mount", mount_y_cm=15, clearance_cm=0,
       group="curtain", default_flags=1)
def curtain_pair(c, S, p):
    D, H, W = c.D, c.H, c.W
    col = I[["tx_blue", "tx_red", "tx_cream"][p["var"] % 3]]
    c.part(); c.box(0, H - 1, 0, 1, H, W, S.metal)                              # rod
    for z0, z1 in ((0, W // 2 - 1), (W // 2 + 1, W)):
        c.part()
        c.box(0, 0, z0, 1, H - 1, z1, col)
        for z in range(z0, z1, 2):
            c.clear(0, 0, z, 1, H // 3, z + 1)                                   # pleat gaps near the bottom


@asset("rug_rect_s", "decor", (125, 12.5, 190), 3, LIV + BED, RES, wall="free", clearance_cm=0, group="rug",
       default_flags=1, notes="1 voxel = 12.5 cm tall: decorative, can be skipped by density slider")
def rug_rect_s(c, S, p): _rug(c, S, p)


@asset("rug_rect_l", "decor", (200, 12.5, 300), 6, LIV, RES, wall="free", clearance_cm=0, group="rug",
       min_room_m2=14)
def rug_rect_l(c, S, p): _rug(c, S, p)


def _rug(c, S, p):
    D, W = c.D, c.W
    v = p["var"] % 3
    base = [I["tx_red"], I["tx_blue"], I["tx_cream"]][v]
    border = [I["tx_cream"], I["tx_cream"], I["tx_green"]][v]
    c.part(); c.box(0, 0, 0, D, 1, W, border)
    c.box(1, 0, 1, D - 1, 1, W - 1, base)
    c.box(2, 0, 2, D - 2, 1, W - 2, border) if v == 1 and D > 6 and W > 6 else None


@asset("rug_round", "decor", (150, 12.5, 150), 3, LIV + BED, RES, wall="free", clearance_cm=0, group="rug")
def rug_round(c, S, p):
    c.part(); c.cyl(c.W / 2, c.D / 2, c.W / 2, 0, 1, [I["tx_red"], I["tx_blue"], I["tx_cream"]][p["var"] % 3])
    c.cyl(c.W / 2, c.D / 2, c.W / 2 - 2, 0, 1, I["tx_cream"] if p["var"] % 3 != 2 else I["tx_green"])


def _box(c, S, p, w, h, d):
    col = [I["cb_brown"], I["cb_brown"], I["cb_brown"]][p["var"] % 3]
    c.part(); c.shell(0, 0, 0, c.D, c.H, c.W, col, t=1) if min(c.D, c.W, c.H) >= 3 else c.box(0, 0, 0, c.D, c.H, c.W, col)
    c.part(); c.box(0, c.H - 1, c.W // 2, c.D, c.H, c.W // 2 + 1, I["cb_brown"])


@asset("box_small", "decor", (37, 37, 37), 3, LIV + BED + ["storage"], RES + ["warehouse", "shop"], wall="free",
       clearance_cm=0, group="box", default_flags=2, stack_on=("floor", "shelf", "box", "wardrobe", "pallet"))
def box_small(c, S, p): _box(c, S, p, 3, 3, 3)


@asset("box_medium", "decor", (50, 50, 62), 6, LIV + BED + ["storage"], RES + ["warehouse", "shop"], wall="free",
       clearance_cm=0, group="box", default_flags=2, stack_on=("floor", "shelf", "box", "pallet"))
def box_medium(c, S, p): _box(c, S, p, 4, 4, 5)


@asset("box_large", "decor", (75, 62, 75), 10, LIV + BED + ["storage"], RES + ["warehouse", "shop"], wall="free",
       clearance_cm=0, group="box", default_flags=2, stack_on=("floor", "pallet"))
def box_large(c, S, p): _box(c, S, p, 6, 5, 6)
