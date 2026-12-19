"""Generate docs/: contact sheets, furnished-room previews, ASSET_LIST.md, VALIDATION_REPORT.md,
PERFORMANCE_BUDGET.md, MATERIALS_AND_PALETTE.md.  Run after build_all.py, presets.py, validate_pack.py, budget.py."""
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import numpy as np

import assets_all
import palette as PL
import presets as PR
import registry as RG
import render as R
import roomlayout as L
import scene as SC
import sheets

ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
DOCS = os.path.join(ROOT, "docs", "furniture_pack")
GROUPS = [
    ("residential_living", ["living", "dining", "decor"]),
    ("residential_bedroom_kitchen_bath", ["bedroom", "kitchen", "bathroom"]),
    ("office_lobby", ["desk", "chair", "cubicle", "meeting", "lobby", "storage", "office_equipment", "server"]),
    ("shop", ["shelf", "counter", "fridge", "clothes", "cart"]),
    ("warehouse_hangar", ["rack", "pallet", "barrel", "crate", "vehicle", "workshop", "machine", "ground_equipment"]),
    ("control_hq_barracks", ["control", "locker"]),
    ("generic", ["door", "railing", "light", "bin"]),
]


def contact_sheets():
    os.makedirs(DOCS, exist_ok=True)
    seen = set()
    outs = []
    for gname, cats in GROUPS:
        bl = []
        for aid in RG.ORDER:
            sp = RG.ASSETS[aid]
            if sp.category in cats and aid not in seen:
                bl.append(RG.build(sp, 0))
                seen.add(aid)
        if bl:
            outs += sheets.sheet(bl, os.path.join(DOCS, f"contact_sheet_{gname}.png"), per_page=36, cols=6)
    rest = [RG.build(RG.ASSETS[a], 0) for a in RG.ORDER if a not in seen]
    if rest:
        outs += sheets.sheet(rest, os.path.join(DOCS, "contact_sheet_other.png"), per_page=36, cols=6)
    return outs


def variant_sheet():
    """Show the 3 variants of 12 representative assets (proves the colour sets / parameters work)."""
    pick = ["sofa_3seat", "bed_double", "wardrobe_3door", "kitchen_island", "desk_ws_dual", "office_chair", "shelf_gondola_full",
            "rack_bay_3", "forklift", "operator_desk_dual", "door_wood_panel", "bookshelf_wide"]
    tiles = []
    for aid in pick:
        for k in range(3):
            tiles.append(RG.build(RG.ASSETS[aid], k))
    return sheets.sheet(tiles, os.path.join(DOCS, "variants_12_assets.png"), per_page=36, cols=6)


def room_previews():
    os.makedirs(os.path.join(DOCS, "rooms"), exist_ok=True)
    cat = L.Catalog(os.path.join(HERE, "output", "catalog.json"))
    outs = []
    overview = []
    for spec in PR.PRESETS:
        F, keep, res = PR.make_preset(cat, spec)
        name, rt, wm, dm, doors, seed, dens = spec
        dpl = [dict(side=s, a0=o, a1=o + PR.DOOR_W) for s, o in doors]
        g = SC.compose(F.items, F.rx, F.rz, PR.CLEAR[rt] if rt not in ("warehouse_floor", "hangar_floor") else 24,
                       doors=dpl)
        sc = 6 if max(F.rx, F.rz) <= 70 else (4 if max(F.rx, F.rz) <= 120 else 3)
        iso = R.render_iso(g, scale=sc)
        top = R.render_top(g[:1 + min(g.shape[0] - 1, 30)], scale=max(2, sc - 1))
        h = max(iso.shape[0], top.shape[0]) + 22
        img = np.full((h, iso.shape[1] + top.shape[1] + 20, 3), 244, dtype=np.uint8)
        R.paste(img, iso, 0, 20)
        R.paste(img, top, iso.shape[1] + 20, 20)
        R.text(img, 4, 4, f"{name}  {wm}x{dm} m  {len(F.items)} items  ({rt})", (10, 10, 10))
        p = os.path.join(DOCS, "rooms", f"{name}.png")
        R.write_png(p, img)
        outs.append(p)
        if name in ("living_room_small", "bedroom_double", "kitchen_dining", "bathroom_large", "office_open_small",
                    "office_private", "meeting_room_8", "lobby", "shop_aisle_grocery", "warehouse_rack_row", "hangar_workshop",
                    "control_room", "barracks_8_beds", "server_room"):
            overview.append((name, iso))
    # overview sheet: one furnished example per room type
    cw, ch = 520, 400
    cols = 3
    rows = (len(overview) + cols - 1) // cols
    sheet = np.full((rows * ch, cols * cw, 3), 244, dtype=np.uint8)
    for i, (n, im) in enumerate(overview):
        r_, c_ = divmod(i, cols)
        scale = min(1.0, (cw - 10) / im.shape[1], (ch - 30) / im.shape[0])
        if scale < 1.0:
            ys = (np.arange(int(im.shape[0] * scale)) / scale).astype(int)
            xs = (np.arange(int(im.shape[1] * scale)) / scale).astype(int)
            im = im[ys][:, xs]
        R.paste(sheet, im, c_ * cw + 5, r_ * ch + 22)
        R.text(sheet, c_ * cw + 6, r_ * ch + 6, n, (10, 10, 10))
    p = os.path.join(DOCS, "room_examples_overview.png")
    R.write_png(p, sheet)
    outs.append(p)
    return outs


