"""Generic building assets: interior doors, railings, lights, wall decor, bins. 1 voxel = 12.5 cm."""
from registry import asset, RES, OFF, SHOP, WARE, CTRL
from palette import IDX as I
from assets_home import _split

ALLBT = RES + OFF + SHOP + WARE + CTRL
ANY = ["any"]


# -------------------------------------------------------------------- doors ---
# The city leaves 4 x 9 voxel (25 cm) openings = 1.0 x 2.25 m in 25 cm walls. These doors are 8 x 18 voxels
# (12.5 cm) and 2 voxels deep, so they drop exactly into such an opening (pivot = centre of the opening).
def _door(c, S, p, leaf, frame, glass=False, panels=True, metal=False):
    D, H, W = c.D, c.H, c.W
    c.part(); c.box(0, 0, 0, D, H, 1, frame); c.box(0, 0, W - 1, D, H, W, frame); c.box(0, H - 1, 0, D, H, W, frame)  # frame
    c.part(); c.box(0, 0, 1, 1, H - 1, W - 1, leaf)                                                  # leaf (x 0..1)
    if glass:
        c.clear(0, 3, 2, 1, H - 3, W - 2)
        c.part(); c.box(0, 3, 2, 1, H - 3, W - 2, I["glass_clear"])
    elif panels:
        for (y0, y1) in ((2, 8), (10, H - 3)):
            c.clear(0, y0, 2, 1, y0 + 1, W - 2); c.clear(0, y1 - 1, 2, 1, y1, W - 2)
            c.clear(0, y0, 2, 1, y1, 3); c.clear(0, y0, W - 3, 1, y1, W - 2)
    c.part(); c.box(1, 8, W - 3, 2, 9, W - 2, S.metal)                                              # handle stub (leaf side)
    c.box(0, 8, W - 3, 1, 9, W - 2, S.metal)
    c.part(); c.box(0, 3, 1, 1, 4, 2, S.metal); c.box(0, H - 5, 1, 1, H - 4, 2, S.metal)             # hinges
    c.keep_largest()


@asset("door_wood_panel", "door", (100, 225, 25), 25, ANY, ALLBT, wall="opening", sset="home", clearance_cm=100,
       default_flags=1, rotations=(0, 180), group="door")
def door_wood_panel(c, S, p): _door(c, S, p, [S.wood2, S.wood, I["fp_walnut"]][p["var"] % 3], S.wood)


@asset("door_white", "door", (100, 225, 25), 22, ANY, ALLBT, wall="opening", sset="home", clearance_cm=100,
       default_flags=1, rotations=(0, 180), group="door")
def door_white(c, S, p): _door(c, S, p, I["fp_white"], I["fp_white"] if p["var"] % 2 == 0 else I["fp_grey"], panels=p["var"] % 3 != 2)


@asset("door_glass_office", "door", (100, 225, 25), 40, ["office_open", "office_private", "meeting_room", "lobby", "any"],
       OFF + CTRL + SHOP, wall="opening", sset="office", clearance_cm=100, default_flags=1, rotations=(0, 180),
       group="door")
def door_glass_office(c, S, p): _door(c, S, p, I["pt_grey"], I["tube_dark"] if p["var"] % 2 else I["tube_grey"], glass=True)


@asset("door_steel", "door", (100, 225, 25), 45, ["storage", "warehouse_floor", "hangar_floor", "control_room", "any"],
       WARE + CTRL + ["tower"], wall="opening", sset="industrial", clearance_cm=100, default_flags=1,
       rotations=(0, 180), group="door")
def door_steel(c, S, p):
    leaf = I[["container_blue", "container_green", "sheet_grey_1"][p["var"] % 3]]
    _door(c, S, p, leaf, I["tube_dark"], panels=False)


@asset("door_shop_glass", "door", (100, 225, 25), 45, ["shop_floor", "any"], SHOP + OFF, wall="opening", sset="office",
       clearance_cm=100, default_flags=1, rotations=(0, 180), group="door")
def door_shop_glass(c, S, p): _door(c, S, p, I["pt_black"], I["tube_grey"], glass=True)


# ---------------------------------------------------------------- railings ----
def _rail(c, S, p, n_posts_step=4):
    D, H, W = c.D, c.H, c.W
    post = [S.metal, S.wood, I["tube_dark"]][p["var"] % 3]
    for z in list(range(0, W, n_posts_step)) + [W - 1]:
        c.part(); c.box(0, 0, z, 1, H - 1, z + 1, post)
    c.part(); c.box(0, H - 1, 0, 1, H, W, post)
    c.part(); c.box(0, 1, 0, 1, 2, W, post)
    c.part()
    for z in range(2, W - 1, 2):
        if z % n_posts_step:
            c.box(0, 2, z, 1, H - 1, z + 1, I["pt_grey"])
    c.keep_largest()


