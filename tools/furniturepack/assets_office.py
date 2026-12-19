"""Office / tower / lobby furniture. 1 voxel = 12.5 cm. Axes: x depth (front +x), y up, z width."""
from registry import asset, OFF
from palette import IDX as I
from assets_home import _split, _table, _tv, _chair, _sofa, _bookshelf

OO, OP, MR = ["office_open"], ["office_private"], ["meeting_room"]
LOB = ["lobby"]
OFFHQ = OFF + ["hq"]


def _top(S, p):
    return [S.lam, S.wood, S.lam][p["var"] % 3]


# ------------------------------------------------------------------- desks ----
def _desk(c, S, p, W, D, ped=0, tube=False, x0=0, z0=0):
    """Desk top at y=6 (75 cm). ped: 0 none, 1 right pedestal, 2 both pedestals."""
    top = _top(S, p)
    if tube or p["var"] % 3 == 1:
        for (x, z) in ((x0, z0), (x0 + D - 1, z0), (x0, z0 + W - 1), (x0 + D - 1, z0 + W - 1)):
            c.part(); c.box(x, 0, z, x + 1, 5, z + 1, S.metal)
        c.part(); c.box(x0 + D - 1, 3, z0, x0 + D, 4, z0 + W, S.metal)                # front stretcher
    else:
        for z in (z0, z0 + W - 1):
            c.part(); c.box(x0 + 1, 0, z, x0 + D - 1, 5, z + 1, S.wood2)
        c.part(); c.box(x0 + 1, 2, z0 + 1, x0 + 2, 5, z0 + W - 1, S.wood2)               # modesty panel
    for side in range(2):
        if (side == 0 and ped >= 1) or (side == 1 and ped == 2):
            zz = z0 + W - 4 if side == 0 else z0 + 1
            c.part(); c.shell(x0 + 0, 0, zz, x0 + D - 1, 5, zz + 3, S.wood2, t=1, open_=("front",))
            for r in range(3):
                c.part(); c.box(x0 + D - 1, 1 + r * 1 + (r > 0) * 0, zz, x0 + D, 2 + r, zz + 3, S.wood if r % 2 else S.wood2)
            c.box(x0 + D - 1, 2, zz + 1, x0 + D, 3, zz + 2, S.metal)
    c.part(); c.box(x0, 5, z0, x0 + D, 6, z0 + W, top)
    c.tags["surface"] = 6


@asset("desk_single_140", "desk", (140, 75, 70), 38, OO + OP, OFFHQ, group="desk", sset="office", surface=True,
       clearance_cm=100)
def desk_single_140(c, S, p): _desk(c, S, p, c.W, c.D, ped=p["var"] % 3 == 0)


@asset("desk_single_120", "desk", (120, 75, 60), 30, OO + OP, OFFHQ, group="desk", sset="office", surface=True,
       clearance_cm=100)
def desk_single_120(c, S, p): _desk(c, S, p, c.W, c.D)


@asset("desk_L_shaped", "desk", (160, 75, 160), 60, OP + OO, OFFHQ, group="desk", sset="office", wall="corner",
       surface=True, clearance_cm=100, min_room_m2=9)
def desk_L_shaped(c, S, p):
    W, D = c.W, c.D
    top = _top(S, p)
    for (x, z) in ((0, 0), (5, 0), (0, W - 1), (D - 1, W - 1), (D - 1, W - 6), (5, W - 6)):
        c.part(); c.box(x, 0, z, x + 1, 5, z + 1, S.metal)
    c.part(); c.box(0, 5, 0, 6, 6, W, top)
    c.part(); c.box(6, 5, W - 6, D, 6, W, top)
    c.tags["surface"] = 6


@asset("desk_executive", "desk", (180, 75, 90), 90, OP, OFFHQ, group="desk", sset="office", surface=True,
       clearance_cm=120, min_room_m2=14)
def desk_executive(c, S, p):
    _desk(c, S, p, c.W, c.D, ped=2)
    c.part(); c.box(0, 6, 0, 1, 7, c.W, S.wood2)                                     # raised back ledge
    c.tags["surface"] = 6


def _monitor(c, S, x0, z0, w=5, h=4):
    _tv(c, x0, 6, z0, w, h, S)


