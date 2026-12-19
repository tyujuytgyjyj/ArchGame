"""Furniture palette: reuses the project palette (indices 0..207, snapshot in
base_palette.json) and reserves a small block of the 48 free entries (208..)
for furniture colours on thin/effective-density materials.

Two output modes share one authoring palette (the "ext" palette):
  ext  : uses the extra materials (ids 20..28) and the extra palette entries.
  base : every extra entry is remapped to the nearest-colour existing entry of
         its fallback material, so the pack loads with today's materials.bin.
"""
import json
import os

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
_snap = json.load(open(os.path.join(HERE, "base_palette.json")))

SOUND_CONCRETE, SOUND_BRICK, SOUND_GLASS, SOUND_METAL, SOUND_WOOD, SOUND_SOFT = range(6)
DEBRIS_DUST, DEBRIS_CHUNKS, DEBRIS_SHATTER, DEBRIS_SPLINTER, DEBRIS_BEND, DEBRIS_LEAVES = range(6)

BASE_MATERIALS = {m[0]: dict(id=m[0], name=m[1], density=m[2], hardness=m[3], strength=m[4],
                             flammability=m[5], sound=m[6], debris=m[7]) for m in _snap["materials"]}
BASE_MAT_ID = {v["name"]: k for k, v in BASE_MATERIALS.items()}
BASE_PALETTE = [tuple(e) for e in _snap["palette"]]      # (name, mat, rgb, emissive, rough, flags)
BASE_COUNT = len(BASE_PALETTE)                           # 221 (0..207 citygen + 208..220 Phase 8)
ORIG_BASE_COUNT = 208                                    # original Phase 2-7 palette count for base-mode fallback
assert BASE_COUNT == 221

# --------------------------------------------------------------- extra materials --
# Effective densities (kg/m3) for a 12.5 cm voxel that stands for a THIN real element,
# in the same spirit as the project's glass (100) / metal_sheet (160) entries.
# Remapped to IDs 23..33 so Phase 8 materials (20..22: crude_oil, pipe_steel, flammable_fuel) stay untouched.
# id, name, density, hardness, strength, flammability, sound, debris, fallback existing material
EXTRA_MATERIALS = [
    (23, "wood_panel", 120, 0.25, 0.30, 0.8, SOUND_WOOD, DEBRIS_SPLINTER, "wood"),        # 18 mm board in a 125 mm voxel
    (24, "steel_tube", 260, 0.80, 0.90, 0.0, SOUND_METAL, DEBRIS_BEND, "metal_sheet"),    # 3 cm tube leg/frame
    (25, "foam_cushion", 45, 0.03, 0.03, 0.9, SOUND_SOFT, DEBRIS_LEAVES, "fabric"),       # PU foam + cover
    (26, "leather", 80, 0.05, 0.05, 0.5, SOUND_SOFT, DEBRIS_LEAVES, "fabric"),
    (27, "ceramic", 320, 0.35, 0.25, 0.0, SOUND_BRICK, DEBRIS_SHATTER, "plaster"),        # 1.2 cm shell
    (28, "plastic_casing", 130, 0.30, 0.25, 0.6, SOUND_SOFT, DEBRIS_CHUNKS, "metal_sheet"),
    (29, "paper_books", 420, 0.05, 0.08, 1.0, SOUND_SOFT, DEBRIS_LEAVES, "wood"),         # packed pages
    (30, "laminate", 230, 0.35, 0.30, 0.5, SOUND_WOOD, DEBRIS_SPLINTER, "wood"),          # worktop board
    (31, "cardboard", 50, 0.03, 0.05, 1.0, SOUND_SOFT, DEBRIS_DUST, "fabric"),
    (32, "textile_thin", 15, 0.02, 0.02, 1.0, SOUND_SOFT, DEBRIS_LEAVES, "fabric"),       # rugs, curtains, towels (1-2 cm real)
    (33, "plastic_thin", 40, 0.25, 0.20, 0.6, SOUND_SOFT, DEBRIS_CHUNKS, "metal_sheet"),  # 2-3 mm bins/baskets
]
EXT_MAT = {m[1]: m[0] for m in EXTRA_MATERIALS}
ALL_MATERIALS = dict(BASE_MATERIALS)
for (i, n, d, h, s, f, snd, deb, fb) in EXTRA_MATERIALS:
    ALL_MATERIALS[i] = dict(id=i, name=n, density=d, hardness=h, strength=s, flammability=f, sound=snd,
                            debris=deb, fallback=BASE_MAT_ID[fb])
MAT_ID = dict(BASE_MAT_ID)
MAT_ID.update(EXT_MAT)

# --------------------------------------------------------------- extra palette --
# name, material, rgb  (emissive 0, roughness by material, flags 0). 41 entries -> 208..248
_X = []


def _x(mat, name, rgb, rough=0.7, em=0, flags=0):
    _X.append((name, MAT_ID[mat], rgb, em, int(rough * 255), flags))


