"""Voxel materials and the global 256-entry palette.

Every voxel in the world is one byte: an index into the palette below.
Palette entry 0 is air. Each palette entry points to a physical material
(density, hardness, flammability, sound class) plus a display color.

Densities are *effective* densities: a 25 cm voxel often stands for a much
thinner real element (a 6 mm glass pane, a 1 mm metal sheet, a 12 mm drywall
partition). Using the real density of steel for a 25 cm voxel of sheet metal
would make a warehouse roof weigh twenty times too much, so these values are
scaled to give believable masses for the element each material represents.
"""

import struct

# ---------------------------------------------------------------- materials --
# id, name, effective density kg/m3, blast hardness 0..1, structural strength 0..1,
# flammability 0..1, sound class, debris behaviour
SOUND_CONCRETE, SOUND_BRICK, SOUND_GLASS, SOUND_METAL, SOUND_WOOD, SOUND_SOFT = range(6)
DEBRIS_DUST, DEBRIS_CHUNKS, DEBRIS_SHATTER, DEBRIS_SPLINTER, DEBRIS_BEND, DEBRIS_LEAVES = range(6)

MATERIALS = [
    # id  name                   dens  hard  str   flam  sound           debris
    (0,  "air",                  0,    0.00, 0.00, 0.0, SOUND_SOFT,     DEBRIS_DUST),
    (1,  "concrete",             2400, 0.60, 0.60, 0.0, SOUND_CONCRETE, DEBRIS_CHUNKS),
    (2,  "reinforced_concrete",  2500, 0.85, 0.95, 0.0, SOUND_CONCRETE, DEBRIS_CHUNKS),
    (3,  "brick",                1900, 0.50, 0.45, 0.0, SOUND_BRICK,    DEBRIS_CHUNKS),
    (4,  "glass",                 100, 0.04, 0.05, 0.0, SOUND_GLASS,    DEBRIS_SHATTER),
    (5,  "steel",                3900, 0.95, 1.00, 0.0, SOUND_METAL,    DEBRIS_BEND),
    (6,  "wood",                  550, 0.30, 0.35, 0.8, SOUND_WOOD,     DEBRIS_SPLINTER),
    (7,  "plaster",               400, 0.12, 0.12, 0.1, SOUND_SOFT,     DEBRIS_DUST),
    (8,  "stone",                2300, 0.65, 0.60, 0.0, SOUND_CONCRETE, DEBRIS_CHUNKS),
    (9,  "roof_tile",            1100, 0.22, 0.20, 0.0, SOUND_BRICK,    DEBRIS_SHATTER),
    (10, "metal_sheet",           160, 0.45, 0.40, 0.0, SOUND_METAL,    DEBRIS_BEND),
    (11, "asphalt",              2300, 0.55, 0.50, 0.2, SOUND_CONCRETE, DEBRIS_CHUNKS),
    (12, "foliage",                80, 0.02, 0.03, 0.9, SOUND_SOFT,     DEBRIS_LEAVES),
    (13, "rubber_plastic",        900, 0.35, 0.30, 0.6, SOUND_SOFT,     DEBRIS_CHUNKS),
    (14, "foundation",           2600, 1.00, 1.00, 0.0, SOUND_CONCRETE, DEBRIS_CHUNKS),
    (15, "light",                 300, 0.05, 0.05, 0.0, SOUND_GLASS,    DEBRIS_SHATTER),
    (16, "soil",                 1500, 0.15, 0.10, 0.0, SOUND_SOFT,     DEBRIS_DUST),
    (17, "fabric",                 60, 0.03, 0.03, 1.0, SOUND_SOFT,     DEBRIS_LEAVES),
    (18, "water_decor",          1000, 0.00, 0.00, 0.0, SOUND_SOFT,     DEBRIS_DUST),
    (19, "tile",                 2000, 0.40, 0.35, 0.0, SOUND_BRICK,    DEBRIS_SHATTER),
    # Phase 8: Oil Refinery flammable & piping materials (appended for 100% backward compat)
    (20, "crude_oil",             880, 0.05, 0.04, 1.0, SOUND_SOFT,     DEBRIS_DUST),
    (21, "pipe_steel",           3200, 0.85, 0.90, 0.15, SOUND_METAL,   DEBRIS_BEND),
    (22, "flammable_fuel",        760, 0.04, 0.03, 1.0, SOUND_SOFT,     DEBRIS_DUST),
    # Phase 9: Furniture effective-density materials (IDs 23..33)
    (23, "wood_panel", 120, 0.25, 0.3, 0.8, SOUND_WOOD, DEBRIS_SPLINTER),
    (24, "steel_tube", 260, 0.8, 0.9, 0.0, SOUND_METAL, DEBRIS_BEND),
    (25, "foam_cushion", 45, 0.03, 0.03, 0.9, SOUND_SOFT, DEBRIS_LEAVES),
    (26, "leather", 80, 0.05, 0.05, 0.5, SOUND_SOFT, DEBRIS_LEAVES),
    (27, "ceramic", 320, 0.35, 0.25, 0.0, SOUND_BRICK, DEBRIS_SHATTER),
    (28, "plastic_casing", 130, 0.3, 0.25, 0.6, SOUND_SOFT, DEBRIS_CHUNKS),
    (29, "paper_books", 420, 0.05, 0.08, 1.0, SOUND_SOFT, DEBRIS_LEAVES),
    (30, "laminate", 230, 0.35, 0.3, 0.5, SOUND_WOOD, DEBRIS_SPLINTER),
    (31, "cardboard", 50, 0.03, 0.05, 1.0, SOUND_SOFT, DEBRIS_DUST),
    (32, "textile_thin", 15, 0.02, 0.02, 1.0, SOUND_SOFT, DEBRIS_LEAVES),
    (33, "plastic_thin", 40, 0.25, 0.2, 0.6, SOUND_SOFT, DEBRIS_CHUNKS),
]
MAT = {m[1]: m[0] for m in MATERIALS}