def _keyboard(c, S, x0, z0, w=4):
    c.part(); c.box(x0, 6, z0, x0 + 2, 7, z0 + w, I["pc_grey"])
    c.box(x0, 6, z0 + 1, x0 + 1, 7, z0 + w - 1, I["pc_black"])


def _workstation(c, S, p, W, D, mons=1, laptop=False):
    _desk(c, S, p, W, D, ped=1 if W >= 11 else 0)
    zc = W // 2 - 1
    if laptop:
        c.part(); c.box(D - 4, 6, zc - 1, D - 1, 7, zc + 2, I["pc_grey"])
        c.part(); c.box(D - 4, 7, zc - 1, D - 3, 9, zc + 2, I["pc_grey"])
        return
    for i in range(mons):
        mz = zc - 2 - (2 if mons == 2 else 0) + i * 5 - (0 if mons == 2 else 0)
        _monitor(c, S, 1, max(1, mz))
    _keyboard(c, S, D - 3, zc - 1)
    c.part(); c.box(D - 3, 6, zc + 4 if zc + 4 < W - 1 else W - 2, D - 2, 7, (zc + 5) if zc + 5 <= W - 1 else W - 1, I["pc_black"])


@asset("desk_ws_single", "desk", (140, 125, 70), 50, OO, OFFHQ, group="workstation", sset="office", clearance_cm=100)
def desk_ws_single(c, S, p): _workstation(c, S, p, c.W, c.D, mons=1)


@asset("desk_ws_dual", "desk", (160, 125, 75), 55, OO + OP, OFFHQ, group="workstation", sset="office",
       clearance_cm=100)
def desk_ws_dual(c, S, p): _workstation(c, S, p, c.W, c.D, mons=2)


@asset("desk_ws_laptop", "desk", (120, 100, 60), 33, OO + OP + MR, OFFHQ, group="workstation", sset="office",
       clearance_cm=100)
def desk_ws_laptop(c, S, p): _workstation(c, S, p, c.W, c.D, laptop=True)


@asset("monitor_single", "desk", (62, 50, 20), 5, OO + OP + ["control_room"], OFFHQ + ["atc_tower"], group="monitor",
       sset="office", wall="free", stack_on=("desk", "table", "console"), default_flags=2, clearance_cm=0)
def monitor_single(c, S, p): _tv(c, 0, 0, 0, c.W, 4, S)


@asset("keyboard", "desk", (50, 12.5, 17), 1, OO + OP + ["control_room"], OFFHQ + ["atc_tower"], group="keyboard",
       sset="office", wall="free", stack_on=("desk", "table", "console"), default_flags=2, clearance_cm=0)
def keyboard(c, S, p): c.part(); c.box(0, 0, 0, c.D, 1, c.W, [I["pc_grey"], I["pc_black"], I["pc_white"]][p["var"] % 3])


@asset("laptop", "desk", (37, 37, 37), 2.5, OO + OP + MR, OFFHQ, group="laptop", sset="office", wall="free",
       stack_on=("desk", "table"), default_flags=2, clearance_cm=0)
def laptop(c, S, p):
    D, W = c.D, c.W
    col = [I["pc_grey"], I["pc_black"], I["pc_white"]][p["var"] % 3]
    c.part(); c.box(0, 0, 0, D, 1, W, col)
    c.part(); c.box(0, 1, 0, 1, c.H, W, col)
    c.box(1, 1, 1, 2, c.H - 1, W - 1, I["glass_dark"]) if c.H > 2 and W > 2 else None


# ------------------------------------------------------------------- chairs ---
def _swivel(c, S, p, back_h, arms=True, lea=False):
    D, H, W = c.D, c.H, c.W
    cov = S.lea if lea else [S.up, S.up2, S.up][p["var"] % 3]
    mx, mz = D // 2, W // 2
    c.part(); c.box(0, 0, mz, D, 1, mz + 1, S.metal); c.box(mx, 0, 0, mx + 1, 1, W, S.metal)     # 4-arm base
    c.box(0, 0, mz, 1, 1, mz + 1, I["pt_black"])
    c.part(); c.box(mx, 1, mz, mx + 1, 3, mz + 1, S.metal)                                          # gas lift
    c.part(); c.rounded(0, 3, 0, D, 4, W, cov)                                                      # seat
    c.part(); c.rounded(0, 4, 0, 1, back_h, W, cov)                                                 # back
    if arms:
        for z in (0, W - 1):
            c.part(); c.box(1, 4, z, D - 1, 5, z + 1, S.metal)