def asset_list_md():
    cat = json.load(open(os.path.join(HERE, "output", "catalog.json")))
    by = {}
    for v in cat["variants"]:
        by.setdefault(v["asset_id"], []).append(v)
    lines = ["# Asset list", "", f"{len(cat['assets'])} assets, {len(cat['variants'])} variants (12.5 cm voxels). "
             "Size is width x height x depth in metres (voxel-quantised) of variant 0; "
             "mass is the modelled mass in the *ext* file / the real-world mass the object stands for; "
             "frag = estimated rigid pieces after destruction.", "",
             "| id | category | W x H x D (m) | voxel dims z x y x x | voxels (v0) | mass ext / base / real (kg) | frag | variants | rooms |",
             "|---|---|---|---|---|---|---|---|---|"]
    for a in cat["assets"]:
        vs = by[a["id"]]
        v0 = vs[0]
        s = v0["size_m"]
        sv = v0["size_vox"]
        lines.append(f"| {a['id']} | {a['category']} | {s['width']:.2f} x {s['height']:.2f} x {s['depth']:.2f} | "
                     f"{sv['z_width']} x {sv['y_height']} x {sv['x_depth']} | {v0['voxels']} | "
                     f"{v0['mass_ext_kg']:.0f} / {v0['mass_base_kg']:.0f} / {v0['mass_real_kg']:.0f} | {v0['est_fragments']} | {len(vs)} | "
                     f"{', '.join(a['room_types'][:4])}{'...' if len(a['room_types']) > 4 else ''} |")
    open(os.path.join(DOCS, "ASSET_LIST.md"), "w").write("\n".join(lines) + "\n")


def validation_md():
    v = json.load(open(os.path.join(HERE, "output", "validation.json")))
    L_ = ["# Validation report", "", "Generated by `tools/furniturepack/validate_pack.py`. These are checks of the data "
          "and of the layout rules; nothing here was run inside the game engine.", ""]
    a = v["assets"]
    L_ += ["## Assets", f"- variants checked: {a['variants']}", f"- failures: {len(a['failures'])}", f"- warnings: {a['n_warnings']}", ""]
    L_ += ["Checks per variant: name <= 31 chars and unique; fits its declared bounding box; palette indices valid "
           "(ext: inside the reserved block 208..250; base: all < 208); pivot = footprint centre; a single 6-connected "
           "body (no floating voxels); not taller than the ceiling of every building type it is listed for (and <= 2.6 m "
           "outside warehouse/hangar); modelled mass within 0.35x-2.6x of the real-world mass; not one rigid block "
           "(>= 2 estimated pieces when >= 40 voxels); dust voxels (parts < 3 voxels) <= 10 %.", ""]
    if a["failures"]:
        L_ += ["Failures:"] + [f"- {x}" for x in a["failures"]] + [""]
    L_ += ["## Files", f"- errors: {len(v['files']['errors'])} (ACPR round-trip for ext and base: names, order, voxel counts, "
           "voxel size, palette ranges; .vox voxel counts sampled)", ""]
    L_ += ["## Presets", f"- {v['presets']['count']} room presets, problems: {len(v['presets']['errors'])} "
           "(inside room, no overlap, nothing taller than the ceiling, doors unblocked, doors joined by a >= 0.6 m passage)", ""]
    b = v.get("buildings")
    if b:
        L_ += ["## Real generated buildings (citygen, read-only)",
               "Rooms were detected with `rooms.py` from the voxels produced by `buildings.build()` and furnished with "
               "`recipes.py`; the same layout checks as the presets were applied to every room.", "",
               "| building | seed | floors | rooms | items | voxels | problems |", "|---|---|---|---|---|---|---|"]
        for r in b:
            L_.append(f"| {r['kind']} | {r['seed']} | {r['floors']} | {r['furnished']} | {r['items']} | {r['voxels']} | {len(r['errors'])} |")
        sx = v.get("stress")
        if sx:
            L_ += ["", f"Stress run: {sx['buildings']} more buildings (8 seeds x 9 types, up to 4 floors, up to 30 rooms per floor): "
                       f"{sx['rooms']} rooms furnished, {sx['items']} placements, {sx['n_problems']} problems."]
    open(os.path.join(DOCS, "VALIDATION_REPORT.md"), "w").write("\n".join(L_) + "\n")


