#!/usr/bin/env python3
"""Render the 5 smooth animated commercial shots (1080 frames = 45.00s @ 24fps)
from the Jev-adjudicated `promo/jes_1985_commercial.blend` scene.

Run via Blender CLI:
  /Applications/Blender.app/Contents/MacOS/Blender --background \
      promo/jes_1985_commercial.blend --python promo/render_5shots.py
"""
from __future__ import annotations

import math
import os
import sys
import time
from pathlib import Path

import bpy
from mathutils import Vector

ROOT = Path("/Users/alexjokela/projects/joki-entertainment-systems")
TEX_DIR = ROOT / "promo" / "textures"
OUT_ROOT = Path("/tmp/jes_promo_frames")


def ease_in_out(t: float) -> float:
    t = max(0.0, min(1.0, t))
    return t * t * (3.0 - 2.0 * t)


def lerp_vec(a: Vector, b: Vector, t: float) -> Vector:
    return a.lerp(b, t)


def aim_camera(cam_obj, loc: Vector, target: Vector, focal_mm: float | None = None, dof_dist: float | None = None, fstop: float = 8.0) -> None:
    cam_obj.location = loc
    direction = target - loc
    cam_obj.rotation_euler = direction.to_track_quat("-Z", "Y").to_euler()
    if focal_mm is not None:
        cam_obj.data.lens = focal_mm
    if dof_dist is not None:
        cam_obj.data.dof.use_dof = True
        cam_obj.data.dof.focus_object = None
        cam_obj.data.dof.focus_distance = dof_dist
        cam_obj.data.dof.aperture_fstop = fstop
    else:
        cam_obj.data.dof.use_dof = False


def get_crt_image_node():
    crt = bpy.data.objects.get("CRT_Screen")
    if not crt:
        for obj in bpy.data.objects:
            if "crt" in obj.name.lower() and "screen" in obj.name.lower():
                crt = obj
                break
    if not crt or not crt.data.materials:
        raise RuntimeError("Could not locate CRT_Screen object/material")
    mat = crt.data.materials[0]
    bsdf = None
    tex_node = None
    for n in mat.node_tree.nodes:
        if n.type == "TEX_IMAGE":
            tex_node = n
        elif n.type == "BSDF_PRINCIPLED":
            bsdf = n
    if not tex_node:
        raise RuntimeError(f"No TEX_IMAGE node found on {mat.name}")
    return tex_node, bsdf


def load_screens() -> dict[str, bpy.types.Image]:
    names = ["bios", "neon", "spectrum", "dualcpu", "sms", "z80"]
    imgs: dict[str, bpy.types.Image] = {}
    for k in names:
        p = str(TEX_DIR / f"screen_{k}.png")
        img = bpy.data.images.load(p, check_existing=True)
        img.colorspace_settings.name = "sRGB"
        imgs[k] = img
    return imgs


def find_led_materials() -> dict[str, tuple[object, float]]:
    """Find Principled BSDF nodes & baseline emission strength for console/dock LEDs."""
    led_bsdfs: dict[str, tuple[object, float]] = {}
    for obj in bpy.data.objects:
        nl = obj.name.lower()
        if "led" not in nl:
            continue
        if not obj.data or not getattr(obj.data, "materials", None):
            continue
        mat = obj.data.materials[0]
        if not mat or not mat.use_nodes:
            continue
        for n in mat.node_tree.nodes:
            if n.type == "BSDF_PRINCIPLED" and "Emission Strength" in n.inputs:
                key = None
                if "console" in nl and "amber" in nl:
                    key = "console_amber"
                elif "console" in nl and "cyan" in nl:
                    key = "console_cyan"
                elif "console" in nl and "blue" in nl:
                    key = "console_blue"
                elif "nes" in nl and "cart" in nl:
                    key = "nes_cart"
                elif "sms" in nl and "cart" in nl:
                    key = "sms_cart"
                if key and key not in led_bsdfs:
                    base = float(n.inputs["Emission Strength"].default_value)
                    led_bsdfs[key] = (n.inputs["Emission Strength"], max(base, 3.0))
    return led_bsdfs