# ------------------------------------------------------------------ palette --
# flags: bit0 translucent, bit1 emissive-at-night-only (window lights),
#        bit2 always-emissive (signs, beacons), bit3 water-like
FLAG_TRANSLUCENT, FLAG_NIGHT_LIGHT, FLAG_ALWAYS_EMISSIVE, FLAG_WATER = 1, 2, 4, 8

_entries = [("air", 0, (0, 0, 0), 0, 255, 0)]  # (name, material, rgb, emissive, roughness, flags)


def _add(name, material, rgb, emissive=0, rough=0.8, flags=0):
    _entries.append((name, MAT[material], tuple(int(max(0, min(255, c))) for c in rgb),
                     int(emissive), int(rough * 255), flags))


def _family(prefix, material, base_rgb, shades=4, spread=0.10, rough=0.8, flags=0):
    """Add `shades` entries darker/lighter around base_rgb: prefix_0 .. prefix_{n-1}."""
    for i in range(shades):
        t = (i / max(1, shades - 1) - 0.5) * 2.0 * spread
        _add(f"{prefix}_{i}", material, tuple(c * (1.0 + t) for c in base_rgb), 0, rough, flags)


# Structure
_family("concrete_light", "concrete", (190, 186, 176), rough=0.85)
_family("concrete_mid", "concrete", (150, 148, 142), rough=0.88)
_family("concrete_dark", "concrete", (98, 100, 104), rough=0.9)
_family("rebar_concrete", "reinforced_concrete", (160, 158, 150), shades=2, rough=0.88)
_family("foundation", "foundation", (110, 106, 98), shades=2, rough=0.95)
# Facades
_family("brick_red", "brick", (140, 64, 46), rough=0.9)
_family("brick_brown", "brick", (118, 78, 58), rough=0.9)
_family("brick_yellow", "brick", (196, 168, 118), rough=0.9)
_family("plaster_white", "plaster", (226, 222, 212), rough=0.85)
_family("plaster_cream", "plaster", (226, 212, 180), rough=0.85)
_family("plaster_peach", "plaster", (222, 176, 142), rough=0.85)
_family("plaster_pink", "plaster", (226, 168, 168), rough=0.85)
_family("plaster_mint", "plaster", (170, 214, 196), rough=0.85)
_family("plaster_sky", "plaster", (164, 200, 226), rough=0.85)
_family("plaster_yellow", "plaster", (238, 210, 120), rough=0.85)
_family("stucco_ext_white", "concrete", (232, 228, 218), rough=0.82)
_family("stucco_ext_sand", "concrete", (214, 194, 156), rough=0.82)
_family("stucco_ext_terra", "concrete", (196, 120, 86), rough=0.82)
_family("stucco_ext_coral", "concrete", (234, 150, 128), rough=0.82)
_family("stucco_ext_aqua", "concrete", (126, 200, 196), rough=0.82)
_family("limestone", "stone", (214, 198, 168), rough=0.8)
_family("granite_dark", "stone", (70, 68, 72), rough=0.55)
# Glass
_add("glass_clear", "glass", (150, 190, 205), rough=0.05, flags=FLAG_TRANSLUCENT)
_add("glass_blue", "glass", (60, 110, 160), rough=0.04, flags=FLAG_TRANSLUCENT)
_add("glass_teal", "glass", (50, 130, 135), rough=0.04, flags=FLAG_TRANSLUCENT)
_add("glass_dark", "glass", (30, 40, 50), rough=0.06, flags=FLAG_TRANSLUCENT)
_add("glass_bronze", "glass", (120, 96, 70), rough=0.05, flags=FLAG_TRANSLUCENT)
_add("glass_lit_warm", "glass", (255, 210, 150), emissive=170, rough=0.05, flags=FLAG_TRANSLUCENT | FLAG_NIGHT_LIGHT)
_add("glass_lit_cool", "glass", (200, 230, 255), emissive=150, rough=0.05, flags=FLAG_TRANSLUCENT | FLAG_NIGHT_LIGHT)
_add("glass_lit_shop", "glass", (255, 240, 220), emissive=200, rough=0.05, flags=FLAG_TRANSLUCENT | FLAG_NIGHT_LIGHT)
# Metals
_family("steel_dark", "steel", (52, 56, 62), shades=3, rough=0.45)
_family("steel_grey", "steel", (128, 132, 138), shades=3, rough=0.4)
_family("steel_rust", "steel", (120, 72, 48), shades=3, rough=0.7)
_add("steel_yellow", "steel", (220, 170, 40), rough=0.45)
_add("steel_white", "steel", (226, 228, 230), rough=0.35)
_add("steel_red", "steel", (170, 40, 36), rough=0.4)
_family("sheet_grey", "metal_sheet", (150, 156, 162), shades=3, rough=0.45)
_family("sheet_blue", "metal_sheet", (60, 96, 140), shades=3, rough=0.45)
_family("sheet_green", "metal_sheet", (80, 110, 84), shades=3, rough=0.5)
_family("sheet_white", "metal_sheet", (220, 222, 224), shades=3, rough=0.4)
_add("container_blue", "metal_sheet", (34, 72, 130), rough=0.55)
_add("container_red", "metal_sheet", (150, 44, 34), rough=0.55)
_add("container_orange", "metal_sheet", (204, 96, 26), rough=0.55)
_add("container_green", "metal_sheet", (40, 104, 70), rough=0.55)
_add("container_white", "metal_sheet", (210, 210, 204), rough=0.55)
# Wood
_family("wood_light", "wood", (176, 132, 86), shades=3, rough=0.7)
_family("wood_dark", "wood", (96, 62, 38), shades=3, rough=0.7)
_family("wood_painted_white", "wood", (230, 230, 224), shades=2, rough=0.6)
_family("wood_painted_blue", "wood", (80, 120, 160), shades=2, rough=0.6)
# Roofs
_family("roof_terracotta", "roof_tile", (168, 72, 44), rough=0.75)
_family("roof_slate", "roof_tile", (70, 74, 82), rough=0.7)
_family("roof_tar", "asphalt", (52, 52, 54), shades=2, rough=0.9)
_family("roof_gravel", "concrete", (128, 124, 116), shades=2, rough=0.95)
# Misc
_add("asphalt", "asphalt", (54, 56, 60), rough=0.88)
_add("asphalt_marking_white", "asphalt", (220, 220, 214), rough=0.7)
_add("asphalt_marking_yellow", "asphalt", (224, 172, 40), rough=0.7)
_family("tile_white", "tile", (236, 236, 232), shades=2, rough=0.3)
_family("tile_blue", "tile", (70, 140, 200), shades=2, rough=0.3)
_add("water_pool", "water_decor", (40, 170, 210), rough=0.02, flags=FLAG_TRANSLUCENT | FLAG_WATER)
_family("soil", "soil", (96, 72, 48), shades=2, rough=1.0)
_family("grass_hedge", "foliage", (62, 110, 46), shades=3, rough=0.9)
_family("foliage_green", "foliage", (52, 104, 40), shades=3, rough=0.9)
_family("foliage_palm", "foliage", (70, 124, 46), shades=3, rough=0.85)
_family("foliage_pine", "foliage", (34, 74, 38), shades=3, rough=0.9)
_family("foliage_bloom", "foliage", (210, 80, 140), shades=2, rough=0.85)
_family("bark", "wood", (88, 64, 44), shades=3, rough=0.95)
_family("palm_trunk", "wood", (140, 112, 80), shades=2, rough=0.95)
_add("rubber_black", "rubber_plastic", (22, 22, 24), rough=0.9)
_add("plastic_grey", "rubber_plastic", (110, 112, 116), rough=0.6)
_add("plastic_white", "rubber_plastic", (230, 230, 228), rough=0.5)
_add("plastic_green", "rubber_plastic", (40, 120, 60), rough=0.6)
_add("fabric_red", "fabric", (190, 50, 46), rough=0.95)
_add("fabric_green", "fabric", (40, 120, 80), rough=0.95)
_add("fabric_blue", "fabric", (40, 80, 150), rough=0.95)
_add("fabric_stripe_white", "fabric", (236, 232, 222), rough=0.95)
_add("fabric_orange", "fabric", (230, 130, 40), rough=0.95)
# Paints for vehicles (steel-backed so cars are heavy and dent rather than shatter)
for _n, _c in [("red", (176, 24, 28)), ("white", (232, 232, 230)), ("black", (24, 26, 30)),
               ("silver", (170, 174, 180)), ("blue", (30, 70, 150)), ("yellow", (232, 186, 30)),
               ("green", (40, 110, 70)), ("olive", (84, 92, 60)), ("sand", (190, 170, 128)),
               ("orange", (220, 110, 30)), ("teal", (30, 140, 150)), ("police_navy", (24, 34, 66))]:
    _add(f"paint_{_n}", "steel", _c, rough=0.25)