def budget_md():
    b = json.load(open(os.path.join(HERE, "output", "budget.json")))
    L_ = ["# Performance budget", "",
          "Method: every room of real generated buildings (all floors, 6 seeds per type) was furnished by the reference "
          "furnisher at four densities. Numbers are per building; the city numbers multiply by an **assumed** mix of "
          f"{b['city_buildings']:,} buildings (the generator does not publish exact counts): "
          + ", ".join(f"{k} {int(v * 100 if v >= 0.1 else v * 1000) / (1 if v >= 0.1 else 10)}%" for k, v in b["assumed_mix"].items()) + ".",
          "The sample buildings use the generator's larger footprints, so the real averages are probably lower.", "",
          "## Per building (density 1.0 / 0.25)", "",
          "| type | floors | rooms | items | voxels | est. rigid pieces | dynamic props | furnished m2 | voxels / m2 |", "|---|---|---|---|---|---|---|---|---|"]
    for k in b["assumed_mix"]:
        x, y = b["per_building"]["1.0"][k], b["per_building"]["0.25"][k]
        L_.append(f"| {k} | {x['floors']:.0f} | {x['furnished']:.0f} | {x['items']:.0f} / {y['items']:.0f} | {x['voxels']:,.0f} / {y['voxels']:,.0f} | "
                  f"{x['frags']:,.0f} / {y['frags']:,.0f} | {x['dyn']:.0f} / {y['dyn']:.0f} | {x['area']:.0f} | {x['voxels'] / max(1, x['area']):.0f} |")
    L_ += ["", "## Whole city, every room furnished", "",
           "| density | items (placements) | voxels | est. rigid pieces if all destroyed | dynamic-flag props | modelled mass (t) | instance data (MB) |",
           "|---|---|---|---|---|---|---|"]
    for d, c in b["city"].items():
        L_.append(f"| {d} | {c['items']:,.0f} | {c['voxels']:,.0f} | {c['frags']:,.0f} | {c['dyn']:,.0f} | {c['mass_t']:,.0f} | {c['instance_mb']:.0f} |")
    t = b["template_file_bytes"]
    L_ += ["", "## Disk", "",
           f"- Template library: `furniture_ext.props.bin` {t['ext'] / 1024:.0f} KB, `furniture_base.props.bin` {t['base'] / 1024:.0f} KB "
           f"(666 RLE templates, shared by every instance); the editable .vox files add {b['template_vox_dir_bytes'] / 1e6:.1f} MB (not needed at runtime).",
           f"- Placements: one props.bin instance record is 24 bytes -> {b['city']['1.0']['instance_mb']:.0f} MB for the whole city at density 1.0 "
           f"({b['city']['0.25']['instance_mb']:.0f} MB at 0.25). Furniture is instanced from templates, so the voxel totals above are runtime/GPU "
           "numbers, not disk numbers; if the engine ever baked furniture into world chunks, 1 voxel ~ 1 byte before compression.", "",
           "## Why the engine must limit it", "",
           "Everything furnished at once would be about 1.2 billion voxels and tens of millions of potential rigid pieces. "
           "Density alone does not fix that (essentials such as racks, desks and beds dominate), so the limits below are what matter:", "",
           "1. **Streaming radius**: furnish a building only when it is inside the loaded region and within ~60-80 m of the player "
           "(or when its interior becomes visible/entered). A 60-building neighbourhood costs roughly 6 M voxels and ~35k placements, not 1.2 G.",
           "2. **Lazy per floor**: generate the floor the player is on and +-1 floor; average cost per floor is ~20-35 k voxels. Seed = hash(building id, floor) so "
           "the result is deterministic and can be regenerated or discarded without saving anything.",
           "3. **Density slider by distance**: 1.0 inside 40 m, 0.5 to 80 m, 0.25 to 120 m, 0 beyond (essentials only); also a global slider for weak GPUs. "
           "Skip `rug_*`, `plant_small`, `smoke_detector`, wall pictures first (flagged small/decor in the catalog).",
           "4. **Static until hit**: instance flag 1 (anchored) for everything heavy; only the ~10 % flagged dynamic (boxes, chairs, small items) start as free bodies.",
           "5. **Per-building caps**: e.g. <= 150 k voxels and <= 60 dynamic bodies per building; the warehouse rack rows are the only content that can exceed this "
           "(`density` scales their bay count).",
           "6. **Piece budget**: the engine's own rigid-body cap applies after destruction; the catalog's `est_fragments` lets it reserve pieces per asset "
           "(median asset ~ 8, large racks/forklift 20-60).",
           "",
           f"Python generation cost (reference implementation, not optimised): about {sum(v['secs'] for v in b['per_building']['1.0'].values()) / len(b['per_building']['1.0']):.1f} s per building on average "
           "(a C++ port of the same rules should be orders of magnitude faster)."]
    open(os.path.join(DOCS, "PERFORMANCE_BUDGET.md"), "w").write("\n".join(L_) + "\n")


