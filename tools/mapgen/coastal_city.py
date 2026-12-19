#!/usr/bin/env python3
"""Map definition & preview generator for Coastal City (maps/coastal_city).

By default this writes maps/coastal_city/map.json and preview.ppm pointing to
the existing 8 km world/ directory (no regeneration needed). Pass --regenerate
to invoke tools/citygen/citygen.py and build fresh voxel data into --out.
"""

import argparse
import json
import os
import struct
import subprocess
import sys
import zlib
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)
import common as C  # noqa: E402


def build_map_json():
    return {
        "schema_version": 1,
        "id": "coastal_city",
        "display_name": "Coastal City",
        "description": "8 km coastal metropolis with downtown skyscrapers, harbor marina, river bridges, and military airbase.",
        "size_meters": 8192,
        "difficulty": "Medium",
        "generator": "citygen 2.0",
        "seed": 2026,
        "spawn_pos": [-2198.0, 8.0, 1945.0],
        "spawn_heading": 0.0,
        "time_of_day": 17.4,
        "weather": "coastal_breeze",
        "sea_level": 0.0,
        "has_water": True,
        "desert_sand": False,
        "ambient_audio": "coastal",
        "preview_image": "preview.ppm",
        "allowed_tools": ["explosives", "rocket", "rifle", "wrecking_ball", "car_launcher", "hammer"],
        "allowed_vehicles": ["humvee", "bm21", "yukon", "savana", "icbm"],
        "allowed_aircraft": ["p51d", "f16c", "b52h"],
        "tips": [
            "Undercut one side of a downtown tower to topple it into neighboring structures.",
            "Press F8 anytime for Clean View (hides smoke, dust, fire & sparks for extra FPS).",
            "Use M to open the Tactical Strike Map for BM-21 artillery, B-52 runs, or ICBM strikes."
        ],
        "pois": [
            {"name": "spawn_player", "pos": [-2198.0, 8.0, 1945.0], "yaw": 0.0},
            {"name": "hq_terminal", "pos": [-2185.0, 8.0, 1940.0], "yaw": 0.0},
            {"name": "downtown_center", "pos": [-206.2, 6.1, 610.2], "yaw": 0.0},
            {"name": "icbm_pad", "pos": [-2140.0, 8.0, 1250.0], "yaw": 0.0},
            {"name": "marina_pier", "pos": [-432.0, 1.4, 2290.0], "yaw": 0.0}
        ],
        "medals": {
            "gold_seconds": 210.0,
            "silver_seconds": 360.0,
            "bronze_seconds": 600.0
        },
        "objectives": [
            {
                "id": "city_demolish_tower",
                "title": "Bring Down Downtown Block",
                "description": "Demolish at least 120 tonnes of structures in the downtown core.",
                "type": "destroy_tonnage",
                "optional": False,
                "target_pos": [-206.2, 8.0, 610.2],
                "target_radius": 260.0,
                "target_tons": 120.0,
                "reward_money": 3500,
                "reward_xp": 300
            },
            {
                "id": "city_clear_harbor",
                "title": "Clear Marina Hostiles",
                "description": "Eliminate hostile guards stationed near the coastal marina.",
                "type": "clear_enemies",
                "optional": False,
                "target_pos": [-432.0, 3.0, 2180.0],
                "target_radius": 140.0,
                "target_count": 6,
                "reward_money": 2500,
                "reward_xp": 220
            },
            {
                "id": "city_steal_cipher",
                "title": "Steal Harbor Cipher Drive",
                "description": "Grab the encrypted drive at the marina pier and escape back to Airbase HQ before the alarm expires.",
                "type": "steal_extract",
                "optional": False,
                "target_pos": [-432.0, 2.0, 2260.0],
                "target_radius": 12.0,
                "exit_pos": [-2185.0, 8.0, 1940.0],
                "exit_radius": 22.0,
                "alarm_seconds": 95.0,
                "alarm_guards": 6,
                "reward_money": 4000,
                "reward_xp": 350
            },
            {
                "id": "city_bonus_protect_hq",
                "title": "Bonus: Protect Airbase HQ",
                "description": "Keep the Airbase HQ building intact while completing all primary objectives.",
                "type": "protect_asset",
                "optional": True,
                "target_pos": [-2170.0, 8.0, 1940.0],
                "target_radius": 28.0,
                "max_damage_tons": 15.0,
                "reward_money": 2000,
                "reward_xp": 200
            }
        ]
    }