@asset("stair_railing_100", "railing", (100, 87, 12.5), 10, ["stairwell", "any"], ALLBT, wall="free", sset="home",
       clearance_cm=0, group="railing", rotations=(0, 90, 180, 270))
def stair_railing_100(c, S, p): _rail(c, S, p)


@asset("stair_railing_200", "railing", (200, 87, 12.5), 20, ["stairwell", "any"], ALLBT, wall="free", sset="home",
       clearance_cm=0, group="railing", rotations=(0, 90, 180, 270))
def stair_railing_200(c, S, p): _rail(c, S, p)


@asset("handrail_wall_200", "railing", (200, 12.5, 12.5), 7, ["stairwell", "any"], ALLBT, wall="wall_mount",
       mount_y_cm=90, sset="home", clearance_cm=0, group="railing")
def handrail_wall_200(c, S, p):
    c.part(); c.box(0, 0, 0, 1, 1, c.W, [c.rng and I["tube_grey"], I["tube_dark"], I["tube_grey"]][p["var"] % 3])


# ------------------------------------------------------------------- lights ---
@asset("ceiling_light_panel", "light", (62, 12.5, 62), 6, ["any"], ALLBT, wall="ceiling", sset="office", clearance_cm=0,
       group="light", default_flags=1)
def ceiling_light_panel(c, S, p):
    D, W = c.D, c.W
    c.part(); c.box(0, 0, 0, D, 1, W, I["pc_white"] if p["var"] % 3 else I["pc_grey"])
    c.part(); c.box(1, 0, 1, D - 1, 1, W - 1, I["light_cool"] if p["var"] % 2 == 0 else I["light_warm"])


@asset("ceiling_light_tube", "light", (125, 12.5, 25), 5, ["any"], ALLBT, wall="ceiling", sset="office",
       clearance_cm=0, group="light")
def ceiling_light_tube(c, S, p):
    c.part(); c.box(0, 0, 0, c.D, 1, c.W, I["pc_white"])
    c.part(); c.box(c.D - 1 if c.D > 1 else 0, 0, 1, c.D, 1, c.W - 1, I["light_cool"]) if c.D > 1 else c.box(0, 0, 1, 1, 1, c.W - 1, I["light_cool"])


@asset("ceiling_light_pendant", "light", (37, 50, 37), 3, ["living_room", "kitchen", "bedroom", "lobby", "shop_floor"],
       RES + SHOP + OFF, wall="ceiling", sset="home", clearance_cm=0, group="light")
def ceiling_light_pendant(c, S, p):
    D, H, W = c.D, c.H, c.W
    cx = W / 2.0
    c.part(); c.cyl(cx, cx, 0.5, H - 2, H, S.metal)
    c.cyl(cx, cx, 1.6, 1, H - 2, [I["up_cream"], S.up2, S.acc][p["var"] % 3], inner=0.0 if H < 4 else 0.0)
    c.cyl(cx, cx, 1.0, 0, 1, I["light_warm"])


@asset("ceiling_light_highbay", "light", (75, 50, 75), 12, ["warehouse_floor", "hangar_floor", "workshop", "storage"],
       WARE, wall="ceiling", sset="industrial", clearance_cm=0, group="light")
def ceiling_light_highbay(c, S, p):
    D, H, W = c.D, c.H, c.W
    cx = W / 2.0
    c.part(); c.cyl(cx, cx, 0.8, H - 2, H, I["tube_dark"])
    c.part(); c.cyl(cx, cx, 2.6, 1, H - 2, I["tube_grey"], inner=1.2)
    c.part(); c.cyl(cx, cx, 2.6, 1, 2, I["tube_grey"])
    c.part(); c.cyl(cx, cx, 2.0, 0, 1, I["light_cool"])
    c.keep_largest()


@asset("ceiling_fan", "light", (112, 25, 112), 6, ["living_room", "bedroom", "shop_floor"], RES + SHOP, wall="ceiling",
       sset="home", clearance_cm=0, group="light")