# 35 furniture palette entries fitting exactly into free slots 221..255 (8 redundant colour variants aliased)
for n, c in [("fp_oak", (196, 156, 106)), ("fp_walnut", (104, 70, 46)), ("fp_white", (238, 236, 230)),
             ("fp_black", (44, 42, 42)), ("fp_grey", (150, 150, 148))]:
    _x("wood_panel", n, c, 0.65)
for n, c in [("lam_white", (232, 232, 228)), ("lam_grey", (118, 122, 126)), ("lam_black", (40, 42, 46))]:
    _x("laminate", n, c, 0.35)
for n, c in [("up_grey", (132, 134, 140)), ("up_beige", (208, 192, 160)), ("up_navy", (38, 52, 92)),
             ("up_charcoal", (62, 64, 68)), ("up_burgundy", (112, 38, 50)), ("up_teal", (46, 118, 120))]:
    _x("foam_cushion", n, c, 0.95)
for n, c in [("lea_brown", (110, 64, 38)), ("lea_black", (30, 28, 28))]:
    _x("leather", n, c, 0.55)
for n, c in [("cer_white", (240, 240, 238))]:
    _x("ceramic", n, c, 0.12)
for n, c in [("pc_black", (30, 32, 36)), ("pc_white", (226, 228, 230)), ("pc_grey", (120, 124, 130))]:
    _x("plastic_casing", n, c, 0.5)
for n, c in [("bk_red", (150, 40, 40)), ("bk_blue", (40, 64, 120)), ("bk_green", (44, 100, 60)),
             ("bk_brown", (110, 80, 50)), ("bk_cream", (224, 214, 190))]:
    _x("paper_books", n, c, 0.9)
for n, c in [("tube_grey", (150, 154, 160)), ("tube_dark", (56, 58, 64)), ("tube_yellow", (220, 170, 40))]:
    _x("steel_tube", n, c, 0.4)
for n, c in [("cb_brown", (176, 136, 92))]:
    _x("cardboard", n, c, 0.95)
for n, c in [("tx_red", (176, 52, 48)), ("tx_blue", (52, 84, 150)), ("tx_cream", (232, 224, 204))]:
    _x("textile_thin", n, c, 0.95)
for n, c in [("pt_white", (232, 232, 230)), ("pt_black", (34, 36, 40))]:
    _x("plastic_thin", n, c, 0.55)
_x("glass", "mirror", (200, 214, 222), 0.02)       # existing material (glass), new colour only
EXTRA_PALETTE = _X
EXTRA_FIRST = BASE_COUNT                           # 221
EXTRA_LAST = BASE_COUNT + len(EXTRA_PALETTE) - 1   # 255
RESERVED_SPARE = (EXTRA_LAST + 1, 255)
assert len(EXTRA_PALETTE) == 35 and EXTRA_FIRST == 221 and EXTRA_LAST == 255

PAL = list(BASE_PALETTE) + list(EXTRA_PALETTE)
IDX = {e[0]: i for i, e in enumerate(PAL)}
# Colour-set merge aliases (same material, zero dropped asset types)
COLOR_ALIASES = {
    "fp_pine": "fp_oak",
    "up_mustard": "up_beige",
    "up_cream": "up_beige",
    "lea_tan": "lea_brown",
    "bk_black": "bk_blue",
    "tube_white": "tube_grey",
    "tx_green": "tx_blue",
    "pt_grey": "pt_white",
}
for _alias, _target in COLOR_ALIASES.items():
    IDX[_alias] = IDX[_target]


def pal_material(i):
    return PAL[i][1]


# ---------------------------------------------------------------- base remap --
def _build_lut():
    lut = np.arange(256, dtype=np.uint8)
    for i in range(BASE_COUNT, len(PAL)):
        name, mat, rgb, *_ = PAL[i]
        fb = ALL_MATERIALS[mat].get("fallback", mat)
        best, bd = 0, 1e18
        for j in range(1, ORIG_BASE_COUNT):
            if BASE_PALETTE[j][1] != fb:
                continue
            r2 = BASE_PALETTE[j][2]
            d = sum((a - b) ** 2 for a, b in zip(rgb, r2))
            if d < bd:
                best, bd = j, d
        lut[i] = best
    for i in range(len(PAL), 256):
        lut[i] = 0
    return lut


LUT_BASE = _build_lut()
LUT_EXT = np.arange(256, dtype=np.uint8)


def density_of_palette(i, mode):
    """Effective density of a palette index in the given output mode."""
    if mode == "base":
        i = int(LUT_BASE[i])
        return BASE_MATERIALS[BASE_PALETTE[i][1]]["density"] if i else 0
    return ALL_MATERIALS[PAL[i][1]]["density"] if i else 0


def material_props(i, mode):
    if i == 0:
        return None
    if mode == "base":
        i = int(LUT_BASE[i])
        return BASE_MATERIALS[BASE_PALETTE[i][1]]
    return ALL_MATERIALS[PAL[i][1]]