@asset("office_chair", "chair", (62, 100, 62), 11, OO + OP + MR, OFFHQ, group="office_chair", sset="office",
       wall="free", clearance_cm=50, default_flags=2)
def office_chair(c, S, p): _swivel(c, S, p, 8)


@asset("office_chair_exec", "chair", (68, 125, 68), 18, OP + MR, OFFHQ, group="office_chair", sset="office",
       wall="free", clearance_cm=60, default_flags=2)
def office_chair_exec(c, S, p): _swivel(c, S, p, 10, lea=True)


@asset("office_chair_basic", "chair", (50, 90, 50), 7, OO + OP + MR + ["break_room"], OFFHQ, group="office_chair",
       sset="office", wall="free", clearance_cm=45, default_flags=2)
def office_chair_basic(c, S, p): _swivel(c, S, p, 7, arms=False)


@asset("visitor_chair", "chair", (50, 85, 50), 7, OP + MR + LOB, OFFHQ, group="chair", sset="office", wall="free",
       clearance_cm=45, default_flags=2)
def visitor_chair(c, S, p):
    _chair(c, S, p, back_h=7)
    c.part(); c.rounded(1, 4, 1, c.D, 5, c.W - 1, [S.up, S.up2, S.lea][p["var"] % 3])


@asset("meeting_chair", "chair", (55, 90, 55), 8, MR, OFFHQ, group="chair", sset="office", wall="free",
       clearance_cm=50, default_flags=2)
def meeting_chair(c, S, p):
    _chair(c, S, p, back_h=7, legm=S.metal)
    c.part(); c.rounded(1, 4, 1, c.D, 5, c.W - 1, [S.up, S.up2, S.lea][p["var"] % 3])
    c.part(); c.box(0, 5, 1, 1, 7, c.W - 1, [S.up, S.up2, S.lea][p["var"] % 3])


@asset("waiting_bench_3", "lobby", (180, 87, 55), 30, LOB, OFFHQ + ["shop"], group="bench", sset="office", wall="wall",
       clearance_cm=60)
def waiting_bench_3(c, S, p):
    D, H, W = c.D, c.H, c.W
    for z in (1, W - 2):
        c.part(); c.box(0, 0, z, D, 1, z + 1, S.metal); c.box(1, 1, z, 2, 4, z + 1, S.metal); c.box(D - 1, 1, z, D, 4, z + 1, S.metal)
    c.part(); c.box(0, 3, 0, D, 4, W, S.metal)
    zs = _split(0, W, 3)
    for i in range(3):
        c.part(); c.rounded(0, 4, zs[i] + (1 if i else 0), D, 5, zs[i + 1], [S.up, S.lea, S.up2][p["var"] % 3])
        c.part(); c.rounded(0, 5, zs[i] + (1 if i else 0), 1, 7, zs[i + 1], [S.up, S.lea, S.up2][p["var"] % 3])


@asset("lobby_couch_3", "lobby", (200, 80, 85), 55, LOB, OFFHQ, group="sofa", sset="office", clearance_cm=80,
       min_room_m2=14)
def lobby_couch_3(c, S, p): _sofa(c, S, p, 3)


@asset("lobby_couch_2", "lobby", (150, 80, 85), 40, LOB + OP, OFFHQ, group="sofa", sset="office", clearance_cm=80)
def lobby_couch_2(c, S, p): _sofa(c, S, p, 2)


@asset("lobby_armchair", "lobby", (80, 80, 80), 20, LOB + OP, OFFHQ, group="armchair", sset="office", wall="free",
       clearance_cm=50)
def lobby_armchair(c, S, p): _sofa(c, S, p, 1)


@asset("lobby_table", "lobby", (80, 40, 80), 14, LOB + OP, OFFHQ, group="coffee_table", sset="office", wall="free",
       surface=True, clearance_cm=40)
def lobby_table(c, S, p):
    _table(c, 0, 0, c.D, c.W, c.H, [I["glass_clear"], S.lam, S.wood][p["var"] % 3], S.metal, apron=False)