def generate_preview_from_terrain_bin(terrain_path, out_ppm, size=192):
    """Read existing terrain.bin directly to render preview.ppm without regenerating the 8 km city."""
    if not os.path.exists(terrain_path):
        return False
    with open(terrain_path, "rb") as f:
        if f.read(4) != b"ACTR":
            return False
        ver, n, spacing, ox, oz, hs, ho, comp, hlen, slen = struct.unpack("<IIfffffIII", f.read(40))
        sea = struct.unpack("<f", f.read(4))[0] if ver >= 2 else 0.0
        hb = zlib.decompress(f.read(hlen)) if comp else f.read(hlen)
        sb = zlib.decompress(f.read(slen)) if comp else f.read(slen)
    h = np.frombuffer(hb, dtype="<u2").reshape(n, n).astype(np.float32) * hs + ho
    s = np.frombuffer(sb, dtype=np.uint8).reshape(n, n)
    idx = np.linspace(0, n - 1, size).astype(int)
    H = h[np.ix_(idx, idx)]
    S = s[np.ix_(idx, idx)]
    img = np.zeros((size, size, 3), dtype=np.uint8)
    colors = {
        C.SURF_GRASS: (78, 118, 62), C.SURF_SAND: (196, 170, 122), C.SURF_ROCK: (118, 112, 104),
        C.SURF_DIRT: (144, 120, 88), C.SURF_FOREST: (52, 88, 48), C.SURF_ASPHALT: (56, 58, 62),
        C.SURF_SIDEWALK: (132, 130, 126), C.SURF_SEABED: (20, 56, 96), C.SURF_RIVERBED: (30, 74, 114),
        C.SURF_PARK: (86, 134, 72), C.SURF_PLAZA: (148, 144, 138), C.SURF_RUNWAY: (66, 68, 72),
        C.SURF_SCRUB: (134, 132, 86),
    }
    for code, rgb in colors.items():
        img[S == code] = rgb
    img[H < sea] = (18, 52, 92)
    with open(out_ppm, "wb") as f:
        f.write(f"P6\n{size} {size}\n255\n".encode("ascii"))
        f.write(img.tobytes())
    return True


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--out", required=True, help="Output map directory (e.g. maps/coastal_city)")
    ap.add_argument("--world", default=None, help="Existing world/ dir to render preview from")
    ap.add_argument("--regenerate", action="store_true", help="Invoke citygen.py to regenerate voxel data")
    args = ap.parse_args()

    out = os.path.abspath(args.out)
    os.makedirs(out, exist_ok=True)
    if args.regenerate:
        citygen = os.path.join(HERE, "..", "citygen", "citygen.py")
        subprocess.check_call([sys.executable, citygen, "--out", out])

    meta = build_map_json()
    with open(os.path.join(out, "map.json"), "w") as f:
        json.dump(meta, f, indent=2)

    tbin = os.path.join(out, "terrain.bin")
    if not os.path.exists(tbin) and args.world:
        tbin = os.path.join(os.path.abspath(args.world), "terrain.bin")
    if generate_preview_from_terrain_bin(tbin, os.path.join(out, "preview.ppm")):
        print(f"coastal_city: wrote map.json + preview.ppm in {out}")
    else:
        print(f"coastal_city: wrote map.json in {out} (terrain.bin not found for preview)")


if __name__ == "__main__":
    main()
