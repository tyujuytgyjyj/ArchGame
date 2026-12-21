"""DEV-ONLY Architecture Sandbox Map Generator: dev_maps/architect_lab (v4.0).

Upgrades over v3.0:
- Fixed tight/snagging doorway & stairwell transitions (wider 1.50m-2.00m openings,
  flush stair landings, removed snagging soffit corners, full 2.50m headroom).
- Generates self-contained building_entities.manifest inside the map folder with
  INLINE EMBEDDED VOXEL BOXES + Lua script module bindings for:
    * Smart Electronic Double-Leaf Sliding Glass Entrance Door (smart_door_controller.lua)
      with proximity motion sensor + side wall lock keypad ([E] lock/unlock).
    * Real Hinged Voxel Doors (hinged_door_controller.lua) on apartments, RDC rooms & roof.
    * Openable Translucent Glass Casement Windows (window_controller.lua).
    * Flush Anchored Ceiling Lamps (real LightSource) + Wall Light Switches
      (light_switch_controller.lua) linked by circuit ID.
"""
import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import common as C  # noqa: E402
P = C.P


def make_terrain():
    hm = C.CustomHeightmap(size_m=512.0, spacing=2.0, sea_level=-40.0, default_surf=C.SURF_GRASS)
    hm.h[:] = 0.0
    hm.surf[:] = C.SURF_GRASS
    hm.flatten_rect(-80.0, -80.0, 80.0, 80.0, 0.0, blend=8.0, surf=C.SURF_GRASS)
    return hm


def _make_ground_tile_builder(tx0, tz0, tx1, tz1):
    """4-layer destructible Teardown-style ground tile covering world [tx0..tx1] x [tz0..tz1]."""
    def _build(bb, sx, sz, by):
        dirt = P.get("dirt_0", P.get("brick_brown_0", P["concrete_dark_0"]))
        gravel = P.get("roof_gravel_0", P["concrete_mid_0"])
        base_conc = P["concrete_dark_0"]
        asphalt = P.get("asphalt", P["concrete_dark_0"])
        stripe_w = P.get("asphalt_marking_white", P["marking_white"])
        sidewalk = P["concrete_light_1"]
        curb = P["concrete_light_2"]
        plaza = P["concrete_light_0"]
        hedge = P.get("grass_hedge_0", P["concrete_mid_0"])

        bb.box(0, 0, 0, sx, max(1, by - 5), sz, dirt)
        bb.box(0, max(1, by - 5), 0, sx, max(2, by - 2), sz, gravel)
        bb.box(0, max(2, by - 2), 0, sx, by - 1, sz, base_conc)
        bb.box(0, by - 1, 0, sx, by, sz, plaza)

        def paint_world_rect(wx0, wz0, wx1, wz1, pal, dy=1, y_off=0):
            cx0 = max(wx0, tx0)
            cz0 = max(wz0, tz0)
            cx1 = min(wx1, tx1)
            cz1 = min(wz1, tz1)
            if cx1 <= cx0 or cz1 <= cz0:
                return
            vx0 = int(round((cx0 - tx0) / 0.25))
            vz0 = int(round((cz0 - tz0) / 0.25))
            vx1 = int(round((cx1 - tx0) / 0.25))
            vz1 = int(round((cz1 - tz0) / 0.25))
            if vx1 > vx0 and vz1 > vz0:
                bb.box(vx0, by - 1 + y_off, vz0, vx1, by - 1 + y_off + dy, vz1, pal)

        paint_world_rect(-34.0, -60.0, -18.0, 60.0, asphalt)
        paint_world_rect(-60.0, 28.0, 60.0, 42.0, asphalt)
        for z in range(-56, 56, 8):
            if 26 <= z <= 44:
                continue
            paint_world_rect(-26.25, z, -25.75, z + 4.0, stripe_w)
        for x in range(-56, 56, 8):
            if -36 <= x <= -16:
                continue
            paint_world_rect(x, 34.75, x + 4.0, 35.25, stripe_w)

        paint_world_rect(-18.0, -60.0, -13.0, 28.0, sidewalk)
        paint_world_rect(-18.0, -60.0, -17.5, 28.0, curb)
        paint_world_rect(-39.0, -60.0, -34.0, 28.0, sidewalk)
        paint_world_rect(-34.5, -60.0, -34.0, 28.0, curb)
        paint_world_rect(-18.0, 23.0, 60.0, 28.0, sidewalk)
        paint_world_rect(-18.0, 27.5, 60.0, 28.0, curb)
        paint_world_rect(-13.0, -20.0, 22.0, 20.0, P["concrete_light_2"])

        for pz0, pz1 in [(-16.0, -9.0), (9.0, 16.0)]:
            paint_world_rect(-16.5, pz0, -13.5, pz1, curb, dy=2, y_off=0)
            paint_world_rect(-16.0, pz0 + 0.5, -14.0, pz1 - 0.5, dirt, dy=2, y_off=0)
            paint_world_rect(-15.75, pz0 + 0.75, -14.25, pz1 - 0.75, hedge, dy=2, y_off=1)

        return by

    return _build