# Lights / signs
_add("light_warm", "light", (255, 214, 160), emissive=255, rough=0.2, flags=FLAG_NIGHT_LIGHT)
_add("light_cool", "light", (210, 235, 255), emissive=255, rough=0.2, flags=FLAG_NIGHT_LIGHT)
_add("light_red_beacon", "light", (255, 30, 20), emissive=255, rough=0.2, flags=FLAG_ALWAYS_EMISSIVE)
_add("light_green", "light", (40, 255, 90), emissive=255, rough=0.2, flags=FLAG_ALWAYS_EMISSIVE)
_add("light_amber", "light", (255, 160, 20), emissive=255, rough=0.2, flags=FLAG_ALWAYS_EMISSIVE)
_add("light_blue", "light", (60, 140, 255), emissive=255, rough=0.2, flags=FLAG_ALWAYS_EMISSIVE)
_add("light_taillight", "light", (200, 20, 20), emissive=120, rough=0.2, flags=FLAG_NIGHT_LIGHT)
_add("light_headlight", "light", (255, 250, 230), emissive=200, rough=0.2, flags=FLAG_NIGHT_LIGHT)
_add("neon_cyan", "light", (40, 230, 255), emissive=255, rough=0.2, flags=FLAG_ALWAYS_EMISSIVE)
_add("neon_pink", "light", (255, 60, 180), emissive=255, rough=0.2, flags=FLAG_ALWAYS_EMISSIVE)
_add("neon_amber", "light", (255, 150, 30), emissive=255, rough=0.2, flags=FLAG_ALWAYS_EMISSIVE)
_add("screen_green", "light", (40, 240, 110), emissive=230, rough=0.2, flags=FLAG_ALWAYS_EMISSIVE)
_add("marking_white", "concrete", (236, 236, 232), rough=0.6)
_add("marking_yellow", "concrete", (236, 190, 40), rough=0.6)

