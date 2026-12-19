"""Shop furniture. 1 voxel = 12.5 cm. Axes: x depth (front +x), y up, z width. Rooms: shop_floor, storage."""
from registry import asset, SHOP
from palette import IDX as I
from assets_home import _split, _table

SF = ["shop_floor"]
GOODS = ["tx_red", "tx_blue", "tx_green", "tx_cream", "pt_white", "pt_grey", "pt_black", "cb_brown", "bk_red", "bk_blue",
         "bk_green"]


def _goods(c, x0, x1, y, h, z0, z1, rng, density=0.8):
    c.part()
    z = z0
    while z < z1:
        w = rng.choice((1, 1, 2))
        w = min(w, z1 - z)
        if rng.random() < density:
            hh = rng.choice((h, h, max(1, h - 1)))
            c.box(x0, y, z, x1, y + hh, z + w, I[rng.choice(GOODS)])
        z += w


def _gondola(c, S, p, fill):
    """Double-sided gondola shelf: steel uprights + boards + goods. Free-standing, symmetric in x."""
    D, H, W = c.D, c.H, c.W
    frame = [S.metal, I["tube_grey"], S.metal][p["var"] % 3]
    c.part(); c.box(0, 0, 0, D, 1, W, I["pt_grey"])                                  # base plinth
    for z in range(0, W, 4):
        z = min(z, W - 1)
        c.part(); c.box(D // 2, 1, z, D // 2 + 1, H, z + 1, frame)                       # uprights
    c.box(D // 2, 1, W - 1, D // 2 + 1, H, W, frame)
    for y in range(3, H - 1, 3):
        c.part(); c.box(0, y, 0, D, y + 1, W, I["pt_grey"])                          # boards
    c.part(); c.box(D // 2, H - 1, 0, D // 2 + 1, H, W, frame)
    rng = c.rng
    for y in range(1, H - 1, 3):
        if y + 3 >= H:
            break
        for side in (0, 1):
            xa, xb = (0, D // 2) if side == 0 else (D // 2 + 1, D)
            if fill == "empty":
                continue
            if fill == "half" and rng.random() < 0.5:
                continue
            _goods(c, xa, xb, y, 2, 0, W, rng, density=0.85 if fill == "full" else 0.5)


@asset("shelf_gondola_full", "shelf", (200, 150, 75), 120, SF, SHOP, group="gondola", wall="free", clearance_cm=100,
       sset="home", rotations=(0, 90, 180, 270), stack_on=("floor",))
def shelf_gondola_full(c, S, p): _gondola(c, S, p, "full")


@asset("shelf_gondola_half", "shelf", (200, 150, 75), 90, SF, SHOP, group="gondola", wall="free", clearance_cm=100,
       sset="home")
def shelf_gondola_half(c, S, p): _gondola(c, S, p, "half")


@asset("shelf_gondola_empty", "shelf", (200, 150, 75), 55, SF + ["storage"], SHOP, group="gondola", wall="free",
       clearance_cm=100, sset="home")
def shelf_gondola_empty(c, S, p): _gondola(c, S, p, "empty")


def _wallshelf(c, S, p, fill):
    D, H, W = c.D, c.H, c.W
    frame = [S.metal, I["tube_grey"], S.metal][p["var"] % 3]
    c.part(); c.box(0, 0, 0, 1, H, W, I["pt_grey"])                                    # back panel
    for z in range(0, W, 4):
        z = min(z, W - 1)
        c.part(); c.box(0, 0, z, 1, H, z + 1, frame)
    c.box(0, 0, W - 1, 1, H, W, frame)
    for y in range(3, H, 3):
        c.part(); c.box(0, y, 0, D, y + 1, W, I["pt_grey"])
    rng = c.rng
    for y in range(1, H - 1, 3):
        if fill == "empty" or (fill == "half" and rng.random() < 0.5):
            continue
        _goods(c, 1, D, y, 2, 0, W, rng)


@asset("shelf_wall_full", "shelf", (200, 200, 40), 110, SF, SHOP, group="wall_shelf", clearance_cm=100, sset="home")
def shelf_wall_full(c, S, p): _wallshelf(c, S, p, "full")


@asset("shelf_wall_half", "shelf", (200, 200, 40), 90, SF, SHOP, group="wall_shelf", clearance_cm=100, sset="home")
def shelf_wall_half(c, S, p): _wallshelf(c, S, p, "half")


@asset("shelf_wall_empty", "shelf", (200, 200, 40), 60, SF + ["storage"], SHOP, group="wall_shelf", clearance_cm=100,
       sset="home")
def shelf_wall_empty(c, S, p): _wallshelf(c, S, p, "empty")


@asset("counter_cashier", "counter", (150, 100, 70), 85, SF, SHOP, group="counter", wall="wall", surface=True,
       clearance_cm=120, sset="home")
def counter_cashier(c, S, p):
    D, H, W = c.D, c.H, c.W
    body = [S.wood2, S.panel, S.wood][p["var"] % 3]
    c.part(); c.shell(2, 0, 0, D, 7, W, body, t=1, open_=("back",))
    c.part(); c.box(1, 7, 0, D, 8, W, I["lam_grey"])                                        # counter top
    c.part(); c.box(0, 5, 0, 2, 6, W, S.lam)                                                # staff shelf
    for z in (0, W - 1):
        c.part(); c.box(0, 0, z, 2, 5, z + 1, body)
    cz = W // 2
    c.part(); c.box(3, 8, cz - 1, 5, 9, cz + 2, I["pc_black"])                              # till base
    c.part(); c.box(3, 8, cz + 3, 5, 9, cz + 5, I["pc_grey"]) if cz + 5 <= W else None   # card reader
    c.tags["surface"] = 8


@asset("checkout_lane", "counter", (190, 100, 80), 130, SF, SHOP, group="counter", wall="free", surface=True,
       clearance_cm=120, min_room_m2=40, sset="home")
def checkout_lane(c, S, p):
    D, H, W = c.D, c.H, c.W
    body = I[["sheet_blue_1", "sheet_green_1", "sheet_grey_1"][p["var"] % 3]]
    c.part(); c.shell(0, 0, 0, D, 7, W, body, t=1, open_=("top",))
    c.part(); c.box(0, 6, 0, D, 7, 6, I["lam_grey"])                                        # till deck
    c.part(); c.box(0, 6, 6, D, 7, W, I["rubber_black"])                                    # belt
    c.part(); c.box(2, 7, 2, 4, 9, 4, I["pc_black"]); c.box(3, 8, 2, 4, 9, 3, I["screen_green"])
    c.tags["surface"] = 7


@asset("fridge_display", "fridge", (100, 200, 70), 190, SF, SHOP, group="shop_fridge", clearance_cm=120, sset="home",
       min_room_m2=20)
def fridge_display(c, S, p):
    D, H, W = c.D, c.H, c.W
    body = I[["sheet_white_1", "sheet_grey_1", "sheet_blue_1"][p["var"] % 3]]
    c.part(); c.shell(0, 0, 0, D - 1, H, W, body, t=1, open_=("front",))
    for y in range(3, H - 2, 3):
        c.part(); c.box(1, y, 1, D - 1, y + 1, W - 1, I["tube_grey"])
    rng = c.rng
    c.part()
    for y in range(1, H - 2, 3):
        _goods(c, 1, D - 1, y + 1, 1, 1, W - 1, rng, 0.9)
    zs = _split(0, W, 2)
    for i in range(2):
        c.part(); c.box(D - 1, 0, zs[i], D, H, zs[i + 1] - (1 if i == 0 else 0), I["glass_clear"])
        c.box(D - 1, 3, zs[i + 1] - 2 if i == 0 else zs[i], D, 8, zs[i + 1] - 1 if i == 0 else zs[i] + 1, S.metal)
    c.part(); c.box(D - 1, H - 2, 0, D, H, W, body)


@asset("fridge_multideck", "fridge", (150, 125, 90), 120, SF, SHOP, group="shop_fridge", clearance_cm=120,
       sset="home", min_room_m2=25)
def fridge_multideck(c, S, p):
    D, H, W = c.D, c.H, c.W
    body = I[["sheet_white_1", "sheet_grey_1", "sheet_blue_1"][p["var"] % 3]]
    c.part(); c.shell(0, 0, 0, D, 3, W, body, t=1, open_=("top",))
    c.part(); c.box(0, 0, 0, 2, H, W, body)
    for y in (3, 6):
        c.part(); c.box(1, y, 0, D - 1, y + 1, W, I["sheet_grey_0"])
    rng = c.rng
    c.part()
    for y in (4, 7):
        if y + 1 < H:
            _goods(c, 2, D - 1, y, 1, 0, W, rng, 0.9)
    c.part(); c.box(D - 1, 1, 0, D, 3, W, I["glass_clear"])


@asset("freezer_chest", "fridge", (150, 87, 75), 80, SF, SHOP, group="freezer", clearance_cm=100, sset="home",
       surface=False)
def freezer_chest(c, S, p):
    D, H, W = c.D, c.H, c.W
    body = I[["sheet_white_1", "sheet_blue_1", "sheet_grey_1"][p["var"] % 3]]
    c.part(); c.shell(0, 0, 0, D, H - 1, W, body, t=1, open_=("top",))
    c.part(); c.box(0, H - 2, 0, D, H - 1, W, body)
    zs = _split(0, W, 3)
    for i in range(3):
        c.part(); c.box(0, H - 1, zs[i], D, H, zs[i + 1] - (1 if i < 2 else 0), I["glass_clear"])
    rng = c.rng
    c.part(); _goods(c, 1, D - 1, 2, 1, 1, W - 1, rng, 0.9)


@asset("clothing_rack_round", "clothes", (100, 150, 100), 14, SF, SHOP, group="clothes_rack", wall="free",
       clearance_cm=60, sset="home", default_flags=2)
def clothing_rack_round(c, S, p):
    D, H, W = c.D, c.H, c.W
    ci = W // 2
    cols = ["tx_red", "tx_blue", "tx_green", "tx_cream", "pt_grey"]
    c.part(); c.box(0, 0, ci - 1, D, 1, ci + 1, I["pt_grey"]); c.box(ci - 1, 0, 0, ci + 1, 1, W, I["pt_grey"])        # star base
    c.part(); c.cyl(ci, ci, 0.75, 1, H - 1, S.metal)                                                    # pole
    c.part(); c.box(0, H - 3, ci - 1, D, H - 2, ci + 1, I["pt_grey"]); c.box(ci - 1, H - 3, 0, ci + 1, H - 2, W, I["pt_grey"])   # spokes
    c.cyl(ci, ci, 3.5, H - 3, H - 2, I["pt_grey"], inner=2.4)                                                # hanging ring
    c.part()
    n = 0
    for z in range(W):
        for x in range(D):
            d = ((x + 0.5 - ci) ** 2 + (z + 0.5 - ci) ** 2) ** 0.5
            if 2.4 <= d <= 3.5 and (x + z) % 2 == 0:
                c.box(x, H - 7, z, x + 1, H - 3, z + 1, I[cols[(n + p["var"]) % 5]])
                n += 1
    c.keep_largest()


@asset("clothing_rack_straight", "clothes", (125, 150, 50), 12, SF, SHOP, group="clothes_rack", wall="free",
       clearance_cm=60, sset="home", default_flags=2)
def clothing_rack_straight(c, S, p):
    D, H, W = c.D, c.H, c.W
    c.part(); c.box(0, 0, 0, D, 1, 1, S.metal); c.box(0, 0, W - 1, D, 1, W, S.metal)
    c.part(); c.box(D // 2, 1, 0, D // 2 + 1, H - 1, 1, S.metal); c.box(D // 2, 1, W - 1, D // 2 + 1, H - 1, W, S.metal)
    c.part(); c.box(D // 2, H - 2, 0, D // 2 + 1, H - 1, W, S.metal)
    cols = ["tx_red", "tx_blue", "tx_green", "tx_cream", "pt_grey"]
    c.part()
    for z in range(1, W - 1):
        if c.rng.random() < 0.85:
            c.box(D // 2 - 1, 3, z, D // 2 + 2, H - 2, z + 1, I[cols[(z + p["var"]) % 5]])


@asset("clothes_table", "clothes", (125, 87, 75), 25, SF, SHOP, group="display_table", wall="free", clearance_cm=80,
       sset="home", surface=True)
def clothes_table(c, S, p):
    _table(c, 0, 0, c.D, c.W, c.H - 1, [S.wood, S.lam, S.wood2][p["var"] % 3], S.metal, apron=False)
    cols = ["tx_red", "tx_blue", "tx_green", "tx_cream"]
    c.part()
    for z in range(1, c.W - 1, 2):
        c.box(1, c.H - 1, z, c.D - 1, c.H, z + 2 if z + 2 <= c.W - 1 else z + 1, I[cols[(z // 2 + p["var"]) % 4]])
    c.tags["surface"] = c.H - 1


@asset("mannequin", "clothes", (50, 175, 40), 10, SF, SHOP, group="mannequin", wall="free", clearance_cm=40,
       sset="home", default_flags=2)
def mannequin(c, S, p):
    D, H, W = c.D, c.H, c.W
    skin = [I["pt_white"], I["pt_grey"], I["pt_black"]][p["var"] % 3]
    cl = [I["tx_red"], I["tx_blue"], I["tx_green"]][p["var"] % 3]
    zc = W // 2
    c.part(); c.box(0, 0, 0, D, 1, W, I["pt_black"])                                        # base plate
    c.part(); c.box(D // 2, 1, zc - 1 if W > 2 else 0, D // 2 + 1, 5, zc + 1 if W > 2 else 1, I["tube_dark"])   # pole
    c.part(); c.box(0, 5, 1, D, 10, W - 1, cl)                                               # torso (clothed)
    c.part(); c.box(0, 5, 0, D, 9, 1, skin); c.box(0, 5, W - 1, D, 9, W, skin)               # arms
    c.part(); c.box(D // 2, 10, zc - 1, D // 2 + 1, 11, zc + 1, skin)                         # neck
    c.part(); c.box(0, 11, 1, D, H, W - 1, skin)                                             # head


@asset("shopping_cart", "cart", (50, 100, 87), 9, SF + ["lobby"], SHOP, group="cart", wall="free", clearance_cm=40,
       sset="home", default_flags=2)
def shopping_cart(c, S, p):
    D, H, W = c.D, c.H, c.W
    col = [S.metal, I["tube_grey"], I["tube_dark"]][p["var"] % 3]
    for (x, z) in ((0, 0), (D - 1, 0), (0, W - 1), (D - 1, W - 1)):
        c.part(); c.box(x, 0, z, x + 1, 1, z + 1, I["pt_black"])
    c.part(); c.box(0, 1, 0, D, 2, W, I["pt_grey"])                                          # base grid
    c.part(); c.shell(0, 2, 0, D, 5, W, I["pt_grey"], t=1, open_=("top", "bottom"))
    c.part(); c.box(0, 5, 0, 1, 6, W, col)                                                  # handle
    c.box(0, 6, 0, 1, 7, 1, col); c.box(0, 6, W - 1, 1, 7, W, col)
    c.clear(1, 2, 1, D - 1, 5, W - 1)
    c.keep_largest()


@asset("shopping_basket", "cart", (45, 25, 30), 1, SF, SHOP, group="cart", wall="free", clearance_cm=0, sset="home",
       default_flags=2, stack_on=("floor", "counter", "table", "shopping_cart"))
def shopping_basket(c, S, p):
    D, H, W = c.D, c.H, c.W
    col = [I["pt_grey"], I["pt_black"], I["pt_white"]][p["var"] % 3]
    c.part(); c.shell(0, 0, 0, D, H, W, col, t=1, open_=("top",))


@asset("display_table_goods", "clothes", (100, 87, 100), 30, SF, SHOP, group="display_table", wall="free",
       clearance_cm=80, sset="home", surface=True)
def display_table_goods(c, S, p):
    _table(c, 0, 0, c.D, c.W, c.H - 1, [S.wood, S.lam, S.wood2][p["var"] % 3], S.metal, apron=False)
    _goods(c, 1, c.D - 1, c.H - 1, 1, 1, c.W - 1, c.rng, 0.9)


@asset("shoe_shelf", "shelf", (125, 100, 40), 28, SF + ["bedroom", "living_room"], SHOP + ["apartment", "house"],
       group="shoe_shelf", clearance_cm=60, sset="home")
def shoe_shelf(c, S, p):
    D, H, W = c.D, c.H, c.W
    col = [S.wood, S.panel, S.wood2][p["var"] % 3]
    c.part(); c.box(0, 0, 0, D, H, 1, col); c.box(0, 0, W - 1, D, H, W, col)
    c.part(); c.box(0, 0, 0, 1, H, W, col)
    for y in range(0, H, 2):
        c.part(); c.box(0, y, 0, D, y + 1, W, col)
    cols = ["pt_black", "lea_brown", "pt_white", "tx_blue", "lea_tan"]
    c.part()
    for y in range(1, H, 2):
        for z in range(1, W - 1, 2):
            if c.rng.random() < 0.8:
                c.box(1, y, z, D - 1, y + 1, z + 2 if z + 2 <= W - 1 else z + 1, I[cols[(z + y) % 5]])
    c.keep_largest()


@asset("magazine_rack", "shelf", (62, 125, 30), 10, SF + ["lobby"], SHOP + ["office", "tower"], group="rack",
       clearance_cm=50, sset="home", default_flags=2)
def magazine_rack(c, S, p):
    D, H, W = c.D, c.H, c.W
    col = [S.metal, S.wood, I["tube_dark"]][p["var"] % 3]
    c.part(); c.box(0, 0, 0, 1, H, W, I["pt_grey"])
    for y in range(2, H, 3):
        c.part(); c.box(1, y, 0, D, y + 1, W, I["pt_grey"])
        c.part(); c.box(2, y + 1, 1, D - 1 if D > 3 else D, y + 3, W - 1, I[["bk_red", "bk_blue", "bk_green", "bk_cream"][y % 4]])
    c.keep_largest()


@asset("bakery_case", "counter", (150, 125, 75), 100, SF, SHOP, group="counter", wall="wall", surface=True,
       clearance_cm=100, sset="home")
def bakery_case(c, S, p):
    D, H, W = c.D, c.H, c.W
    body = [S.wood2, S.panel, S.wood][p["var"] % 3]
    c.part(); c.shell(0, 0, 0, D, 4, W, body, t=1)
    c.part(); c.box(D - 1, 4, 0, D, H, W, I["glass_clear"]); c.box(0, 4, 0, 1, H, W, I["glass_clear"])
    c.part(); c.box(0, H - 1, 0, D, H, W, I["glass_clear"])
    for z in (0, W - 1):
        c.part(); c.box(0, 4, z, D, H, z + 1, S.metal)
    c.part(); c.box(1, 6, 1, D - 1, 7, W - 1, I["glass_clear"])
    c.part()
    for z in range(1, W - 1):
        if c.rng.random() < 0.8:
            c.box(2, 5, z, D - 2, 6, z + 1, I[["cb_brown", "bk_brown", "tx_cream"][z % 3]])
            c.box(2, 7, z, D - 2, 8, z + 1, I[["cb_brown", "bk_brown", "tx_cream"][(z + 1) % 3]]) if H > 8 else None
    c.keep_largest()