def _build_oran_yugoslav_r9(bb, sx, sz, by):
    """Authentic Oran Yugoslav-era R+9 point-block tower (19m x 19m @ 0.25m design vox)
    with widened snag-free doorways, flush stair landings, and real translucent glass."""
    p_frame = P["concrete_mid_1"]
    p_frame_dark = P["concrete_dark_0"]
    p_panel = P["plaster_cream_1"]
    p_panel_alt = P["stucco_ext_sand_0"]
    p_slab = P["concrete_mid_0"]
    p_int_wall = P["plaster_white_0"]
    p_floor_tile = P["concrete_light_1"]
    p_apt_floor = P["up_beige"]
    p_balc_rail = P["steel_dark_0"]
    p_mullion = P["steel_dark_1"]
    p_sill = P["concrete_light_2"]
    p_glass = P["glass_clear"]
    p_glass_lobby = P["glass_teal"]
    p_roof = P["roof_gravel_0"]
    p_door_trim = P["steel_dark_0"]

    wx0, wx1 = 2, 74
    wz0, wz1 = 2, 74
    floors = 10
    fh = 12

    el_x0, el_x1 = 30, 46
    el_z0, el_z1 = 31, 45
    st_x0, st_x1 = 46, 74
    st_z0, st_z1 = 28, 48

    def clear_opening(x0, y0, z0, x1, y1, z1):
        bb.box(x0, y0, z0, x1, y1, z1, 0)

    def framed_glass_window_z(x0, x1, z_wall, y0, y1, glass_pal=p_glass):
        bb.box(x0, y0, z_wall, x1, y1, z_wall + 1, p_balc_rail)
        bb.box(x0, y0 - 1, z_wall, x1, y0, z_wall + 1, p_sill)
        bb.box(x0 + 1, y0 + 1, z_wall, x1 - 1, y1 - 1, z_wall + 1, glass_pal)
        if x1 - x0 >= 7:
            mx = (x0 + x1) // 2
            bb.box(mx, y0 + 1, z_wall, mx + 1, y1 - 1, z_wall + 1, p_mullion)

    def framed_glass_window_x(x_wall, z0, z1, y0, y1, glass_pal=p_glass):
        bb.box(x_wall, y0, z0, x_wall + 1, y1, z1, p_balc_rail)
        bb.box(x_wall, y0 - 1, z0, x_wall + 1, y0, z1, p_sill)
        bb.box(x_wall, y0 + 1, z0 + 1, x_wall + 1, y1 - 1, z1 - 1, glass_pal)
        if z1 - z0 >= 7:
            mz = (z0 + z1) // 2
            bb.box(x_wall, y0 + 1, mz, x_wall + 1, y1 - 1, mz + 1, p_mullion)

    # Plinth anchored flush onto voxel plaza
    bb.box(wx0 - 1, by, wz0 - 1, wx1 + 1, by + 1, wz1 + 1, p_frame_dark)

    for f in range(floors):
        y0 = by + f * fh
        y1 = y0 + fh
        panel_pal = p_panel if (f % 2 == 0) else p_panel_alt
        ext_wall_pal = p_frame_dark if f == 0 else panel_pal

        # Floor slab
        bb.box(wx0, y0, wz0, wx1, y0 + 1, wz1, p_slab)
        bb.box(wx0 + 1, y0, wz0 + 1, wx1 - 1, y0 + 1, wz1 - 1, p_apt_floor if f >= 1 else p_floor_tile)
        bb.box(wx0, y0, wz0, wx1, y0 + 1, wz0 + 1, p_frame)
        bb.box(wx0, y0, wz1 - 1, wx1, y0 + 1, wz1, p_frame)
        bb.box(wx0, y0, wz0, wx0 + 1, y0 + 1, wz1, p_frame)
        bb.box(wx1 - 1, y0, wz0, wx1, y0 + 1, wz1, p_frame)

        # Perimeter walls
        bb.box(wx0, y0 + 1, wz0, wx1, y1, wz0 + 1, ext_wall_pal)
        bb.box(wx0, y0 + 1, wz1 - 1, wx1, y1, wz1, ext_wall_pal)
        bb.box(wx0, y0 + 1, wz0, wx0 + 1, y1, wz1, ext_wall_pal)
        bb.box(wx1 - 1, y0 + 1, wz0, wx1, y1, wz1, ext_wall_pal)

        # Exposed precast IMS columns
        for cx_col in [wx0, 20, 32, 44, 56, wx1 - 1]:
            bb.box(cx_col, y0 + 1, wz0, cx_col + 1, y1, wz0 + 1, p_frame)
            bb.box(cx_col, y0 + 1, wz1 - 1, cx_col + 1, y1, wz1, p_frame)
        for cz_col in [wz0, 23, 30, 46, 53, wz1 - 1]:
            bb.box(wx0, y0 + 1, cz_col, wx0 + 1, y1, cz_col + 1, p_frame)
            bb.box(wx1 - 1, y0 + 1, cz_col, wx1, y1, cz_col + 1, p_frame)

        # Central Elevator Shaft (interior 31..45 x 32..44 = 3.50m x 3.00m)
        bb.box(el_x0, y0 + 1, el_z0, el_x1, y1, el_z0 + 1, p_slab)
        bb.box(el_x0, y0 + 1, el_z1 - 1, el_x1, y1, el_z1, p_slab)
        bb.box(el_x0, y0 + 1, el_z0, el_x0 + 1, y1, el_z1, p_slab)
        bb.box(el_x1 - 1, y0 + 1, el_z0, el_x1, y1, el_z1, p_slab)
        clear_opening(el_x0 + 1, y0, el_z0 + 1, el_x1 - 1, y1, el_z1 - 1)
        bb.box(el_x0, y0 + 1, 34, el_x0 + 1, y0 + 10, 42, p_door_trim)
        clear_opening(el_x0, y0 + 1, 35, el_x0 + 1, y0 + 9, 41)

        # Daylight Stairwell — wide snag-free dog-leg double flight
        bb.box(st_x0, y0 + 1, st_z0, st_x1, y1, st_z0 + 1, p_slab)
        bb.box(st_x0, y0 + 1, st_z1 - 1, st_x1, y1, st_z1, p_slab)
        clear_opening(st_x0 + 1, y0, st_z0 + 1, st_x1 - 1, y1, st_z1 - 1)
        # Flush west landing connecting directly to BOTH North & South corridors
        bb.box(st_x0 + 1, y0, st_z0 + 1, 53, y0 + 1, st_z1 - 1, p_floor_tile)
        # Widened 7-vox (1.75m) x 10-vox (2.50m) corridor connections (zero snagging!)
        clear_opening(47, y0 + 1, st_z0, 54, y0 + 11, st_z0 + 1)
        clear_opening(47, y0 + 1, st_z1 - 1, 54, y0 + 11, st_z1)
        # Signature tall east vertical translucent glass stairwell window
        framed_glass_window_x(wx1 - 1, st_z0 + 3, st_z1 - 3, y0 + 2, y1 - 1, glass_pal=p_glass)

        mid_y = y0 + 6
        # Flush wide mid-landing right beside the daylight glass wall
        bb.box(65, mid_y, st_z0 + 1, 73, mid_y + 1, st_z1 - 1, p_floor_tile)
        # Flight 1 (z: 29..36 = 1.75m wide): smooth steps with clean flat treads (no snagging lip!)
        for s in range(6):
            sx_step = 53 + s * 2
            sy_top = y0 + 1 + s + 1
            bb.box(sx_step, sy_top - 1, 29, sx_step + 2, sy_top, 36, p_frame)
        # Low smooth divider handrail between flights
        bb.box(53, y0 + 1, 37, 65, y0 + 4, 38, p_balc_rail)
        bb.box(53, mid_y + 1, 37, 65, mid_y + 4, 38, p_balc_rail)
        # Flight 2 (z: 39..47 = 2.00m wide): climbs -X straight onto upper landing y0+12
        for s in range(6):
            sx_step = 63 - s * 2
            sy_top = mid_y + 1 + s + 1
            bb.box(sx_step, sy_top - 1, 39, sx_step + 2, sy_top, 47, p_frame)

        # Wide clear corridors & elevator lobby
        bb.box(20, y0, 23, 54, y0 + 1, 31, p_floor_tile)
        bb.box(20, y0, 45, 54, y0 + 1, 53, p_floor_tile)
        bb.box(20, y0, 23, 30, y0 + 1, 53, p_floor_tile)

        if f == 0:
            # ── RDC: Main West Entrance with cantilevered canopy (door leaf supplied by manifest!) ──
            bb.box(0, y0 + 9, 29, wx0 + 1, y0 + 11, 47, p_balc_rail)
            framed_glass_window_x(wx0, 24, 34, y0 + 1, y0 + 9, glass_pal=p_glass_lobby)
            framed_glass_window_x(wx0, 42, 52, y0 + 1, y0 + 9, glass_pal=p_glass_lobby)
            bb.box(wx0, y0 + 1, 33, wx0 + 1, y0 + 10, 43, p_door_trim)
            clear_opening(wx0, y0 + 1, 34, wx0 + 1, y0 + 9, 42)  # 2.00m x 2.00m smart sliding door slot!

            # Side RDC technical / caretaker rooms with widened 1.50m doorways
            for z_part in [22, 53]:
                bb.box(wx0 + 1, y0 + 1, z_part, 30, y1, z_part + 1, p_int_wall)
                bb.box(44, y0 + 1, z_part, wx1 - 1, y1, z_part + 1, p_int_wall)
                clear_opening(22, y0 + 1, z_part, 28, y0 + 9, z_part + 1)
                clear_opening(46, y0 + 1, z_part, 52, y0 + 9, z_part + 1)

            for wx_pos in [8, 52]:
                framed_glass_window_z(wx_pos, wx_pos + 12, wz0, y0 + 3, y0 + 9, glass_pal=p_glass_lobby)
                framed_glass_window_z(wx_pos, wx_pos + 12, wz1 - 1, y0 + 3, y0 + 9, glass_pal=p_glass_lobby)
            framed_glass_window_x(wx0, 6, 18, y0 + 3, y0 + 9, glass_pal=p_glass_lobby)
            framed_glass_window_x(wx0, 58, 70, y0 + 3, y0 + 9, glass_pal=p_glass_lobby)
        else:
            # ── R+1..R+9: 4 Corner Apartments with widened 1.50m snag-free doorways ──
            bb.box(wx0 + 1, y0 + 1, 22, 30, y1, 23, p_int_wall)
            bb.box(44, y0 + 1, 22, wx1 - 1, y1, 23, p_int_wall)
            bb.box(wx0 + 1, y0 + 1, 53, 30, y1, 54, p_int_wall)
            bb.box(44, y0 + 1, 53, wx1 - 1, y1, 54, p_int_wall)

            bb.box(19, y0 + 1, 23, 20, y1, 53, p_int_wall)
            bb.box(30, y0 + 1, wz0 + 1, 31, y1, 23, p_int_wall)
            bb.box(44, y0 + 1, wz0 + 1, 45, y1, 23, p_int_wall)
            bb.box(30, y0 + 1, 53, 31, y1, wz1 - 1, p_int_wall)
            bb.box(44, y0 + 1, 53, 45, y1, wz1 - 1, p_int_wall)

            # Widened 6-vox (1.50m) apartment entry doorways — hinged doors embedded in manifest!
            for (dx0, dz) in [(22, 22), (46, 22), (22, 53), (46, 53)]:
                bb.box(dx0 - 1, y0 + 1, dz, dx0 + 7, y0 + 10, dz + 1, p_door_trim)
                clear_opening(dx0, y0 + 1, dz, dx0 + 6, y0 + 9, dz + 1)

            # Interior room partitions with wide 1.50m open passages
            for (rx, rz0, rz1, dz_open) in [
                (15, wz0 + 1, 22, 11),
                (58, wz0 + 1, 22, 11),
                (15, 54, wz1 - 1, 59),
                (58, 54, wz1 - 1, 59),
            ]:
                bb.box(rx, y0 + 1, rz0, rx + 1, y1, rz1, p_int_wall)
                clear_opening(rx, y0 + 1, dz_open, rx + 1, y0 + 9, dz_open + 6)

            # Recessed Yugoslav Loggia Balconies (west corner apartments)
            for (bz0, bz1) in [(6, 18), (58, 70)]:
                clear_opening(wx0, y0 + 1, bz0, wx0 + 4, y1, bz1)
                bb.box(wx0 + 4, y0 + 1, bz0, wx0 + 5, y1, bz1, panel_pal)
                framed_glass_window_x(wx0 + 4, bz0 + 1, bz0 + 7, y0 + 3, y0 + 9)
                clear_opening(wx0 + 4, y0 + 1, bz0 + 7, wx0 + 5, y0 + 9, bz1 - 1)
                bb.box(wx0, y0 + 1, bz0, wx0 + 1, y0 + 4, bz1, p_frame)
                bb.box(wx0, y0 + 4, bz0, wx0 + 1, y0 + 5, bz1, p_balc_rail)

            # Leave ground/first floor south window bays openable via manifest; static glass elsewhere
            for wx_pos in [7, 21, 47, 61]:
                if f == 1 and wx_pos in (7, 61):
                    # Clear window opening for interactive Lua casement window!
                    bb.box(wx_pos, y0 + 2, wz0, wx_pos + 9, y0 + 3, wz0 + 1, p_sill)
                    clear_opening(wx_pos + 1, y0 + 3, wz0, wx_pos + 8, y0 + 9, wz0 + 1)
                    bb.box(wx_pos, y0 + 2, wz1 - 1, wx_pos + 9, y0 + 3, wz1, p_sill)
                    clear_opening(wx_pos + 1, y0 + 3, wz1 - 1, wx_pos + 8, y0 + 9, wz1)
                else:
                    framed_glass_window_z(wx_pos, wx_pos + 9, wz0, y0 + 3, y0 + 9)
                    framed_glass_window_z(wx_pos, wx_pos + 9, wz1 - 1, y0 + 3, y0 + 9)
            for wz_pos in [7, 59]:
                framed_glass_window_x(wx1 - 1, wz_pos, wz_pos + 9, y0 + 3, y0 + 9)

    # ── ROOFTOP ──
    ry = by + floors * fh
    bb.box(wx0, ry, wz0, wx1, ry + 1, wz1, p_slab)
    bb.box(wx0 + 1, ry, wz0 + 1, wx1 - 1, ry + 1, wz1 - 1, p_roof)
    clear_opening(st_x0 + 1, ry, st_z0 + 1, st_x1 - 1, ry + 1, st_z1 - 1)
    bb.box(el_x0 + 1, ry, el_z0 + 1, el_x1 - 1, ry + 1, el_z1 - 1, p_slab)

    for (px0, pz0, px1, pz1) in [
        (wx0, wz0, wx1, wz0 + 1),
        (wx0, wz1 - 1, wx1, wz1),
        (wx0, wz0, wx0 + 1, wz1),
        (wx1 - 1, wz0, wx1, wz1),
    ]:
        bb.box(px0, ry + 1, pz0, px1, ry + 4, pz1, p_frame)
        bb.box(px0, ry + 4, pz0, px1, ry + 5, pz1, p_sill)

    my_top = ry + 10
    bb.box(el_x0, ry + 1, el_z0 - 3, st_x1 - 12, my_top, el_z1 + 3, p_frame)
    bb.box(el_x0 + 1, ry + 1, el_z0 - 2, st_x1 - 13, my_top - 1, el_z1 + 2, 0)
    bb.box(el_x0 - 1, my_top, el_z0 - 4, st_x1 - 11, my_top + 1, el_z1 + 4, p_slab)
    bb.box(46, ry + 1, st_z0, 54, ry + 9, st_z0 + 1, p_door_trim)
    clear_opening(47, ry + 1, st_z0, 53, ry + 8, st_z0 + 1)
    bb.box(el_x0, ry + 5, 34, el_x0 + 1, ry + 8, 42, p_balc_rail)
    bb.box(12, ry + 1, 12, 22, ry + 7, 22, p_frame)
    bb.box(13, ry + 7, 13, 21, ry + 8, 21, p_sill)
    bb.box(38, my_top + 1, 38, 39, my_top + 10, 39, p_mullion)
    return my_top + 10