def set_led_pulse(leds: dict[str, tuple[object, float]], frame_global: int, mode: str) -> None:
    # 116 BPM @ 24 fps -> 12.4138 frames per beat
    phase = 2.0 * math.pi * (frame_global / 12.4138)
    for k, (sock, base) in leds.items():
        if mode == "dualcpu":
            if k == "console_amber":
                sock.default_value = base * (0.65 + 0.55 * (0.5 + 0.5 * math.sin(phase * 2.0)))
            elif k == "console_cyan":
                sock.default_value = base * (0.65 + 0.55 * (0.5 + 0.5 * math.sin(phase * 2.0 + math.pi)))
            elif k == "console_blue":
                sock.default_value = base * (0.85 + 0.15 * math.sin(phase * 0.5))
            else:
                sock.default_value = base
        elif mode == "docks":
            if k == "nes_cart":
                sock.default_value = base * (0.75 + 0.45 * (0.5 + 0.5 * math.sin(phase * 1.5)))
            elif k == "sms_cart":
                sock.default_value = base * (0.75 + 0.45 * (0.5 + 0.5 * math.sin(phase * 1.5 + math.pi * 0.8)))
            else:
                sock.default_value = base * (0.90 + 0.12 * math.sin(phase))
        else:
            sock.default_value = base * (0.88 + 0.16 * math.sin(phase + (1.2 if "cyan" in k else 0.0)))


def get_cam_basis(name: str) -> tuple[Vector, Vector, float]:
    """Return (location, estimated_look_target, focal_mm) of an existing Jev-approved camera."""
    cam = bpy.data.objects.get(name)
    if not cam:
        raise RuntimeError(f"Camera '{name}' not found in scene")
    loc = cam.matrix_world.translation.copy()
    fwd = (cam.matrix_world.to_quaternion() @ Vector((0.0, 0.0, -1.0))).normalized()
    # Intersect view ray with scene center plane or use focus distance / 0.55m default
    dist = cam.data.dof.focus_distance if (cam.data.dof.use_dof and cam.data.dof.focus_distance > 0.08) else 0.72
    tgt = loc + fwd * dist
    return loc, tgt, float(cam.data.lens)


def orbit_offset(base_loc: Vector, target: Vector, yaw_deg: float, elev_delta_m: float = 0.0, dolly_scale: float = 1.0) -> Vector:
    rel = base_loc - target
    rad = math.radians(yaw_deg)
    c, s = math.cos(rad), math.sin(rad)
    rx = rel.x * c - rel.y * s
    ry = rel.x * s + rel.y * c
    out = Vector((rx, ry, rel.z)) * dolly_scale
    out.z += elev_delta_m
    return target + out