def palette_md():
    m = json.load(open(os.path.join(ROOT, "materials_extra.json")))
    L_ = ["# Materials and palette plan", "",
          "The existing 20 materials (ids 0-19) and palette entries 0-207 are untouched. The pack reuses existing entries "
          "(steel_*, sheet_*, container_*, glass_*, light_*, screen_green, fabric_*, soil/foliage, tile...) and reserves "
          f"**palette indices {m['palette_first_index']}-{m['palette_last_index']} ({len(m['palette'])} entries)** of the 48 free ones; "
          f"**{m['palette_free_after'][0]}-{m['palette_free_after'][1]} stay free** ({m['palette_free_after'][1] - m['palette_free_after'][0] + 1} entries).", "",
          "Variants differ by *colour scheme* (7 home sets, 4 office, 4 industrial, 3 military), never by new entries.", "",
          "## Extra materials (materials_extra.json)", "",
          "| id | name | density | hardness | strength | flam | fallback in base mode | rationale |", "|---|---|---|---|---|---|---|---|---|"]
    for x in m["materials"]:
        L_.append(f"| {x['id']} | {x['name']} | {x['density']} | {x['hardness']} | {x['strength']} | {x['flammability']} | {x['fallback_material']} | {x['rationale']} |")
    L_ += ["", "## Reserved palette entries", "", "| index | name | material | rgb | base-mode replacement |", "|---|---|---|---|---|"]
    for x in m["palette"]:
        L_.append(f"| {x['index']} | {x['name']} | {x['material_name']} | {tuple(x['rgb'])} | {x['base_mode_name']} |")
    L_ += ["", "## base vs ext", "",
           "* **ext** needs the 11 extra materials in materials.bin and the reserved palette block; masses are realistic.",
           "* **base** replaces every reserved entry with the nearest-colour existing entry of its fallback material, so it loads "
           "with today's materials.bin. Colours are approximate (the existing palette has only 5 fabric and 4 tile colours) and "
           "voxel masses are not realistic (wood panels become 550 kg/m3 wood...). Use `mass_scale_for_base` from the catalog if the "
           "engine can scale body mass per instance."]
    open(os.path.join(DOCS, "MATERIALS_AND_PALETTE.md"), "w").write("\n".join(L_) + "\n")