def _write_building_entities_manifest(out_dir):
    """Writes self-contained building_entities.manifest with INLINE embedded voxel boxes
    and Lua script bindings aligned 1:1 to the Oran Yugoslav R+9 tower world coordinates."""
    # Tower world box: x in [-11.5 .. 7.5], z in [-9.5 .. 9.5], base_y = 0.0
    # So local design voxel (vx, vy, vz) maps to world:
    #   wx = -11.5 + vx * 0.25
    #   wy =   0.0 + vy * 0.25
    #   wz =  -9.5 + vz * 0.25
    def v2w(vx, vy, vz):
        return (-11.5 + vx * 0.25, vy * 0.25, -9.5 + vz * 0.25)

    lines = [
        "# ArchGame DEV Building Interactive Entities Manifest",
        "# Embeds voxel geometry boxes directly inside the building package + Lua script bindings.",
        "# format: entity <id> <type> <script> <px> <py> <pz> <ax> <ay> <az> <nx> <ny> <nz> <w> <h> <d> <circuit> <sensor_r>",
        "# format: box <dx> <dy> <dz> <hx> <hy> <hz> <argb_hex> <flags>",
        "",
    ]
    eid = 1

    # 1) Smart Electronic Double-Leaf Sliding Glass Entrance Door (Main West Entrance -X)
    px, py, pz = v2w(2.5, 5.0, 38.0)
    lines.append(f"entity {eid} smart_door smart_door_controller {px:.3f} {py:.3f} {pz:.3f} 0 0 1 -1 0 0 2.00 2.00 0.10 entrance_smart 3.6")
    # Embedded luxury aluminum + translucent glass leaf boxes (per leaf: 1.0m wide x 2.0m tall)
    lines.append("box 0.000 0.000 0.000 0.450 0.940 0.025 68E0C880 0")   # real translucent glass pane
    lines.append("box -0.470 0.000 0.000 0.030 1.000 0.045 FF2C2623 0") # left anodized stile
    lines.append("box 0.470 0.000 0.000 0.030 1.000 0.045 FF2C2623 0")  # right anodized stile
    lines.append("box 0.000 0.970 0.000 0.500 0.030 0.045 FF2C2623 0")  # top rail
    lines.append("box 0.000 -0.940 0.000 0.500 0.060 0.045 FF3A332E 0") # brushed kick rail
    lines.append("box 0.000 0.020 0.000 0.460 0.020 0.040 FFA0948A 0")  # center safety bar
    eid += 1

    # Side Lock Keypad Switch beside Smart Entrance Door
    kx, ky, kz = v2w(1.9, 5.4, 33.2)
    lines.append(f"entity {eid} smart_keypad smart_door_controller {kx:.3f} {ky:.3f} {kz:.3f} 0 0 1 -1 0 0 0.18 0.28 0.06 entrance_smart 0.0")
    lines.append("box 0.000 0.000 0.000 0.075 0.115 0.025 FF352E2A 0")   # keypad housing
    lines.append("box 0.000 0.065 0.026 0.040 0.015 0.010 FF55EE33 1")   # LED status bar (green/red)
    lines.append("box 0.000 -0.025 0.026 0.048 0.055 0.008 FFACA29A 0")  # metallic button pad
    eid += 1

    # Helper to append a detailed embedded hinged voxel door
    def add_hinged_door(vx, vy, vz, ax, ay, az, nx, ny, nz, w=1.50, h=2.00):
        nonlocal eid
        dx, dy, dz = v2w(vx, vy, vz)
        lines.append(f"entity {eid} hinged_door hinged_door_controller {dx:.3f} {dy:.3f} {dz:.3f} {ax} {ay} {az} {nx} {ny} {nz} {w:.2f} {h:.2f} 0.09 none 0.0")
        hw = 0.5 * w
        hh = 0.5 * h
        # Embedded wood leaf + dark steel perimeter + vision glass + brass lever handle
        lines.append(f"box 0.000 0.000 0.000 {hw-0.04:.3f} {hh-0.04:.3f} 0.032 FF2D496B 0")
        lines.append(f"box {-hw+0.025:.3f} 0.000 0.000 0.025 {hh:.3f} 0.042 FF352E2A 0")
        lines.append(f"box {hw-0.025:.3f} 0.000 0.000 0.025 {hh:.3f} 0.042 FF352E2A 0")
        lines.append(f"box 0.000 {hh-0.025:.3f} 0.000 {hw:.3f} 0.025 0.042 FF352E2A 0")
        lines.append(f"box 0.000 {-hh+0.10:.3f} 0.000 {hw-0.02:.3f} 0.10 0.045 FFA0968E 0")  # kickplate
        lines.append(f"box 0.000 {hh*0.38:.3f} 0.000 {hw*0.52:.3f} {hh*0.26:.3f} 0.044 68E0C880 0")  # glass pane
        lines.append(f"box {hw-0.14:.3f} -0.050 0.052 0.065 0.022 0.018 FF42A8D8 0")       # brass lever front
        lines.append(f"box {hw-0.14:.3f} -0.050 -0.052 0.065 0.022 0.018 FF42A8D8 0")      # brass lever back
        eid += 1

    # Helper to append an anchored ceiling lamp (never falls!) + wall light switch
    def add_lamp(vx, vy, vz, circuit, w=1.40, d=0.45):
        nonlocal eid
        lx, ly, lz = v2w(vx, vy, vz)
        lines.append(f"entity {eid} ceiling_lamp light_switch_controller {lx:.3f} {ly:.3f} {lz:.3f} 1 0 0 0 0 1 {w:.2f} 0.12 {d:.2f} {circuit} 0.0")
        lines.append(f"box 0.000 0.000 0.000 {0.5*w:.3f} 0.030 {0.5*d:.3f} FF36302C 0")          # steel mount
        lines.append(f"box 0.000 -0.045 0.000 {0.46*w:.3f} 0.022 {0.40*d:.3f} FFB0E4FF 1")       # glowing diffuser
        eid += 1

    def add_switch(vx, vy, vz, ax, ay, az, nx, ny, nz, circuit):
        nonlocal eid
        sx_w, sy_w, sz_w = v2w(vx, vy, vz)
        lines.append(f"entity {eid} light_switch light_switch_controller {sx_w:.3f} {sy_w:.3f} {sz_w:.3f} {ax} {ay} {az} {nx} {ny} {nz} 0.14 0.22 0.05 {circuit} 0.0")
        lines.append("box 0.000 0.000 0.000 0.065 0.095 0.018 FFE2E8EA 0")   # switch plate
        lines.append("box 0.000 0.010 0.022 0.024 0.042 0.012 FFC8CED0 0")   # rocker button
        lines.append("box 0.000 0.068 0.020 0.022 0.010 0.006 FF55EE33 1")   # tiny LED indicator
        eid += 1

    # Entrance Canopy Lamp (circuit: floor_0)
    add_lamp(1.2, 9.0, 38.0, "floor_0", w=0.90, d=2.80)

    # All 10 floors: hinged doors + anchored ceiling lamps + realistic wall switches
    for f in range(10):
        vy0 = f * 12
        circuit = f"floor_{f}"
        # Lobby ceiling lamp anchored flush at top of floor slab (vy0 + 11.9)
        add_lamp(25.0, vy0 + 11.9, 38.0, circuit, w=1.40, d=0.48)
        # Stairwell mid-landing lamp
        add_lamp(68.5, vy0 + 11.8, 38.0, circuit, w=0.45, d=1.20)
        # Wall light switch right beside lobby corridor entrance
        add_switch(20.1, vy0 + 5.2, 33.8, 0, 0, 1, 1, 0, 0, circuit)

        if f == 0:
            # Ground-floor room hinged doors
            add_hinged_door(25.0, vy0 + 5.0, 22.5, 1, 0, 0, 0, 0, 1, w=1.50, h=2.00)
            add_hinged_door(49.0, vy0 + 5.0, 22.5, 1, 0, 0, 0, 0, 1, w=1.50, h=2.00)
            add_hinged_door(25.0, vy0 + 5.0, 53.5, 1, 0, 0, 0, 0, -1, w=1.50, h=2.00)
            add_hinged_door(49.0, vy0 + 5.0, 53.5, 1, 0, 0, 0, 0, -1, w=1.50, h=2.00)
        else:
            # 4 apartment entry doors per floor (real moving hinged voxel doors!)
            add_hinged_door(25.0, vy0 + 5.0, 22.5, 1, 0, 0, 0, 0, 1, w=1.50, h=2.00)
            add_hinged_door(49.0, vy0 + 5.0, 22.5, 1, 0, 0, 0, 0, 1, w=1.50, h=2.00)
            add_hinged_door(25.0, vy0 + 5.0, 53.5, 1, 0, 0, 0, 0, -1, w=1.50, h=2.00)
            add_hinged_door(49.0, vy0 + 5.0, 53.5, 1, 0, 0, 0, 0, -1, w=1.50, h=2.00)

    # Rooftop bulkhead hinged door
    add_hinged_door(50.0, 120 + 4.6, 28.5, 1, 0, 0, 0, 0, -1, w=1.50, h=1.80)

    # Openable translucent glass casement windows (R+1 north & south bays)
    for (wx_v, wz_v, nz_dir) in [(11.5, 2.5, -1), (65.5, 2.5, -1), (11.5, 73.5, 1), (65.5, 73.5, 1)]:
        wx_w, wy_w, wz_w = v2w(wx_v, 18.0, wz_v)
        lines.append(f"entity {eid} window window_controller {wx_w:.3f} {wy_w:.3f} {wz_w:.3f} 1 0 0 0 0 {nz_dir} 1.75 1.50 0.08 none 0.0")
        lines.append("box 0.000 0.000 0.000 0.820 0.680 0.022 64E0C880 0")    # real translucent glass
        lines.append("box -0.845 0.000 0.000 0.030 0.750 0.042 FF352E2A 0")  # outer stile
        lines.append("box 0.845 0.000 0.000 0.030 0.750 0.042 FF352E2A 0")
        lines.append("box 0.000 0.720 0.000 0.875 0.030 0.042 FF352E2A 0")
        lines.append("box 0.000 -0.720 0.000 0.875 0.030 0.042 FF352E2A 0")
        lines.append("box 0.000 0.000 0.000 0.025 0.700 0.038 FF473F3A 0")   # center mullion
        eid += 1

    out_path = os.path.join(out_dir, "building_entities.manifest")
    with open(out_path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    print(f"wrote {out_path}: {eid - 1} embedded interactive entities")


def generate(out_dir, seed=8888):
    os.makedirs(out_dir, exist_ok=True)
    log = lambda m: print(m, flush=True)
    hm = make_terrain()
    lay = C.MapLayout()

    tile_sz = 30.0
    for gx in range(4):
        for gz in range(4):
            tx0 = -60.0 + gx * tile_sz
            tz0 = -60.0 + gz * tile_sz
            tx1 = tx0 + tile_sz
            tz1 = tz0 + tile_sz
            C.make_building(
                lay, hm, "icbm_pad", tx0, tz0, tx1, tz1,
                _make_ground_tile_builder(tx0, tz0, tx1, tz1),
                zone=1, front="-x", floors=1, seed=seed + gx * 10 + gz,
                found_depth=2.0, lod_pal=P["concrete_light_0"], glass_pct=0
            )

    C.make_building(
        lay, hm, "apartment", -11.5, -9.5, 7.5, 9.5,
        _build_oran_yugoslav_r9,
        zone=1, front="-x", floors=10, seed=seed + 100,
        found_depth=0.5, lod_pal=P["plaster_cream_1"], glass_pct=22
    )

    templates, _names = C.PR.build_templates(seed)
    lay.add_poi("spawn_player", -26.0, 1.5, 0.0, 90.0)
    lay.add_poi("main_entrance", -11.5, 1.5, 0.0, 90.0)

    map_meta = {
        "schema_version": 1,
        "id": "architect_lab",
        "display_name": "DEV Architect Lab — Oran Yugoslav R+9 (Interactive)",
        "description": "DEV-ONLY Oran ZHUN Yugoslav-era R+9 tower with embedded voxel smart sliding entrance door, 41 hinged doors, openable windows, anchored ceiling lamps & wall switches driven by Lua scripts on a 120m x 120m 4-layer voxel ground.",
        "dev_only": True,
        "hidden": False,
        "size_meters": 512,
        "difficulty": "Laboratory",
        "generator": "mapgen_architect_lab 4.0",
        "seed": seed,
        "spawn_pos": [-26.0, 1.5, 0.0],
        "spawn_heading": 90.0,
        "time_of_day": 14.0,
        "weather": "clear",
        "sea_level": -40.0,
        "has_water": False,
        "desert_sand": False,
        "ambient_audio": "city",
        "preview_image": "preview.ppm",
        "lua_script": "scripts/architect_lab.lua",
        "allowed_tools": [
            "explosives", "rocket", "rifle", "wrecking_ball",
            "car_launcher", "hammer", "hose", "extinguisher",
        ],
        "allowed_vehicles": ["humvee", "yukon", "savana"],
    }

    C.write_map_world(out_dir, map_meta, hm, lay, templates, "mapgen_architect_lab 4.0", seed, log=log)
    _write_building_entities_manifest(out_dir)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default="dev_maps/architect_lab")
    ap.add_argument("--seed", type=int, default=8888)
    args = ap.parse_args()
    generate(os.path.abspath(args.out), seed=args.seed)


if __name__ == "__main__":
    main()
