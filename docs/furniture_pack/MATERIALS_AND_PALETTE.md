# Materials and palette plan

The existing 20 materials (ids 0-19) and palette entries 0-207 are untouched. The pack reuses existing entries (steel_*, sheet_*, container_*, glass_*, light_*, screen_green, fabric_*, soil/foliage, tile...) and reserves **palette indices 208-250 (43 entries)** of the 48 free ones; **251-255 stay free** (5 entries).

Variants differ by *colour scheme* (7 home sets, 4 office, 4 industrial, 3 military), never by new entries.

## Extra materials (materials_extra.json)

| id | name | density | hardness | strength | flam | fallback in base mode | rationale |
|---|---|---|---|---|---|---|---|---|
| 20 | wood_panel | 120 | 0.25 | 0.3 | 0.8 | wood | 18 mm chipboard/MDF panel inside a 125 mm voxel: 650 kg/m3 * 18/125 + hardware -> ~120 kg/m3 |
| 21 | steel_tube | 260 | 0.8 | 0.9 | 0.0 | metal_sheet | 3 cm square tube (2 mm wall) legs/frames: ~260 kg/m3 effective in a 125 mm voxel |
| 22 | foam_cushion | 45 | 0.03 | 0.03 | 0.9 | fabric | PU foam (30-40 kg/m3) with a cover; mattresses and cushions |
| 23 | leather | 80 | 0.05 | 0.05 | 0.5 | fabric | upholstery leather over foam |
| 24 | ceramic | 320 | 0.35 | 0.25 | 0.0 | plaster | 1.2 cm sanitary ceramic shell (toilet, sink, bath) |
| 25 | plastic_casing | 130 | 0.3 | 0.25 | 0.6 | metal_sheet | 2-3 mm ABS casings of electronics, bins, printers |
| 26 | paper_books | 420 | 0.05 | 0.08 | 1.0 | wood | packed pages: book density ~700 kg/m3, ~60% fill on a shelf -> 420 |
| 27 | laminate | 230 | 0.35 | 0.3 | 0.5 | wood | 38 mm worktop board / office desk top |
| 28 | cardboard | 50 | 0.03 | 0.05 | 1.0 | fabric | corrugated carton with light contents (empty-ish); loaded cartons use paper_books |
| 29 | textile_thin | 15 | 0.02 | 0.02 | 1.0 | fabric | rugs, curtains, towels: 1-2 cm of fabric inside a 125 mm voxel (~1.5 kg/m2 -> 15 kg/m3) |
| 30 | plastic_thin | 40 | 0.25 | 0.2 | 0.6 | metal_sheet | 2-3 mm moulded plastic or sheet-metal panels (bins, shelf boards, whiteboards): ~40 kg/m3 |

## Reserved palette entries

| index | name | material | rgb | base-mode replacement |
|---|---|---|---|---|
| 208 | fp_oak | wood_panel | (196, 156, 106) | wood_light_2 |
| 209 | fp_walnut | wood_panel | (104, 70, 46) | wood_dark_2 |
| 210 | fp_white | wood_panel | (238, 236, 230) | wood_painted_white_1 |
| 211 | fp_black | wood_panel | (44, 42, 42) | bark_0 |
| 212 | fp_grey | wood_panel | (150, 150, 148) | palm_trunk_1 |
| 213 | fp_pine | wood_panel | (214, 184, 130) | wood_light_2 |
| 214 | lam_white | laminate | (232, 232, 228) | wood_painted_white_1 |
| 215 | lam_grey | laminate | (118, 122, 126) | wood_painted_blue_0 |
| 216 | lam_black | laminate | (40, 42, 46) | bark_0 |
| 217 | up_grey | foam_cushion | (132, 134, 140) | fabric_blue |
| 218 | up_beige | foam_cushion | (208, 192, 160) | fabric_stripe_white |
| 219 | up_navy | foam_cushion | (38, 52, 92) | fabric_blue |
| 220 | up_charcoal | foam_cushion | (62, 64, 68) | fabric_green |
| 221 | up_burgundy | foam_cushion | (112, 38, 50) | fabric_red |
| 222 | up_teal | foam_cushion | (46, 118, 120) | fabric_green |
| 223 | up_mustard | foam_cushion | (206, 160, 52) | fabric_orange |
| 224 | up_cream | foam_cushion | (236, 228, 208) | fabric_stripe_white |
| 225 | lea_brown | leather | (110, 64, 38) | fabric_red |
| 226 | lea_black | leather | (30, 28, 28) | fabric_green |
| 227 | lea_tan | leather | (176, 128, 78) | fabric_orange |
| 228 | cer_white | ceramic | (240, 240, 238) | plaster_white_3 |
| 229 | pc_black | plastic_casing | (30, 32, 36) | container_green |
| 230 | pc_white | plastic_casing | (226, 228, 230) | sheet_white_1 |
| 231 | pc_grey | plastic_casing | (120, 124, 130) | sheet_grey_0 |
| 232 | bk_red | paper_books | (150, 40, 40) | wood_dark_2 |
| 233 | bk_blue | paper_books | (40, 64, 120) | wood_painted_blue_0 |
| 234 | bk_green | paper_books | (44, 100, 60) | bark_1 |
| 235 | bk_brown | paper_books | (110, 80, 50) | wood_dark_2 |
| 236 | bk_cream | paper_books | (224, 214, 190) | wood_painted_white_0 |
| 237 | bk_black | paper_books | (36, 36, 40) | bark_0 |
| 238 | tube_grey | steel_tube | (150, 154, 160) | sheet_grey_1 |
| 239 | tube_dark | steel_tube | (56, 58, 64) | sheet_green_0 |
| 240 | tube_white | steel_tube | (232, 232, 230) | sheet_white_1 |
| 241 | tube_yellow | steel_tube | (220, 170, 40) | container_orange |
| 242 | cb_brown | cardboard | (176, 136, 92) | fabric_orange |
| 243 | tx_red | textile_thin | (176, 52, 48) | fabric_red |
| 244 | tx_blue | textile_thin | (52, 84, 150) | fabric_blue |
| 245 | tx_cream | textile_thin | (232, 224, 204) | fabric_stripe_white |
| 246 | tx_green | textile_thin | (60, 120, 84) | fabric_green |
| 247 | pt_white | plastic_thin | (232, 232, 230) | sheet_white_1 |
| 248 | pt_grey | plastic_thin | (116, 120, 126) | sheet_grey_0 |
| 249 | pt_black | plastic_thin | (34, 36, 40) | container_green |
| 250 | mirror | glass | (200, 214, 222) | glass_lit_cool |

## base vs ext

* **ext** needs the 11 extra materials in materials.bin and the reserved palette block; masses are realistic.
* **base** replaces every reserved entry with the nearest-colour existing entry of its fallback material, so it loads with today's materials.bin. Colours are approximate (the existing palette has only 5 fabric and 4 tile colours) and voxel masses are not realistic (wood panels become 550 kg/m3 wood...). Use `mass_scale_for_base` from the catalog if the engine can scale body mass per instance.