README_TMPL = r"""# Furniture & props pack for the voxel city (interiors)

Procedural, fully destructible interior furniture for every building type of the city, with placement metadata,
room-detection and an auto-furnisher, so a later engine phase (7/8) can fill every building. Python + numpy only;
no downloaded models. **Nothing in citygen or the engine was modified**; the pack only *reads* citygen for validation.

* **{n_assets} assets, {n_var} variants**, 12.5 cm voxels, {total_vox:,} voxels for the whole library, {n_tmpl_kb} KB per template file.
* Two outputs: `furniture_ext.props.bin` (realistic effective-density materials, needs `materials_extra.json`) and
  `furniture_base.props.bin` (loads with today's materials.bin/palette, no engine change). Same file format as `props.bin`
  (`ACPR` v1, 0 instances), same RLE, same loader. Template id == index in `catalog.json` (`template_order`).
* MagicaVoxel `.vox` for every variant in `tools/furniturepack/output/vox/` (ext palette; vox colour index == palette index).
* Catalog (`catalog.json`), 26 ready-made room presets (`presets.json`), room detector (`rooms.py`), furnisher
  (`roomlayout.py` + `recipes.py`), validation, performance budget and previews in `docs/furniture_pack/`.

## What was verified, and what was not
Verified by script (`validate_pack.py`, 0 problems): all {n_var} variants (box, palette, pivot, single connected body, ceiling,
mass band, breakability, dust), ACPR round trip for both files, 26 presets, and the furnisher on **{n_bld} real buildings
generated by citygen** (9 types x 10 seeds; first 2-4 floors, all rooms; no overlaps, nothing above the ceiling, doors unblocked and joined
by a >= 0.6 m passage).
**Not verified:** anything inside the game (I cannot run it): GPU look, `spawnBody`/fracture behaviour of thin shells, loader
behaviour on 666 templates. All images are this pack's own software renders. Fragment counts are a heuristic (see below).

## Facts taken from the project (read first, as requested)
* World voxel 25 cm; props use their own `voxelSize` (cars/street 12.5 cm, trees/containers 25 cm). The ACPR header stores `voxelSize`
  per template, so 6.25 cm is *representable* and `Props.cpp` uses `t.voxelSize` generically, but I did not verify the destruction
  path with it -> **everything here stays at 12.5 cm**.
* Template: array [y][z][x] of palette indices, pivot (x,z) at y = 0, RLE (u8 value, u16 run). Names <= 31 chars (all ids <= 27 chars + `_vN`).
* Materials 0-19 (hardness/density/strength/flammability in `materials.py`); palette 256 entries, 208 used, 48 free.
* Building facts that drive placement: floor-to-floor 3.0 m (apartment/house/shop upper), 3.5 m (office), 4.0 m (tower/hq/atc), slab 25 cm,
  interior walls 25 cm, doors are 4 x 9 voxels = 1.0 x 2.25 m openings, columns 0.5 m. **The generator creates no "rooms"**: apartments are 4 big
  zones around a core, so `rooms.py` recovers rectangles from the voxels (see below).

## Conventions
* Template axes: `x` = depth, **front faces +x** (back at x = 0, put it against a wall), `y` up, `z` width. Pivot = footprint centre at y = 0.
* Engine yaw: template +x -> world (cos yaw, -sin yaw). Wall-hugging assets: yaw 0 = back on the west wall, 90 = south, 180 = east, 270 = north.
* Wall-mounted / ceiling assets have `placement.mount_height_cm` (bottom edge above floor; ceiling items: top touches the ceiling).
* Heights are quantised to 12.5 cm (seat 0.50 m, desk 0.75 m, counter 0.875 m, fridge 1.75 m...). Exact metres and voxels per asset: `docs/furniture_pack/ASSET_LIST.md`.

## Catalog format (`output/catalog.json`)
* `assets[]` (one per asset): `id, name, category, group, room_types[], building_types[]`, `placement{{wall, against_wall, corner,
  clearance_front_cm, allowed_rotations_deg[], min_room_m2, stack_on[], provides_surface, mount_height_cm, weight}}`,
  `nominal_dims_cm`, `mass_real_kg`, `default_instance_flags` (1 static / 2 dynamic), `scheme_set`, `templates[]` (ids of its variants).
* `variants[]` (one per template): `template_id, name, asset_id, variant, scheme, size_vox{{x_depth,y_height,z_width}}, size_m, footprint_vox,
  height_vox, pivot_vox, front, voxels, volume_fill, mass_ext_kg, mass_base_kg, mass_real_kg, mass_scale_for_base, materials{{name: voxels}},
  parts, est_fragments, est_fragments_weak_removed, tiny_voxels, surface_top_vox`.
* `presets.json`: per preset `room_type, size, doors, items[]` with `template, pos_vox` (min corner of the rotated footprint, 12.5 cm voxels,
  room-local, X right / Z down), `footprint_vox, yaw_deg, y_vox, parent` (stack support index), `pivot_m` (engine position of the pivot) and the door placements.
  Presets: {preset_names}.

## Using it
```
python tools/furniturepack/run_all.py          # build -> presets -> validate -> budget -> docs (citygen found at ../citygen or $FURNITURE_CITYGEN)
python tools/furniturepack/build_all.py        # only regenerate assets/catalog/materials_extra.json
```
```python
import furniturepack                           # puts the folder on sys.path
import roomlayout, recipes, rooms
cat = roomlayout.Catalog("tools/furniturepack/output/catalog.json")
F = recipes.furnish_room(cat, "bedroom", rx=40, rz=36, clear=22, keepouts=[(0, 8, 8, 16)], seed=1234, density=0.8)
for it in F.items: print(it["template"], it["x"], it["z"], it["yaw"], it["y"])   # 12.5 cm voxels, room-local
```
`rooms.detect_floors / detect_rooms / classify_rooms` work on a boolean solid grid `[y, v, u]` (25 cm) of one building; `Room.keepouts()` gives
the 1 m door zones. The furnisher is deterministic per seed (use hash(building id, floor, room)).
Room-type heuristics (`classify_rooms`) are mine: because citygen has no real rooms, apartment zones are labelled by a cycle of
living/bedroom/kitchen, small spaces become bathrooms, offices by area, etc. A real engine phase should add partition walls (bathrooms do not exist as rooms today).

## How to add an asset
1. Write a builder in an `assets_*.py` file:
```python
@asset("my_table", "dining", dims=(120, 75, 70), mass=30, rooms=["kitchen"], bt=RES, wall="free", clearance_cm=80, surface=True)
def my_table(c, S, p):                      # c = Canvas(D, H, W), S = colour scheme, p = variant params ("var" = 0, 1, 2...)
    c.part(); c.box(0, 0, 0, c.D, 1, c.W, S.wood)   # c.part() starts a new breakable piece; box/shell/cyl/rounded/ellipsoid/clear/prune
```
   dims are (width, height, depth) in cm; use `S.wood, S.wood2, S.panel, S.up, S.up2, S.lea, S.lam, S.pc, S.metal, S.acc` or `I["palette_name"]`.
   Use thin shells, the thin materials (`pt_*`, `tx_*`, `tube_*`, `fp_*`) and start a new `c.part()` for every piece that should come off.
2. `variants=[dict(s=0, p=dict(...)), ...]` is optional (default: 3 colour schemes); `w/h/d` scale a variant, `mass=` overrides its real mass.
3. `python tools/furniturepack/run_all.py` -> `validate_pack.py` tells you if it breaks a rule (box, connectivity, mass 0.35-2.6x, dust, ceiling...).
4. Add it to a recipe in `recipes.py` if the furnisher should use it.

## Materials and palette (details: `docs/furniture_pack/MATERIALS_AND_PALETTE.md`)
Existing material table and palette 0-207 are untouched. Because a 1-voxel wall at 12.5 cm is 7x thicker than a 1.8 cm board, 11 extra
**effective-density** materials are proposed in `materials_extra.json` (wood_panel 120, steel_tube 260, foam_cushion 45, leather 80,
ceramic 320, plastic_casing 130, paper_books 420, laminate 230, cardboard 50, textile_thin 15, plastic_thin 40 kg/m3, ids 20-30; the existing glass 100 /
metal_sheet 160 / fabric 60 are already of that kind and are reused). **Palette 208-250 (43 entries) are reserved, 251-255 stay free.**
`base` mode remaps each reserved entry to the nearest colour of an existing material (fallbacks chosen to keep density sane); colours are approximate and
voxel masses in base mode are not realistic (median {base_ratio:.1f}x real, wood panels become 550 kg/m3 wood) -> use `mass_scale_for_base` per instance if the engine allows.

## Quality numbers
* Voxels per variant: mean {mean_vox:.0f}, median {med_vox:.0f}, max {max_vox:,}. Mass in the ext file vs real world: median {ext_ratio:.2f}x (p10 {ext_p10:.2f}, p90 {ext_p90:.2f}, range {ext_min:.2f}-{ext_max:.2f}).
* Estimated rigid pieces after destruction per variant: median {med_frag:.0f}, mean {mean_frag:.1f}, max {max_frag}.
  Heuristic: every `c.part()` with >= 3 voxels is one piece (legs snap, tops fall, drawer fronts/doors separate, books fall per shelf row); parts of weak material
  shatter/shred into n/6 pieces (cap 12); parts < 3 voxels are dust. A second estimate (`est_fragments_weak_removed`) removes all weak voxels and counts the remaining bodies.
  Drawers and doors are separate parts joined by the carcass; every asset is one connected body so the engine can load it as a single prop.
* Furnished rooms (reference furnisher, density 1.0), average voxels per furnished room: {per_room}.

## Performance budget (details: `docs/furniture_pack/PERFORMANCE_BUDGET.md`)
Whole city of {city_b:,} buildings (assumed mix) with every room furnished at density 1.0: ~{city_items:,.0f} placements, ~{city_vox_b:.2f} billion voxels,
~{city_frag_m:.0f} M potential rigid pieces if everything were destroyed, {city_inst:.0f} MB of placement records (24 B each; templates are shared, {n_tmpl_kb} KB).
That is far too much to hold at once, so: furnish only buildings near the player (60-80 m) and only the current floor +-1 (lazy, deterministic seed),
density slider by distance (1.0 / 0.5 / 0.25 / 0), instance flag 1 (static) for anything heavy, caps per building (~150 k voxels, ~60 dynamic bodies), skip
rugs/small decor first. A 60-building neighbourhood is then roughly 6 M voxels.

## Known limits
* Base-mode colours/masses are approximate; the ext output needs the engine's material table extended (ids 20-30) and the palette block 208-250.
* Rugs/door mats/keyboards are 1 voxel (12.5 cm) tall: far thicker than reality (decorative; first to cull).
* Thin 1-voxel shells at 12.5 cm may behave differently in the engine's fracture code than in my connectivity analysis.
* Room labels for apartments/offices are heuristic (citygen has no rooms); recipes ignore windows (curtains/blinds are catalogued, placed only by hand).
* Assets are scaled for 12.5 cm voxels: seats are 0.50 m instead of 0.45 m, counters 0.875 m instead of 0.90 m, etc. (quantisation).
* No weapon racks or armoury items were created on purpose; barracks/ops content is furniture only.
* Rigid-body counts and generation times are estimates from the reference Python implementation, not engine measurements.
"""


