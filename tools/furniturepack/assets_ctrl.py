"""HQ / ATC tower / airbase assets. 1 voxel = 12.5 cm. Axes: x depth (front +x), y up, z width."""
from registry import asset, CTRL
from palette import IDX as I
from assets_home import _split, _table, _tv, _chair
from assets_office import _desk, _swivel

CR = ["control_room"]
BK = ["barracks"]
LK = ["locker_room", "barracks", "hangar_floor"]
CTRLALL = CTRL + ["hangar"]


def _screens(c, S, x0, y0, z0, n, w=5, h=4, gap=0):
    for i in range(n):
        _tv(c, x0, y0, z0 + i * (w + gap), w, h, S)


@asset("operator_desk_dual", "control", (170, 125, 80), 70, CR, CTRL, group="console", sset="military", surface=True,
       clearance_cm=100)
def operator_desk_dual(c, S, p):
    D, W = c.D, c.W
    _desk(c, S, p, W, D, ped=0, tube=True)
    c.part(); c.box(0, 5, 0, D, 6, W, I["lam_black"])
    _screens(c, S, 1, 6, 2, 2, w=5, h=4, gap=1)
    c.part(); c.box(D - 3, 6, W // 2 - 2, D - 1, 7, W // 2 + 2, I["pc_black"])


@asset("operator_desk_triple", "control", (200, 140, 95), 95, CR, CTRL, group="console", sset="military",
       surface=True, clearance_cm=110, min_room_m2=18)
def operator_desk_triple(c, S, p):
    D, W = c.D, c.W
    _desk(c, S, p, W, D, ped=0, tube=True)
    c.part(); c.box(0, 5, 0, D, 6, W, I["lam_black"])
    _screens(c, S, 1, 6, 0, 3, w=(W - 1) // 3, h=4, gap=0)
    c.part(); c.box(D - 3, 6, W // 2 - 2, D - 1, 7, W // 2 + 2, I["pc_black"])


@asset("atc_console", "control", (240, 130, 110), 130, CR, ["atc_tower"], group="console", sset="military",
       surface=True, clearance_cm=110, min_room_m2=20)
def atc_console(c, S, p):
    D, H, W = c.D, c.H, c.W
    zs = _split(0, W, 3)
    for i in range(3):
        depth = D - (2 if i == 1 else 0)
        c.part(); c.shell(0, 0, zs[i], depth, 5, zs[i + 1], I["sheet_grey_0"], t=1, open_=("front",))
        c.part(); c.box(0, 5, zs[i], depth, 6, zs[i + 1], I["lam_black"])
        c.part(); c.box(depth - 3, 6, zs[i] + 1, depth - 1, 7, zs[i + 1] - 1, I["pc_black"])        # keyboard tray
        c.part(); c.box(1, 6, zs[i] + 1, 2, 7, zs[i + 1] - 1, I["pc_black"])
        c.box(1, 7, zs[i] + 1, 2, H - 1 if H - 1 > 7 else 8, zs[i + 1] - 1, I["glass_dark"])
        c.box(1, 7, zs[i] + 2, 2, 9 if H > 9 else 8, zs[i + 1] - 2, I["screen_green"])


@asset("radar_console", "control", (100, 150, 90), 130, CR, ["atc_tower"], group="console", sset="military",
       clearance_cm=100)
def radar_console(c, S, p):
    D, H, W = c.D, c.H, c.W
    c.part(); c.shell(0, 0, 0, D, 7, W, I["sheet_green_1"] if p["var"] % 2 == 0 else I["sheet_grey_1"], t=1,
                       open_=("front",))
    c.part(); c.box(0, 7, 0, 3, H, W, I["sheet_grey_0"])                                 # display housing
    cz, cy = W / 2.0, 7 + (H - 7) / 2.0
    c.part(); c.cyl_x(cy, cz, min(W, H - 7) / 2.0, 3, 4, I["glass_dark"])
    c.part(); c.cyl_x(cy, cz, min(W, H - 7) / 2.0 - 1.2, 3, 4, I["screen_green"], inner=min(W, H - 7) / 2.0 - 2.2)
    c.part(); c.box(3, 6, 1, D, 7, W - 1, I["lam_black"])
    c.keep_largest()


@asset("map_table", "control", (200, 90, 125), 90, CR + ["briefing_room"], CTRLALL, group="map_table", sset="military",
       wall="free", surface=True, clearance_cm=110, min_room_m2=20)
def map_table(c, S, p):
    D, H, W = c.D, c.H, c.W
    for (x, z) in ((0, 0), (D - 1, 0), (0, W - 1), (D - 1, W - 1)):
        c.part(); c.box(x, 0, z, x + 1, H - 1, z + 1, S.metal)
    c.part(); c.shell(0, H - 2, 0, D, H - 1, W, S.wood2, t=1, open_=("top", "bottom"))
    c.box(0, H - 2, 0, D, H - 1, W, S.wood2)
    c.part(); c.box(1, H - 1, 1, D - 1, H, W - 1, I["bk_cream"])                         # map sheet
    c.part(); c.box(2, H - 1, 3, 4, H, 8, I["bk_green"]); c.box(5, H - 1, W - 8, 8, H, W - 3, I["bk_blue"])
    c.part(); c.box(0, H - 1, 0, D, H, 1, S.wood2); c.box(0, H - 1, W - 1, D, H, W, S.wood2)
    c.box(0, H - 1, 0, 1, H, W, S.wood2); c.box(D - 1, H - 1, 0, D, H, W, S.wood2)
    c.tags["surface"] = H


def _lockers(c, S, p, n, W_each=4):
    D, H, W = c.D, c.H, c.W
    col = [I["sheet_green_1"], I["sheet_blue_1"], I["sheet_grey_1"]][p["var"] % 3]
    c.part(); c.box(0, 0, 0, D, 1, W, I["tube_dark"])
    c.part(); c.shell(0, 1, 0, D - 1, H, W, col, t=1, open_=("front",))
    zs = _split(0, W, n)
    for i in range(n):
        c.part(); c.box(D - 1, 1, zs[i], D, H, zs[i + 1] - (1 if i < n - 1 else 0), col)
        for y in range(H - 5, H - 2):
            c.clear(D - 1, y, zs[i] + 1, D, y + 1, zs[i + 1] - 2) if zs[i + 1] - zs[i] > 3 else None
        c.box(D - 1, H // 2, zs[i + 1] - 3 if zs[i + 1] - zs[i] > 3 else zs[i], D, H // 2 + 2, zs[i + 1] - 2 if zs[i + 1] - zs[i] > 3 else zs[i] + 1,
              I["tube_grey"])
    c.tags["surface"] = H


@asset("locker_single", "locker", (37, 175, 50), 30, LK, CTRLALL + ["warehouse"], group="locker", sset="military",
       clearance_cm=80)
def locker_single(c, S, p): _lockers(c, S, p, 1)


@asset("locker_bank_3", "locker", (112, 175, 50), 85, LK, CTRLALL + ["warehouse"], group="locker", sset="military",
       clearance_cm=90)
def locker_bank_3(c, S, p): _lockers(c, S, p, 3)


@asset("locker_bank_6", "locker", (225, 175, 50), 170, LK, CTRLALL + ["warehouse"], group="locker", sset="military",
       clearance_cm=90, min_room_m2=12)
def locker_bank_6(c, S, p): _lockers(c, S, p, 6)


@asset("bench_locker", "locker", (150, 45, 37), 18, LK, CTRLALL + ["warehouse"], group="bench", sset="military",
       wall="wall", clearance_cm=60)
def bench_locker(c, S, p):
    D, H, W = c.D, c.H, c.W
    for z in (1, W - 2):
        c.part(); c.box(0, 0, z, D, 1, z + 1, S.metal); c.box(0, 1, z, 1, H - 1, z + 1, S.metal); c.box(D - 1, 1, z, D, H - 1, z + 1, S.metal)
    c.part(); c.box(0, H - 1, 0, D, H, W, S.wood)


@asset("radio_rack", "control", (62, 175, 62), 110, CR, CTRL + ["atc_tower"], group="rack", sset="military",
       clearance_cm=90)
def radio_rack(c, S, p):
    D, H, W = c.D, c.H, c.W
    col = I[["sheet_green_1", "sheet_grey_1", "sheet_blue_1"][p["var"] % 3]]
    c.part(); c.shell(0, 0, 0, D - 1, H, W, col, t=1, open_=("front",))
    for y in range(2, H - 2, 3):
        c.part(); c.box(1, y, 0, D - 1, y + 2, W, I["pc_black"])
        c.box(D - 2, y, 1, D - 1, y + 1, 2, I[["light_green", "light_amber", "light_red_beacon"][(y + p["var"]) % 3]])
        c.box(D - 2, y + 1, W - 2, D - 1, y + 2, W - 1, I["tube_grey"])
    c.part(); c.box(D - 1, 0, 0, D, 1, W, I["tube_dark"]); c.box(D - 1, H - 1, 0, D, H, W, I["tube_dark"])
    c.box(D - 1, 0, 0, D, H, 1, I["tube_dark"]); c.box(D - 1, 0, W - 1, D, H, W, I["tube_dark"])
    c.keep_largest()


@asset("radio_desk", "control", (150, 100, 75), 55, CR, CTRL + ["atc_tower"], group="desk", sset="military",
       surface=True, clearance_cm=100)
def radio_desk(c, S, p):
    D, W = c.D, c.W
    _desk(c, S, p, W, D, ped=1)
    for z in (1, 5):
        c.part(); c.box(1, 6, z, 4, 8, z + 3, I["pc_black"])
        c.box(3, 7, z + 1, 4, 8, z + 2, I["light_green"])
    c.part(); c.box(D - 3, 6, W // 2, D - 1, 7, W // 2 + 3, I["pc_grey"])


@asset("bed_barracks", "bedroom", (90, 87, 200), 40, BK, CTRLALL, group="bed", sset="military", clearance_cm=60,
       min_room_m2=8)
def bed_barracks(c, S, p):
    D, H, W = c.D, c.H, c.W
    fr = S.metal
    for (x, z) in ((0, 0), (D - 1, 0), (0, W - 1), (D - 1, W - 1)):
        c.part(); c.box(x, 0, z, x + 1, 3, z + 1, fr)
    c.part(); c.box(0, 2, 0, D, 3, W, I["pt_grey"])
    c.part(); c.box(0, 3, 0, 1, 5, W, fr)
    c.part(); c.rounded(1, 3, 0, D - 1, 5, W, [S.up, S.up2, S.up][p["var"] % 3])
    c.part(); c.box(1, 5, 0, 3, 6, W, I["up_cream"])
    c.part(); c.box(5, 5, 0, D - 1, 6, W, [I["tx_green"], I["tx_blue"], I["tx_red"]][p["var"] % 3])


@asset("bunk_barracks", "bedroom", (100, 175, 200), 80, BK, CTRLALL, group="bed", sset="military", clearance_cm=70,
       min_room_m2=10)
def bunk_barracks(c, S, p):
    D, H, W = c.D, c.H, c.W
    fr = S.metal
    for (x, z) in ((0, 0), (D - 1, 0), (0, W - 1), (D - 1, W - 1)):
        c.part(); c.box(x, 0, z, x + 1, H, z + 1, fr)
    for y0 in (2, 9):
        c.part(); c.box(0, y0, 0, D, y0 + 1, W, I["pt_grey"])
        c.part(); c.rounded(1, y0 + 1, 1, D - 1, y0 + 3, W - 1, S.up)
        c.part(); c.box(1, y0 + 3, 1, 3, y0 + 4, W - 1, I["up_cream"])
    c.part(); c.box(1, 12, W - 1, D - 1, 14, W, fr)
    c.part(); c.box(D - 1, 3, 1, D, 9, 2, fr)
    for y in (4, 6, 8):
        c.box(D - 1, y, 1, D, y + 1, 3, fr)


@asset("footlocker", "locker", (90, 45, 45), 25, BK + LK, CTRLALL, group="chest", sset="military", wall="free",
       clearance_cm=40, default_flags=2, stack_on=("floor", "bed"))
def footlocker(c, S, p):
    D, H, W = c.D, c.H, c.W
    col = I[["container_green", "container_blue", "container_orange"][p["var"] % 3]]
    c.part(); c.shell(0, 0, 0, D, H - 1, W, col, t=1, open_=("top",))
    c.part(); c.box(0, H - 1, 0, D, H, W, col)
    c.box(D - 1, H - 2, W // 2, D, H - 1, W // 2 + 1, I["tube_grey"])


@asset("briefing_chair", "chair", (50, 85, 50), 8, CR + ["briefing_room"], CTRLALL, group="chair", sset="military",
       wall="free", clearance_cm=45, default_flags=2)
def briefing_chair(c, S, p):
    _chair(c, S, p, back_h=7, legm=S.metal)
    c.part(); c.rounded(1, 4, 1, c.D, 5, c.W - 1, [S.up, S.up2, S.up][p["var"] % 3])


@asset("ops_chair", "chair", (62, 100, 62), 11, CR, CTRLALL, group="office_chair", sset="military", wall="free",
       clearance_cm=60, default_flags=2)
def ops_chair(c, S, p): _swivel(c, S, p, 8)


@asset("briefing_table", "control", (180, 75, 60), 25, ["briefing_room"] + CR, CTRLALL, group="meeting_table",
       sset="military", wall="free", surface=True, clearance_cm=90)
def briefing_table(c, S, p):
    _table(c, 0, 0, c.D, c.W, c.H, [S.lam, S.wood, S.lam][p["var"] % 3], S.metal, apron=False)


@asset("wall_display_big", "control", (250, 125, 12.5), 45, CR + ["briefing_room"], CTRLALL, group="tv",
       sset="military", wall="wall_mount", mount_y_cm=90, clearance_cm=0)
def wall_display_big(c, S, p):
    D, H, W = c.D, c.H, c.W
    c.part(); c.box(0, 0, 0, 1, H, W, I["pc_black"])
    c.part(); c.box(0, 1, 1, 1, H - 1, W - 1, I["glass_dark"])
    c.part(); c.box(0, 2, 2, 1, H - 2, W // 2, I["screen_green"]) if p["var"] % 3 == 0 else c.box(0, 2, W // 3, 1, H - 2, W - 2, I["screen_green"])


@asset("flag_stand", "decor", (37, 200, 37), 10, CR + ["briefing_room", "lobby"], CTRLALL + ["office", "tower"],
       group="flag", sset="military", wall="free", clearance_cm=40, default_flags=2)
def flag_stand(c, S, p):
    D, H, W = c.D, c.H, c.W
    cx = W / 2.0
    c.part(); c.cyl(cx, cx, 1.8, 0, 1, S.metal)
    c.part(); c.cyl(cx, cx, 0.5, 1, H, I["tube_dark"])
    col = [I["tx_red"], I["tx_blue"], I["tx_green"]][p["var"] % 3]
    c.part(); c.box(int(cx), H - 5, int(cx) + 1, int(cx) + 1, H - 1, min(W, int(cx) + 4), col)
    c.keep_largest()


@asset("command_desk", "control", (240, 75, 100), 110, ["control_room", "briefing_room"], CTRL, group="desk",
       sset="military", surface=True, clearance_cm=120, min_room_m2=16)
def command_desk(c, S, p):
    _desk(c, S, p, c.W, c.D, ped=2)