def strength_of(i):
    return ALL_MATERIALS[PAL[i][1]]["strength"] if i else 0.0


def debris_of(i):
    return ALL_MATERIALS[PAL[i][1]]["debris"] if i else 0


# ----------------------------------------------------------- colour schemes --
class Scheme:
    """Role -> palette index. Variants differ by scheme, not by new palette entries."""

    def __init__(self, name, **roles):
        self.name = name
        for k, v in roles.items():
            setattr(self, k, IDX[v])


def _S(name, wood, wood2, up, up2, lea, lam, pc, acc, metal="tube_grey", paint="plaster_white_0", panel="fp_white"):
    return Scheme(name, wood=wood, wood2=wood2, up=up, up2=up2, lea=lea, lam=lam, pc=pc, acc=acc,
                  metal=metal, paint=paint, panel=panel)


HOME_SCHEMES = [
    _S("scandi", "fp_pine", "fp_white", "up_grey", "up_cream", "lea_tan", "lam_white", "pc_white", "fabric_blue", panel="fp_grey"),
    _S("modern_dark", "fp_walnut", "fp_black", "up_charcoal", "up_grey", "lea_black", "lam_black", "pc_black",
       "fabric_orange", metal="tube_dark", panel="fp_grey"),
    _S("classic", "fp_walnut", "fp_walnut", "up_burgundy", "up_beige", "lea_brown", "lam_grey", "pc_grey",
       "fabric_green", paint="plaster_cream_1", panel="fp_oak"),
    _S("rustic", "fp_oak", "fp_walnut", "up_beige", "up_mustard", "lea_tan", "lam_grey", "pc_grey", "fabric_red",
       paint="plaster_peach_1", panel="fp_white"),
    _S("mono_white", "fp_white", "fp_grey", "up_cream", "up_grey", "lea_tan", "lam_white", "pc_white",
       "fabric_blue", metal="tube_white", paint="plaster_white_1", panel="fp_oak"),
    _S("navy_teal", "fp_grey", "fp_oak", "up_navy", "up_teal", "lea_black", "lam_grey", "pc_grey", "fabric_orange",
       paint="plaster_sky_1", panel="fp_white"),
    _S("pop_mustard", "fp_oak", "fp_white", "up_mustard", "up_cream", "lea_brown", "lam_white", "pc_white",
       "fabric_green", paint="plaster_mint_1"),
]
OFFICE_SCHEMES = [
    _S("office_grey", "fp_grey", "fp_white", "up_charcoal", "up_grey", "lea_black", "lam_grey", "pc_black",
       "fabric_blue", metal="tube_grey"),
    _S("office_blue", "fp_white", "fp_grey", "up_navy", "up_grey", "lea_black", "lam_white", "pc_grey",
       "fabric_blue", metal="tube_grey"),
    _S("office_warm", "fp_oak", "fp_walnut", "up_teal", "up_beige", "lea_brown", "lam_grey", "pc_grey",
       "fabric_green", metal="tube_grey"),
    _S("office_dark", "fp_walnut", "fp_black", "up_charcoal", "up_burgundy", "lea_black", "lam_black", "pc_black",
       "fabric_red", metal="tube_dark"),
]
INDUSTRIAL_SCHEMES = [
    _S("ind_grey", "fp_oak", "fp_grey", "up_charcoal", "up_grey", "lea_black", "lam_grey", "pc_grey", "steel_yellow",
       metal="tube_grey"),
    _S("ind_yellow", "fp_pine", "fp_oak", "up_charcoal", "up_grey", "lea_black", "lam_grey", "pc_black",
       "steel_yellow", metal="tube_yellow"),
    _S("ind_blue", "fp_oak", "fp_grey", "up_grey", "up_navy", "lea_black", "lam_grey", "pc_grey", "container_blue",
       metal="tube_dark"),
    _S("ind_red", "fp_pine", "fp_oak", "up_charcoal", "up_grey", "lea_black", "lam_grey", "pc_black", "steel_red",
       metal="tube_grey"),
]
MIL_SCHEMES = [
    _S("mil_olive", "fp_oak", "fp_grey", "up_charcoal", "up_grey", "lea_black", "lam_grey", "pc_black",
       "paint_olive", metal="tube_dark"),
    _S("mil_sand", "fp_pine", "fp_oak", "up_beige", "up_grey", "lea_tan", "lam_grey", "pc_grey", "paint_sand",
       metal="tube_grey"),
    _S("mil_grey", "fp_grey", "fp_black", "up_charcoal", "up_grey", "lea_black", "lam_black", "pc_black",
       "paint_silver", metal="tube_grey"),
]
SCHEME_SETS = {"home": HOME_SCHEMES, "office": OFFICE_SCHEMES, "industrial": INDUSTRIAL_SCHEMES,
               "military": MIL_SCHEMES}


def used_extra_indices(schemes_sets=SCHEME_SETS):
    return sorted({i for i in range(EXTRA_FIRST, EXTRA_LAST + 1)})