# Phase 8: Refinery & desert palette additions (appended so existing indices stay identical)
_add("crude_oil_dark", "crude_oil", (20, 18, 16), rough=0.15)
_add("crude_oil_sheen", "crude_oil", (34, 30, 26), rough=0.10)
_add("pipe_steel_grey", "pipe_steel", (136, 142, 148), rough=0.38)
_add("pipe_steel_yellow", "pipe_steel", (224, 176, 36), rough=0.40)
_add("pipe_steel_red", "pipe_steel", (184, 42, 34), rough=0.40)
_add("fuel_amber", "flammable_fuel", (196, 128, 32), rough=0.12)
_add("fuel_clear", "flammable_fuel", (220, 198, 118), rough=0.10)
_add("flare_flame", "light", (255, 136, 28), emissive=255, rough=0.1, flags=FLAG_ALWAYS_EMISSIVE)
_family("desert_brick", "brick", (194, 164, 122), shades=3, rough=0.92)
_family("bunker_concrete", "reinforced_concrete", (132, 126, 114), shades=2, rough=0.92)

# Phase 9: Furniture palette entries (221..255, 35 entries)
_add("fp_oak", "wood_panel", (196, 156, 106), rough=0.647)
_add("fp_walnut", "wood_panel", (104, 70, 46), rough=0.647)
_add("fp_white", "wood_panel", (238, 236, 230), rough=0.647)
_add("fp_black", "wood_panel", (44, 42, 42), rough=0.647)
_add("fp_grey", "wood_panel", (150, 150, 148), rough=0.647)
_add("lam_white", "laminate", (232, 232, 228), rough=0.349)
_add("lam_grey", "laminate", (118, 122, 126), rough=0.349)
_add("lam_black", "laminate", (40, 42, 46), rough=0.349)
_add("up_grey", "foam_cushion", (132, 134, 140), rough=0.949)
_add("up_beige", "foam_cushion", (208, 192, 160), rough=0.949)
_add("up_navy", "foam_cushion", (38, 52, 92), rough=0.949)
_add("up_charcoal", "foam_cushion", (62, 64, 68), rough=0.949)
_add("up_burgundy", "foam_cushion", (112, 38, 50), rough=0.949)
_add("up_teal", "foam_cushion", (46, 118, 120), rough=0.949)
_add("lea_brown", "leather", (110, 64, 38), rough=0.549)
_add("lea_black", "leather", (30, 28, 28), rough=0.549)
_add("cer_white", "ceramic", (240, 240, 238), rough=0.118)
_add("pc_black", "plastic_casing", (30, 32, 36), rough=0.498)
_add("pc_white", "plastic_casing", (226, 228, 230), rough=0.498)
_add("pc_grey", "plastic_casing", (120, 124, 130), rough=0.498)
_add("bk_red", "paper_books", (150, 40, 40), rough=0.898)
_add("bk_blue", "paper_books", (40, 64, 120), rough=0.898)
_add("bk_green", "paper_books", (44, 100, 60), rough=0.898)
_add("bk_brown", "paper_books", (110, 80, 50), rough=0.898)
_add("bk_cream", "paper_books", (224, 214, 190), rough=0.898)
_add("tube_grey", "steel_tube", (150, 154, 160), rough=0.4)
_add("tube_dark", "steel_tube", (56, 58, 64), rough=0.4)
_add("tube_yellow", "steel_tube", (220, 170, 40), rough=0.4)
_add("cb_brown", "cardboard", (176, 136, 92), rough=0.949)
_add("tx_red", "textile_thin", (176, 52, 48), rough=0.949)
_add("tx_blue", "textile_thin", (52, 84, 150), rough=0.949)
_add("tx_cream", "textile_thin", (232, 224, 204), rough=0.949)
_add("pt_white", "plastic_thin", (232, 232, 230), rough=0.549)
_add("pt_black", "plastic_thin", (34, 36, 40), rough=0.549)
_add("mirror", "glass", (200, 214, 222), rough=0.02)