def ceiling_fan(c, S, p):
    D, H, W = c.D, c.H, c.W
    cx = W / 2.0
    c.part(); c.cyl(cx, cx, 1.0, 0, H, S.metal)
    for (x0, z0, x1, z1) in ((0, W // 2 - 1, D // 2, W // 2 + 1), (D // 2, W // 2 - 1, D, W // 2 + 1),
                             (D // 2 - 1, 0, D // 2 + 1, W // 2), (D // 2 - 1, W // 2, D // 2 + 1, W)):
        c.part(); c.box(x0, H - 1, z0, x1, H, z1, [S.wood, I["pt_white"], S.wood2][p["var"] % 3])
    c.keep_largest()


@asset("smoke_detector", "light", (12.5, 12.5, 12.5), 0.2, ["any"], ALLBT, wall="ceiling", sset="home",
       clearance_cm=0, group="safety", notes="1-voxel prop; skipped by the density slider")
def smoke_detector(c, S, p):
    c.part(); c.box(0, 0, 0, 1, 1, 1, I["pc_white"])


@asset("exit_sign", "light", (37, 25, 12.5), 1, ["any"], ALLBT, wall="wall_mount", mount_y_cm=215, sset="office",
       clearance_cm=0, group="safety")
def exit_sign(c, S, p):
    c.part(); c.box(0, 0, 0, 1, c.H, c.W, I["pt_white"])
    c.box(0, 0, 0, 1, 1, c.W, I["light_green"]) if c.H == 1 else c.box(0, 1, 0, 1, c.H, c.W, I["light_green"])


# ----------------------------------------------------------------- wall decor --
def _picture(c, S, p):
    D, H, W = c.D, c.H, c.W
    fr = [S.wood2, I["pc_black"], I["pc_white"]][p["var"] % 3]
    c.part(); c.box(0, 0, 0, 1, H, 1, fr); c.box(0, 0, W - 1, 1, H, W, fr); c.box(0, 0, 0, 1, 1, W, fr); c.box(0, H - 1, 0, 1, H, W, fr)
    cols = ["tx_red", "tx_blue", "tx_green", "tx_cream", "pt_grey", "pt_white", "pt_black"]
    c.part()
    for y in range(1, H - 1):
        for z in range(1, W - 1):
            c.box(0, y, z, 1, y + 1, z + 1, I[cols[(y * 3 + z * 5 + p["var"] * 2 + (y * z)) % 7]])


@asset("wall_picture_s", "decor", (50, 37, 12.5), 1.5, ["any"], ALLBT, wall="wall_mount", mount_y_cm=140, sset="home",
       clearance_cm=0, group="picture")
def wall_picture_s(c, S, p): _picture(c, S, p)


@asset("wall_picture_m", "decor", (87, 62, 12.5), 6, ["any"], ALLBT, wall="wall_mount", mount_y_cm=140, sset="home",
       clearance_cm=0, group="picture")
def wall_picture_m(c, S, p): _picture(c, S, p)


@asset("wall_picture_l", "decor", (150, 87, 12.5), 12, ["any"], ALLBT, wall="wall_mount", mount_y_cm=130, sset="home",
       clearance_cm=0, group="picture")
def wall_picture_l(c, S, p): _picture(c, S, p)


@asset("wall_clock", "decor", (50, 50, 12.5), 2, ["any"], ALLBT, wall="wall_mount", mount_y_cm=190, sset="home",
       clearance_cm=0, group="clock")
def wall_clock(c, S, p):
    D, H, W = c.D, c.H, c.W
    cy, cz = H / 2.0, W / 2.0
    c.part(); c.cyl_x(cy, cz, W / 2.0, 0, 1, [I["pc_black"], I["pc_white"], S.wood2][p["var"] % 3])
    c.part(); c.cyl_x(cy, cz, W / 2.0 - 1, 0, 1, I["pc_white"] if p["var"] % 3 != 1 else I["pc_black"])
    c.part(); c.box(0, H // 2, W // 2 - 1, 1, H // 2 + 1, W // 2 + 1, I["pc_black"] if p["var"] % 3 != 1 else I["pc_white"])
    c.box(0, H // 2 + 1, W // 2 - 1, 1, H // 2 + 2, W // 2, I["pc_black"] if p["var"] % 3 != 1 else I["pc_white"])
    c.keep_largest()


@asset("wall_shelf_floating", "decor", (100, 25, 25), 8, ["living_room", "bedroom", "kitchen", "office_private", "any"],
       ALLBT, wall="wall_mount", mount_y_cm=150, sset="home", clearance_cm=0, group="shelf", surface=True)
def wall_shelf_floating(c, S, p):
    from assets_home import _books
    c.part(); c.box(0, 0, 0, c.D, 1, c.W, [S.wood, S.wood2, S.panel][p["var"] % 3])
    _books(c, 0, c.D, 1, c.H - 1, 0, c.W - 1, c.rng) if c.H > 1 else None
    c.keep_largest()


@asset("window_blinds", "decor", (100, 150, 12.5), 3, ["any"], RES + OFF + SHOP + CTRL, wall="wall_mount",
       mount_y_cm=80, sset="office", clearance_cm=0, group="curtain")
def window_blinds(c, S, p):
    D, H, W = c.D, c.H, c.W
    c.part(); c.box(0, H - 1, 0, 1, H, W, I["pt_grey"])
    c.part()
    for y in range(0, H - 1):
        if y % 2 == 0:
            c.box(0, y, 0, 1, y + 1, W, I[["pt_white", "pt_grey", "tx_cream"][p["var"] % 3]])
    c.part(); c.box(0, 0, W - 1, 1, H - 1, W, I["pt_grey"])


@asset("radiator_panel", "decor", (100, 62, 12.5), 12, ["living_room", "bedroom", "kitchen", "office_open", "office_private", "any"],
       ALLBT, wall="wall_mount", mount_y_cm=20, sset="home", clearance_cm=0, group="radiator")
def radiator_panel(c, S, p):
    D, H, W = c.D, c.H, c.W
    c.part(); c.box(0, 0, 0, 1, H, W, I[["sheet_white_1", "sheet_white_0", "sheet_grey_0"][p["var"] % 3]])
    for z in range(2, W - 1, 2):
        c.clear(0, 1, z, 1, H - 1, z + 1)
    c.keep_largest()


@asset("ac_split_unit", "decor", (87, 25, 25), 8, ["living_room", "bedroom", "office_open", "office_private", "shop_floor",
                                                 "control_room"], ALLBT, wall="wall_mount", mount_y_cm=215,
       sset="office", clearance_cm=0, group="hvac")
def ac_split_unit(c, S, p):
    D, H, W = c.D, c.H, c.W
    c.part(); c.shell(0, 0, 0, D, H, W, I["pc_white"] if p["var"] % 3 else I["pc_grey"], t=1) if D > 2 and H > 2 else c.box(0, 0, 0, D, H, W, I["pc_white"])
    c.box(D - 1, 0, 1, D, 1, W - 1, I["pc_grey"])


@asset("door_mat", "decor", (62, 12.5, 37), 0.6, ["lobby", "living_room", "shop_floor", "any"], RES + SHOP + OFF, wall="free",
       sset="home", clearance_cm=0, group="rug", default_flags=1)
def door_mat(c, S, p):
    c.part(); c.box(0, 0, 0, c.D, 1, c.W, [I["tx_red"], I["tx_blue"], I["tx_green"]][p["var"] % 3])
    c.box(1, 0, 1, c.D - 1, 1, c.W - 1, I["tx_cream"]) if c.D > 2 and c.W > 2 else None


# ---------------------------------------------------------------------- bins ---
def _bin(c, S, p, lid=False, wheels=False):
    D, H, W = c.D, c.H, c.W
    col = I[["pt_grey", "pt_black", "pt_white"][p["var"] % 3]]
    c.part(); c.shell(0, 0, 0, D, H, W, col, t=1, open_=("top",)) if min(D, W) > 2 else c.box(0, 0, 0, D, H, W, col)
    if lid:
        c.part(); c.box(0, H - 1, 0, D, H, W, I["container_blue"] if p["var"] % 3 == 0 else I["container_green"])
    if wheels:
        c.part(); c.box(0, 0, 0, 1, 1, 1, I["pt_black"]); c.box(0, 0, W - 1, 1, 1, W, I["pt_black"])


@asset("bin_small", "bin", (37, 37, 37), 1.5, ["bathroom", "bedroom", "office_private", "kitchen", "any"], ALLBT,
       wall="wall", sset="home", clearance_cm=0, group="bin", default_flags=2)
def bin_small(c, S, p): _bin(c, S, p)


@asset("bin_office", "bin", (37, 50, 37), 2, ["office_open", "office_private", "meeting_room", "break_room", "shop_floor", "any"],
       ALLBT, wall="wall", sset="office", clearance_cm=0, group="bin", default_flags=2)
def bin_office(c, S, p): _bin(c, S, p)


@asset("bin_recycling", "bin", (50, 87, 50), 6, ["kitchen", "break_room", "storage", "lobby", "any"], ALLBT, wall="wall",
       sset="home", clearance_cm=30, group="bin", default_flags=2)
def bin_recycling(c, S, p): _bin(c, S, p, lid=True)


@asset("bin_wheelie", "bin", (62, 100, 75), 12, ["storage", "warehouse_floor", "hangar_floor", "kitchen", "any"],
       RES + SHOP + WARE + CTRL, wall="wall", sset="industrial", clearance_cm=60, group="bin", default_flags=2)
def bin_wheelie(c, S, p): _bin(c, S, p, lid=True, wheels=True)


@asset("book_stack", "decor", (25, 37, 37), 8, ["living_room", "bedroom", "office_private", "office_open", "any"], ALLBT,
       wall="free", sset="home", clearance_cm=0, group="book", default_flags=2,
       stack_on=("table", "desk", "shelf", "dresser", "nightstand", "floor"))
def book_stack(c, S, p):
    cols = ["bk_red", "bk_blue", "bk_green", "bk_brown", "bk_cream", "bk_black"]
    for y in range(c.H):
        c.part(); c.box(y % 2, y, 0, c.D - ((y + 1) % 2), y + 1, c.W, I[cols[(y + p["var"] * 2) % 6]])