@asset("elevator_bench", "lobby", (120, 45, 40), 15, LOB, OFFHQ, group="bench", sset="office", wall="wall",
       clearance_cm=60)
def elevator_bench(c, S, p):
    D, H, W = c.D, c.H, c.W
    for z in (0, W - 1):
        c.part(); c.box(0, 0, z, D, 3, z + 1, S.metal)
    c.part(); c.rounded(0, 3, 0, D, 4, W, [S.up, S.lea, S.up2][p["var"] % 3])
    c.tags["surface"] = 4


# ---------------------------------------------------------------- meeting -----
def _long_table(c, S, p):
    D, H, W = c.D, c.H, c.W
    c.part(); c.box(0, H - 1, 0, D, H, W, _top(S, p))
    for z in (2, W - 3):
        c.part(); c.box(2, 0, z, D - 2, H - 1, z + 1, S.wood2 if p["var"] % 3 != 1 else S.metal)
    c.part(); c.box(D // 2, H - 2, 2, D // 2 + 1, H - 1, W - 2, S.metal)
    c.tags["surface"] = H


@asset("meeting_table_8", "meeting", (240, 75, 125), 85, MR, OFFHQ, group="meeting_table", sset="office", wall="free",
       surface=True, clearance_cm=100, min_room_m2=20)
def meeting_table_8(c, S, p): _long_table(c, S, p)


@asset("meeting_table_4", "meeting", (150, 75, 90), 40, MR + OP, OFFHQ, group="meeting_table", sset="office",
       wall="free", surface=True, clearance_cm=90)
def meeting_table_4(c, S, p): _long_table(c, S, p)


@asset("meeting_table_round", "meeting", (125, 75, 125), 35, MR + OP, OFFHQ, group="meeting_table", sset="office",
       wall="free", surface=True, clearance_cm=90)
def meeting_table_round(c, S, p):
    cx = c.W / 2.0
    c.part(); c.cyl(cx, cx, c.W / 2, c.H - 1, c.H, _top(S, p))
    c.part(); c.cyl(cx, cx, 0.8, 1, c.H - 1, S.metal)
    c.part(); c.cyl(cx, cx, 3.0, 0, 1, S.metal)
    c.tags["surface"] = c.H


@asset("whiteboard_wall", "meeting", (175, 125, 12.5), 12, MR + OP + OO, OFFHQ, group="whiteboard", sset="office",
       wall="wall_mount", mount_y_cm=90, clearance_cm=0)
def whiteboard_wall(c, S, p):
    D, H, W = c.D, c.H, c.W
    c.part(); c.box(0, 0, 0, 1, H, 1, I["pt_grey"]); c.box(0, 0, W - 1, 1, H, W, I["pt_grey"])
    c.box(0, 0, 0, 1, 1, W, I["pt_grey"]); c.box(0, H - 1, 0, 1, H, W, I["pt_grey"])
    c.part(); c.box(0, 1, 1, 1, H - 1, W - 1, I["pt_white"])


@asset("wall_screen_70", "meeting", (160, 90, 12.5), 25, MR, OFFHQ, group="tv", sset="office", wall="wall_mount",
       mount_y_cm=100, clearance_cm=0)
def wall_screen_70(c, S, p):
    c.part(); c.box(0, 0, 0, 1, c.H, c.W, I["pc_black"])
    c.part(); c.box(0, 1, 1, 1, c.H - 1, c.W - 1, I["glass_dark"])


@asset("cubicle_panel_120", "cubicle", (125, 150, 12.5), 12, OO, OFFHQ, group="cubicle", sset="office", wall="free",
       clearance_cm=0, rotations=(0, 90, 180, 270))
def cubicle_panel_120(c, S, p): _cub(c, S, p)


@asset("cubicle_panel_160", "cubicle", (162, 150, 12.5), 15, OO, OFFHQ, group="cubicle", sset="office", wall="free",
       clearance_cm=0)
def cubicle_panel_160(c, S, p): _cub(c, S, p)


@asset("cubicle_panel_low", "cubicle", (125, 112, 12.5), 9, OO, OFFHQ, group="cubicle", sset="office", wall="free",
       clearance_cm=0)
def cubicle_panel_low(c, S, p): _cub(c, S, p)


def _cub(c, S, p):
    D, H, W = c.D, c.H, c.W
    c.part(); c.box(0, 0, 0, 1, 1, 1, S.metal); c.box(0, 0, W - 1, 1, 1, W, S.metal)
    c.part(); c.box(0, H - 1, 0, 1, H, W, S.metal)
    c.part(); c.box(0, 1, 0, 1, H - 1, W, [S.up, S.up2, S.up][p["var"] % 3])


@asset("cubicle_corner", "cubicle", (150, 150, 150), 30, OO, OFFHQ, group="cubicle", sset="office", wall="corner",
       clearance_cm=0)
def cubicle_corner(c, S, p):
    D, H, W = c.D, c.H, c.W
    cov = [S.up, S.up2, S.up][p["var"] % 3]
    c.part(); c.box(0, 0, 0, 1, 1, 1, S.metal); c.box(0, 0, W - 1, 1, 1, W, S.metal); c.box(D - 1, 0, 0, D, 1, 1, S.metal)
    c.part(); c.box(0, H - 1, 0, 1, H, W, S.metal); c.box(0, H - 1, 0, D, H, 1, S.metal)
    c.part(); c.box(0, 1, 0, 1, H - 1, W, cov)
    c.part(); c.box(1, 1, 0, D, H - 1, 1, cov)


# --------------------------------------------------------------- storage etc --
def _cab(c, S, p, rows, W, D, H):
    body = I[["sheet_grey_1", "sheet_white_1", "sheet_grey_0"][p["var"] % 3]]
    c.part(); c.shell(0, 0, 0, D - 1, H, W, body, t=1, open_=("front",))
    ys = _split(0, H, rows)
    for r in range(rows):
        c.part(); c.box(D - 1, ys[r], 0, D, ys[r + 1] - (1 if r < rows - 1 else 0), W, body)
        c.box(D - 1, (ys[r] + ys[r + 1]) // 2, W // 2 - 1, D, (ys[r] + ys[r + 1]) // 2 + 1, W // 2 + 1, S.metal)
    c.tags["surface"] = H


@asset("filing_cabinet_2", "storage", (45, 65, 60), 22, OO + OP, OFFHQ, group="cabinet", sset="office", surface=True,
       clearance_cm=70)
def filing_cabinet_2(c, S, p): _cab(c, S, p, 2, c.W, c.D, c.H)


@asset("filing_cabinet_4", "storage", (45, 135, 60), 45, OO + OP, OFFHQ, group="cabinet", sset="office",
       clearance_cm=70)
def filing_cabinet_4(c, S, p): _cab(c, S, p, 4, c.W, c.D, c.H)


@asset("lateral_file", "storage", (90, 100, 45), 55, OP + OO, OFFHQ, group="cabinet", sset="office", surface=True,
       clearance_cm=70)
def lateral_file(c, S, p): _cab(c, S, p, 3, c.W, c.D, c.H)


@asset("bookshelf_office", "storage", (87, 175, 32), 50, OP + MR + OO, OFFHQ, group="bookshelf", sset="office",
       clearance_cm=60)
def bookshelf_office(c, S, p): _bookshelf(c, S, p)


@asset("printer_desktop", "office_equipment", (45, 30, 37), 8, OO + OP, OFFHQ, group="printer", sset="office",
       wall="free", stack_on=("desk", "table", "cabinet", "counter"), default_flags=2, clearance_cm=0)
def printer_desktop(c, S, p):
    D, H, W = c.D, c.H, c.W
    col = [I["pc_white"], I["pc_grey"], I["pc_black"]][p["var"] % 3]
    c.part(); c.shell(0, 0, 0, D, H, W, col, t=1)
    c.part(); c.box(D - 1, 0, 1, D, 1, W - 1, I["pc_grey"])
    c.box(D - 1, H - 1, W - 2, D, H, W - 1, I["screen_green"])


@asset("copier_floor", "office_equipment", (75, 112, 70), 85, OO + ["copy_room"], OFFHQ, group="printer", sset="office",
       clearance_cm=100, surface=True)
def copier_floor(c, S, p):
    D, H, W = c.D, c.H, c.W
    col = [I["pc_white"], I["pc_grey"], I["pc_white"]][p["var"] % 3]
    c.part(); c.shell(0, 0, 0, D, H - 2, W, col, t=1)
    c.part(); c.box(0, H - 2, 0, D, H - 1, W, I["pc_grey"])
    c.part(); c.box(0, H - 1, 0, D - 2, H, W, col)                                   # document feeder
    for r in range(2):
        c.part(); c.box(D - 1, 1 + r * 2, 1, D, 2 + r * 2, W - 1, I["pc_grey"])
    c.box(D - 1, H - 3, W - 3, D, H - 2, W - 1, I["screen_green"])
    c.tags["surface"] = H - 1


@asset("water_cooler", "office_equipment", (37, 112, 37), 14, OO + OP + ["break_room", "lobby"], OFFHQ + ["shop", "warehouse"],
       group="cooler", sset="office", wall="free", clearance_cm=60)
def water_cooler(c, S, p):
    D, H, W = c.D, c.H, c.W
    col = [I["pc_white"], I["pc_grey"], I["pc_black"]][p["var"] % 3]
    c.part(); c.shell(0, 0, 0, D, 6, W, col, t=1)
    cx, cz = W / 2.0, D / 2.0
    c.part(); c.cyl(cz, cx, 1.4, 6, H, I["glass_blue"], inner=0.0)
    c.box(D - 1, 3, 1, D, 4, 2, I["light_blue"]); c.box(D - 1, 3, W - 2, D, 4, W - 1, I["light_amber"])


@asset("coffee_machine", "office_equipment", (37, 50, 45), 9, ["break_room", "kitchen", "office_open", "office_private"],
       OFFHQ + ["shop"], group="appliance", sset="office", wall="free", stack_on=("desk", "counter", "table", "cabinet"),
       default_flags=2, clearance_cm=0)
def coffee_machine(c, S, p):
    D, H, W = c.D, c.H, c.W
    col = [I["pc_black"], I["pc_grey"], I["pc_white"]][p["var"] % 3]
    c.part(); c.box(0, 0, 0, D, 1, W, col); c.box(0, 1, 0, 1, H, W, col); c.box(0, H - 1, 0, D, H, W, col)
    c.part(); c.box(D - 2, 1, 1, D - 1, 2, W - 1, I["glass_clear"])


@asset("vending_machine", "office_equipment", (90, 185, 80), 180, ["break_room", "lobby", "shop_floor"],
       OFFHQ + ["shop"], group="vending", sset="office", clearance_cm=120, min_room_m2=10)
def vending_machine(c, S, p):
    D, H, W = c.D, c.H, c.W
    body = I[["sheet_blue_1", "sheet_green_1", "sheet_grey_2"][p["var"] % 3]]
    c.part(); c.shell(0, 0, 0, D - 1, H, W, I["sheet_grey_1"], t=1, open_=("front",))
    c.part(); c.box(D - 1, 0, 0, D, H, 1, body); c.box(D - 1, 0, W - 3, D, H, W, body)
    c.box(D - 1, 0, 0, D, 2, W, body); c.box(D - 1, H - 2, 0, D, H, W, body)
    c.part(); c.box(D - 1, 2, 1, D, H - 2, W - 3, I["glass_clear"])
    c.part()
    cols = ["pt_white", "pt_grey", "pt_black", "tx_red", "tx_blue", "tx_green"]
    for r in range(5):
        y = 3 + r * 2
        c.box(1, y - 1, 1, D - 2, y, W - 3, I["tube_grey"])
        for z in range(1, W - 3, 1):
            c.box(2, y, z, 3, y + 1, z + 1, I[cols[(z + r + p["var"]) % len(cols)]])
    c.part(); c.box(D - 1, 4, W - 3, D, 8, W - 1, I["pc_black"])
    c.box(D - 1, 7, W - 2, D, 8, W - 1, I["screen_green"])


@asset("coat_rack", "office_equipment", (37, 175, 37), 8, OO + OP + LOB, OFFHQ, group="rack", sset="office",
       wall="free", clearance_cm=40, default_flags=2)
def coat_rack(c, S, p):
    D, H, W = c.D, c.H, c.W
    cx = W / 2.0
    c.part(); c.cyl(cx, cx, 1.9, 0, 1, S.metal)
    c.part(); c.cyl(cx, cx, 0.5, 1, H - 1, S.metal)
    c.part(); c.box(1, H - 2, 1, D - 1, H - 1, W - 1, S.metal); c.box(0, H - 1, 1, D, H, W - 1, S.metal)


@asset("reception_desk", "lobby", (200, 112, 75), 130, LOB, OFFHQ, group="reception", sset="office", wall="wall",
       surface=True, clearance_cm=120, min_room_m2=14)
def reception_desk(c, S, p):
    D, H, W = c.D, c.H, c.W
    body = [S.wood2, S.wood, S.panel][p["var"] % 3]
    c.part(); c.shell(D - 3, 0, 0, D, 8, W, body, t=1, open_=("back",))                    # front block
    c.part(); c.box(D - 4, 8, 0, D, 9, W, S.lam if p["var"] % 3 != 2 else S.wood)         # high counter
    c.part(); c.box(0, 5, 0, D - 3, 6, W, S.lam)                                            # work surface
    for z in (0, W - 1):
        c.part(); c.box(0, 0, z, D - 3, 5, z + 1, S.wood2)
    c.part(); c.box(1, 6, W // 2, 2, 8, W // 2 + 4, I["pc_black"])                          # monitor
    c.tags["surface"] = 9


@asset("reception_desk_L", "lobby", (250, 112, 250), 190, LOB, OFFHQ, group="reception", sset="office", wall="corner",
       clearance_cm=120, min_room_m2=24)
def reception_desk_L(c, S, p):
    D, H, W = c.D, c.H, c.W
    body = [S.wood2, S.wood, S.panel][p["var"] % 3]
    c.part(); c.shell(D - 3, 0, 4, D, 8, W, body, t=1, open_=("back",))
    c.part(); c.box(D - 4, 8, 4, D, 9, W, S.lam)
    c.part(); c.box(4, 8, 0, D, 9, 4, S.lam)
    c.part(); c.shell(4, 0, 0, D, 8, 3, body, t=1, open_=("right",))
    c.part(); c.box(0, 5, 3, D - 3, 6, W, S.lam)
    c.part(); c.box(0, 5, 0, 4, 6, 3, S.lam)
    c.tags["surface"] = 9


@asset("server_rack", "server", (60, 200, 100), 180, ["server_room", "control_room", "office_private"], OFFHQ + ["atc_tower"],
       group="rack", sset="office", clearance_cm=100, min_room_m2=8)
def server_rack(c, S, p):
    D, H, W = c.D, c.H, c.W
    col = I[["sheet_grey_0", "sheet_blue_2", "sheet_grey_2"][p["var"] % 3]]
    c.part(); c.shell(0, 0, 0, D - 1, H, W, col, t=1, open_=("front",))
    for y in range(2, H - 2, 2):
        c.part(); c.box(1, y, 1, D - 1, y + 1, W - 1, I["pc_black"])
        c.box(D - 2, y, 1, D - 1, y + 1, 2, I["light_green"] if (y + p["var"]) % 4 else I["light_amber"])
    c.part(); c.box(D - 1, 0, 0, D, H, 1, S.metal); c.box(D - 1, 0, W - 1, D, H, W, S.metal)
    c.box(D - 1, H - 1, 0, D, H, W, S.metal); c.box(D - 1, 0, 0, D, 1, W, S.metal)
    c.part(); c.box(D - 1, 1, 1, D, H - 1, W - 1, I["glass_dark"])


@asset("server_rack_open", "server", (60, 175, 90), 120, ["server_room", "control_room"], OFFHQ + ["atc_tower"],
       group="rack", sset="office", clearance_cm=100)
def server_rack_open(c, S, p):
    D, H, W = c.D, c.H, c.W
    for (x, z) in ((0, 0), (D - 1, 0), (0, W - 1), (D - 1, W - 1)):
        c.part(); c.box(x, 0, z, x + 1, H, z + 1, S.metal)
    for y in (0, H - 1):
        c.part(); c.box(0, y, 0, D, y + 1, W, S.metal)
    for y in range(2, H - 2, 2):
        c.part(); c.box(1, y, 0, D - 1, y + 1, W, I["pc_black"])
        c.box(D - 2, y, 1, D - 1, y + 1, 2, I["light_green"])