assert len(_entries) <= 256, f"palette overflow: {len(_entries)} entries"
PALETTE = _entries
P = {e[0]: i for i, e in enumerate(_entries)}


def shade(prefix, rng):
    """Random shade index from a palette family (prefix_0..prefix_n)."""
    opts = [P[k] for k in P if k.startswith(prefix + "_") and k[len(prefix) + 1:].isdigit()]
    if not opts:
        return P[prefix]
    return opts[rng.randrange(len(opts))]


def family(prefix):
    opts = [P[k] for k in P if k.startswith(prefix + "_") and k[len(prefix) + 1:].isdigit()]
    return opts if opts else [P[prefix]]


def material_of(palette_index):
    return PALETTE[palette_index][1]


def write_materials_file(path):
    """materials.bin: material table + palette. See docs/WORLD_FORMAT.md."""
    with open(path, "wb") as f:
        f.write(b"ACMT")
        f.write(struct.pack("<III", 2, len(MATERIALS), 256))
        for (mid, name, dens, hard, strength, flam, sound, debris) in MATERIALS:
            nb = name.encode("ascii")[:23]
            f.write(struct.pack("<B23sffffBB2x", mid, nb, float(dens), hard, strength, flam, sound, debris))
        for i in range(256):
            if i < len(PALETTE):
                name, mat, rgb, em, rough, flags = PALETTE[i]
            else:
                name, mat, rgb, em, rough, flags = ("unused", 0, (255, 0, 255), 0, 255, 0)
            nb = name.encode("ascii")[:23]
            f.write(struct.pack("<B3BBBB23s", mat, rgb[0], rgb[1], rgb[2], em, rough, flags, nb))