def main() -> int:
    scene = bpy.context.scene
    scene.render.resolution_x = 960
    scene.render.resolution_y = 720
    scene.render.resolution_percentage = 100
    scene.render.image_settings.file_format = "PNG"
    scene.render.image_settings.color_mode = "RGB"
    scene.render.image_settings.compression = 15

    # Fast crisp EEVEE settings (48 samples is visually identical after VHS pass & super fast!)
    if hasattr(scene.eevee, "taa_render_samples"):
        scene.eevee.taa_render_samples = 48

    screens = load_screens()
    crt_tex, crt_bsdf = get_crt_image_node()
    base_crt_emit = float(crt_bsdf.inputs["Emission Strength"].default_value) if (crt_bsdf and "Emission Strength" in crt_bsdf.inputs) else 2.0
    leds = find_led_materials()
    print(f"Loaded {len(screens)} real JES screens & {len(leds)} animated LED channels: {list(leds.keys())}")

    # Anchor exact scene reference positions
    console_obj = bpy.data.objects.get("JES_Console_Rig")
    nes_obj = bpy.data.objects.get("JES_NES_Dock_Rig")
    sms_obj = bpy.data.objects.get("JES_SMS_Dock_Rig")
    tv_obj = bpy.data.objects.get("CRT_Screen")

    p_console = console_obj.matrix_world.translation.copy() + Vector((0.0, 0.0, 0.018)) if console_obj else Vector((0.0, -0.075, 0.018))
    p_nes = nes_obj.matrix_world.translation.copy() + Vector((0.0, 0.0, 0.060)) if nes_obj else Vector((-0.245, 0.025, 0.060))
    p_sms = sms_obj.matrix_world.translation.copy() + Vector((0.0, 0.0, 0.045)) if sms_obj else Vector((0.245, 0.025, 0.045))
    p_tv = tv_obj.matrix_world.translation.copy() if tv_obj else Vector((-0.03, 0.19, 0.30))

    # Sample our Jev-approved base cameras
    h_loc, h_tgt, h_lens = get_cam_basis("Cam_Hero_Family")
    c_loc, c_tgt, c_lens = get_cam_basis("Cam_Dual_CPU")
    t_loc, t_tgt, t_lens = get_cam_basis("Cam_CRT_Showcase")
    d_loc, d_tgt, d_lens = get_cam_basis("Cam_Docks_Hero")

    # Use a dedicated animation camera so original Jev cameras stay untouched
    anim_cam_data = bpy.data.cameras.new("AnimCamData")
    anim_cam_data.clip_start = 0.01
    anim_cam_data.clip_end = 50.0
    anim_cam = bpy.data.objects.new("AnimCam", anim_cam_data)
    scene.collection.objects.link(anim_cam)
    scene.camera = anim_cam

    # Parse optional shot filter from CLI (`-- shot1 shot2`)
    only_shots: set[str] = set()
    if "--" in sys.argv:
        idx = sys.argv.index("--")
        only_shots = set(sys.argv[idx + 1 :])

    # Exact frame counts totaling 1080 frames = 45.00s @ 24 fps
    shot_specs = [
        ("shot1", 204, "hero"),
        ("shot2", 216, "dualcpu"),
        ("shot3", 216, "crt"),
        ("shot4", 228, "docks"),
        ("shot5", 216, "packshot"),
    ]

    t_start_all = time.time()
    global_frame = 0
    rendered_count = 0

    for shot_name, n_frames, mode in shot_specs:
        if only_shots and shot_name not in only_shots:
            global_frame += n_frames
            continue

        sdir = OUT_ROOT / shot_name
        sdir.mkdir(parents=True, exist_ok=True)
        t_shot = time.time()
        print(f"\n=== Rendering {shot_name} ({n_frames} frames, {n_frames/24.0:.2f}s) ===", flush=True)

        for i in range(n_frames):
            u = i / max(1, n_frames - 1)
            e = ease_in_out(u)

            if shot_name == "shot1":
                # Smooth crane-down + 15-deg hero reveal orbit settling cleanly on Jev-approved Hero Family!
                p0 = orbit_offset(h_loc, h_tgt, yaw_deg=-13.0, elev_delta_m=+0.075, dolly_scale=1.10)
                p1 = orbit_offset(h_loc, h_tgt, yaw_deg=+3.5, elev_delta_m=0.0, dolly_scale=0.98)
                loc = lerp_vec(p0, p1, e)
                tgt = lerp_vec(h_tgt + Vector((0.0, 0.0, 0.03)), h_tgt, e)
                aim_camera(anim_cam, loc, tgt, focal_mm=h_lens)
                crt_tex.image = screens["bios"] if i < 84 else screens["neon"]

            elif shot_name == "shot2":
                # Intimate macro glide across the twin W65C02S + Z84C00 DIP-40 window & glowing front LEDs!
                p0 = orbit_offset(c_loc, p_console, yaw_deg=-12.0, elev_delta_m=+0.015, dolly_scale=1.04)
                p1 = orbit_offset(c_loc, p_console, yaw_deg=+14.0, elev_delta_m=-0.012, dolly_scale=0.92)
                loc = lerp_vec(p0, p1, e)
                tgt = lerp_vec(p_console + Vector((-0.015, 0.0, 0.002)), p_console + Vector((0.012, -0.006, 0.0)), e)
                aim_camera(anim_cam, loc, tgt, focal_mm=c_lens, dof_dist=(tgt - loc).length, fstop=5.0)
                crt_tex.image = screens["dualcpu"]

            elif shot_name == "shot3":
                # Dramatic push-in toward the glowing curved 1985 CRT cycling real 9-bit 512-color gameplay!
                p0 = orbit_offset(t_loc, t_tgt, yaw_deg=-7.0, elev_delta_m=+0.020, dolly_scale=0.98)
                p1 = orbit_offset(t_loc, t_tgt, yaw_deg=+6.0, elev_delta_m=+0.035, dolly_scale=0.76)
                loc = lerp_vec(p0, p1, e)
                tgt = lerp_vec(t_tgt, p_tv + Vector((0.02, 0.0, 0.01)), e * 0.65)
                aim_camera(anim_cam, loc, tgt, focal_mm=t_lens)
                if i < 54:
                    crt_tex.image = screens["neon"]
                elif i < 108:
                    crt_tex.image = screens["spectrum"]
                elif i < 162:
                    crt_tex.image = screens["z80"]
                else:
                    crt_tex.image = screens["dualcpu"]

            elif shot_name == "shot4":
                # Smooth sweeping commercial arc from NES 72-Pin Dock across JES Console to SMS 50-Pin Master Dock!
                p0 = orbit_offset(d_loc, d_tgt, yaw_deg=-11.0, elev_delta_m=+0.005, dolly_scale=0.95)
                p1 = orbit_offset(d_loc, d_tgt, yaw_deg=+22.0, elev_delta_m=+0.012, dolly_scale=0.98)
                loc = lerp_vec(p0, p1, e)
                t0 = lerp_vec(d_tgt, p_nes, 0.28)
                t1 = lerp_vec(d_tgt, p_sms, 0.25)
                tgt = lerp_vec(t0, t1, e)
                aim_camera(anim_cam, loc, tgt, focal_mm=d_lens)
                crt_tex.image = screens["neon"] if i < 105 else screens["sms"]

            elif shot_name == "shot5":
                # Iconic 1985 Hero Family Packshot Pull-Back (leaving clean top/bottom bands for 1985 end-card!)
                p0 = orbit_offset(h_loc, h_tgt, yaw_deg=+5.0, elev_delta_m=-0.015, dolly_scale=0.90)
                p1 = orbit_offset(h_loc, h_tgt, yaw_deg=0.0, elev_delta_m=+0.028, dolly_scale=1.18)
                loc = lerp_vec(p0, p1, e)
                tgt = lerp_vec(h_tgt, h_tgt + Vector((0.0, 0.0, 0.018)), e)
                aim_camera(anim_cam, loc, tgt, focal_mm=h_lens)
                crt_tex.image = screens["bios"] if i < 84 else screens["neon"]

            # Subtle authentic 60Hz CRT phosphor life + rhythmic dual-CPU LED animation
            if crt_bsdf and "Emission Strength" in crt_bsdf.inputs:
                flicker = 1.0 + 0.03 * math.sin(global_frame * 1.9)
                crt_bsdf.inputs["Emission Strength"].default_value = base_crt_emit * flicker
            set_led_pulse(leds, global_frame, mode)

            out_file = sdir / f"frame_{i:04d}.png"
            scene.render.filepath = str(out_file)
            bpy.ops.render.render(write_still=True)

            global_frame += 1
            rendered_count += 1
            if i == 0 or (i + 1) % 36 == 0 or i == n_frames - 1:
                dt = time.time() - t_shot
                spf = dt / (i + 1)
                print(f"  [{shot_name}] {i+1:3d}/{n_frames} ({spf:.2f}s/f, elapsed {dt:.1f}s)", flush=True)

    total_dt = time.time() - t_start_all
    print(f"\nALL DONE! Rendered {rendered_count} frames in {total_dt:.1f}s ({total_dt/max(1,rendered_count):.2f}s/frame)", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