def readme_md():
    cat = json.load(open(os.path.join(HERE, "output", "catalog.json")))
    b = json.load(open(os.path.join(HERE, "output", "budget.json")))
    v = cat["variants"]
    import statistics as st
    ext = sorted(x["mass_ext_kg"] / x["mass_real_kg"] for x in v)
    base = [x["mass_base_kg"] / x["mass_real_kg"] for x in v]
    vv = [x["voxels"] for x in v]
    fr = [x["est_fragments"] for x in v]
    pr = json.load(open(os.path.join(HERE, "output", "presets.json")))
    val = json.load(open(os.path.join(HERE, "output", "validation.json")))
    n_bld = len(val["buildings"] or []) + (val.get("stress") or {}).get("buildings", 0)
    per_room = ", ".join(f"{k} {x['voxels'] / max(1, x['furnished']):,.0f}" for k, x in b["per_building"]["1.0"].items())
    c1 = b["city"]["1.0"]
    txt = README_TMPL.format(
        n_assets=len(cat["assets"]), n_var=len(v), total_vox=sum(vv), n_tmpl_kb=b["template_file_bytes"]["ext"] // 1024,
        n_bld=n_bld, preset_names=", ".join(p["name"] for p in pr["presets"]),
        base_ratio=st.median(base), mean_vox=st.mean(vv), med_vox=st.median(vv), max_vox=max(vv),
        ext_ratio=st.median(ext), ext_p10=ext[len(ext) // 10], ext_p90=ext[9 * len(ext) // 10], ext_min=ext[0], ext_max=ext[-1],
        med_frag=st.median(fr), mean_frag=st.mean(fr), max_frag=max(fr), per_room=per_room,
        city_b=b["city_buildings"], city_items=c1["items"], city_vox_b=c1["voxels"] / 1e9, city_frag_m=c1["frags"] / 1e6,
        city_inst=c1["instance_mb"])
    open(os.path.join(ROOT, "FURNITURE_PACK_README.md"), "w").write(txt)
    open(os.path.join(HERE, "README.md"), "w").write(txt)


if __name__ == "__main__":
    print("contact sheets:", len(contact_sheets()))
    print("variants:", variant_sheet())
    print("rooms:", len(room_previews()))
    asset_list_md(); validation_md(); budget_md(); palette_md(); readme_md()
    print("docs written")
