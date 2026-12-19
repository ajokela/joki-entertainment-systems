#!/usr/bin/env python3
"""
Build the JES Phase 0 Rev 0.5 Console Animated Isometric Exploded Assembly
in Blender 5.2 (Cycles Metal GPU).

Includes every real mechanical & electronic part in exact millimeter alignment:
  - 4x Rubber Feet (bottom pockets)
  - 4x McMaster-Carr 92095A183 M3x12mm Stainless Button-Head Screws (from user .STEP!)
  - Stepped Charcoal Lower Plinth (with standoffs, anti-flex rib, bottom vents)
  - Full-Color KiCad Rev 0.5 4-Layer PCB + DIP-40 Turned-Pin Sockets
  - Separate W65C02S (U1A) & Z84C00 (U1B) DIP-40 CPUs
  - 3x 90-deg 45°-TIR Optical Light Tunnels (Amber 65C02, Cyan Z80, Blue BT) + Spine
  - Clear 1.2mm Cast Acrylic Showcase Window
  - Stepped 1985 Warm Retro-Gray Upper Deck
  - Snap-In Crimson Racing Stripes (Front Bar + Top Pinstripe)
  - Subtle Mechanical Axis Guide Lines fading in during explosion

Usage:
  /Applications/Blender.app/Contents/MacOS/Blender --background \
      --python renders/exploded_assembly/build_exploded_scene.py -- --preview
"""

import argparse
import math
import os
import sys
import bpy
import mathutils

# Parse args after "--"
argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
ap = argparse.ArgumentParser()
ap.add_argument("--preview", action="store_true", help="Render 4 keyframe stills for inspection")
ap.add_argument("--render", action="store_true", help="Render full 360-frame animation")
ap.add_argument("--samples", type=int, default=48)
ap.add_argument("--res", default="1920x1080")
args = ap.parse_args(argv)

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
WORK_DIR = os.path.join(ROOT, "renders", "exploded_assembly")
ASSETS = os.path.join(WORK_DIR, "assets")
PREVIEWS = os.path.join(WORK_DIR, "previews")
FRAMES_DIR = os.path.join(WORK_DIR, "frames")
BLEND_PATH = os.path.join(WORK_DIR, "jes_console_exploded.blend")

# Exact dimensions matching enclosures/jes_console_case.scad (converted to meters!)
MM = 0.001
PCB_W = 136.0 * MM
PCB_H = 86.0 * MM
PCB_T = 1.6 * MM
CLR = 0.45 * MM
WALL = 2.6 * MM
FLOOR_T = 2.4 * MM
STANDOFF_H = 5.2 * MM
DECK_OVERHANG = 2.4 * MM
PLINTH_W = PCB_W + 2 * (WALL + CLR)         # 142.1 mm
PLINTH_H = PCB_H + 2 * (WALL + CLR)         # 92.1 mm
DECK_W = PLINTH_W + 2 * DECK_OVERHANG       # 146.9 mm
DECK_H = PLINTH_H + 2 * DECK_OVERHANG       # 96.9 mm
TOTAL_H = 28.5 * MM

# Assembly origin offsets inside jes_console_case.scad coordinates
OX = DECK_OVERHANG + WALL + CLR             # 5.45 mm
OY = DECK_OVERHANG + WALL + CLR             # 5.45 mm
OZ = FLOOR_T + STANDOFF_H                   # 7.60 mm (PCB bottom sits here!)

# Center of the assembled console in OpenSCAD coordinates -> shifted to world (0,0,0)!
CX = DECK_W * 0.5                           # 73.45 mm
CY = DECK_H * 0.5                           # 48.45 mm

M3_HOLES_MM = [
    (4.5,   81.5),  # H1 rear-left
    (132.2, 74.5),  # H2 rear-right
    (4.5,   4.5),   # H3 front-left
    (132.2, 4.5),   # H4 front-right
]

LED_POS_MM = [
    ("Amber", 23.2, 3.2, (1.00, 0.58, 0.04)),  # D3 65C02
    ("Cyan",  49.8, 3.2, (0.02, 0.86, 0.98)),  # D4 Z80
    ("Blue",  89.0, 5.8, (0.12, 0.42, 1.00)),  # D2 BT
]


def clear_scene():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def make_collection(name, parent=None):
    col = bpy.data.collections.new(name)
    if parent is None:
        bpy.context.scene.collection.children.link(col)
    else:
        parent.children.link(col)
    return col


def make_empty(name, loc=(0, 0, 0), parent=None, collection=None):
    emp = bpy.data.objects.new(name, None)
    emp.empty_display_type = "PLAIN_AXES"
    emp.empty_display_size = 0.01
    emp.location = loc
    if parent is not None:
        emp.parent = parent
    (collection or bpy.context.scene.collection).objects.link(emp)
    return emp


def set_smooth_with_sharp_edges(obj, angle_deg=32.0):
    """Shade smooth with crisp hard edges across architectural bevels."""
    if obj.type != "MESH":
        return
    mesh = obj.data
    # Flat-shade polygons that meet at crisp architectural angles via modifier
    mod = obj.modifiers.new(name="EdgeSplit", type="EDGE_SPLIT")
    mod.split_angle = math.radians(angle_deg)
    mod.use_edge_angle = True
    for p in mesh.polygons:
        p.use_smooth = True


def import_stl_part(name, filename, mat, parent_empty, collection, smooth_angle=28.0):
    path = os.path.join(ASSETS, filename)
    before = set(bpy.data.objects)
    bpy.ops.wm.stl_import(filepath=path, global_scale=MM)
    added = [o for o in bpy.data.objects if o not in before]
    assert len(added) == 1, f"Expected 1 object from {filename}, got {len(added)}"
    obj = added[0]
    obj.name = name
    # Shift OpenSCAD coordinates so console XY center is at world (0, 0)
    obj.location = (-CX, -CY, 0.0)
    if mat is not None:
        obj.data.materials.clear()
        obj.data.materials.append(mat)
    set_smooth_with_sharp_edges(obj, smooth_angle)
    for c in list(obj.users_collection):
        c.objects.unlink(obj)
    collection.objects.link(obj)
    obj.parent = parent_empty
    return obj


def import_glb_group(prefix, filename, parent_empty, collection, offset=(0, 0, 0)):
    path = os.path.join(ASSETS, filename)
    before = set(bpy.data.objects)
    bpy.ops.import_scene.gltf(filepath=path)
    added = [o for o in bpy.data.objects if o not in before]
    roots = [o for o in added if o.parent is None]
    holder = make_empty(f"{prefix}_Holder", loc=offset, parent=parent_empty, collection=collection)
    for o in added:
        for c in list(o.users_collection):
            c.objects.unlink(o)
        collection.objects.link(o)
    for r in roots:
        r.parent = holder
    return holder, added


def build_materials():
    mats = {}

    # 1. 1985 NES Warm Retro-Gray Textured Matte ABS/PLA (Upper Deck)
    m = bpy.data.materials.new("Mat_RetroGray_Shell")
    nt = m.node_tree
    bsdf = nt.nodes["Principled BSDF"]
    bsdf.inputs["Base Color"].default_value = (0.52, 0.505, 0.47, 1.0)
    bsdf.inputs["Roughness"].default_value = 0.42
    bsdf.inputs["Specular IOR Level"].default_value = 0.40
    # Subtle fine matte plastic micro-grain bump
    tex_coord = nt.nodes.new("ShaderNodeTexCoord")
    noise = nt.nodes.new("ShaderNodeTexNoise")
    noise.inputs["Scale"].default_value = 2600.0
    noise.inputs["Detail"].default_value = 6.0
    bump = nt.nodes.new("ShaderNodeBump")
    bump.inputs["Strength"].default_value = 0.035
    bump.inputs["Distance"].default_value = 0.0002
    nt.links.new(tex_coord.outputs["Object"], noise.inputs["Vector"])
    nt.links.new(noise.outputs["Fac"], bump.inputs["Height"])
    nt.links.new(bump.outputs["Normal"], bsdf.inputs["Normal"])
    mats["top"] = m

    # 2. Stepped Charcoal Dark Plinth (Lower Shell)
    m = bpy.data.materials.new("Mat_Charcoal_Plinth")
    nt = m.node_tree
    bsdf = nt.nodes["Principled BSDF"]
    bsdf.inputs["Base Color"].default_value = (0.055, 0.060, 0.070, 1.0)
    bsdf.inputs["Roughness"].default_value = 0.45
    bsdf.inputs["Specular IOR Level"].default_value = 0.45
    tex_coord = nt.nodes.new("ShaderNodeTexCoord")
    noise = nt.nodes.new("ShaderNodeTexNoise")
    noise.inputs["Scale"].default_value = 2800.0
    noise.inputs["Detail"].default_value = 6.0
    bump = nt.nodes.new("ShaderNodeBump")
    bump.inputs["Strength"].default_value = 0.04
    bump.inputs["Distance"].default_value = 0.0002
    nt.links.new(tex_coord.outputs["Object"], noise.inputs["Vector"])
    nt.links.new(noise.outputs["Fac"], bump.inputs["Height"])
    nt.links.new(bump.outputs["Normal"], bsdf.inputs["Normal"])
    mats["bottom"] = m

    # 3. 1985 Crimson Red Racing Stripe (Satin Injection-Molded Gloss)
    m = bpy.data.materials.new("Mat_Crimson_Trim")
    bsdf = m.node_tree.nodes["Principled BSDF"]
    bsdf.inputs["Base Color"].default_value = (0.58, 0.018, 0.024, 1.0)
    bsdf.inputs["Roughness"].default_value = 0.22
    bsdf.inputs["Coat Weight"].default_value = 0.45
    bsdf.inputs["Coat Roughness"].default_value = 0.10
    mats["trim"] = m

    # 4. Clear Cast Acrylic Showcase Window (Crystal-Clear Architectural PMMA with Edge Fresnel!)
    m = bpy.data.materials.new("Mat_Clear_Acrylic")
    nt = m.node_tree
    nt.nodes.clear()
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    mix = nt.nodes.new("ShaderNodeMixShader")
    transp = nt.nodes.new("ShaderNodeBsdfTransparent")
    transp.inputs["Color"].default_value = (0.90, 0.98, 0.97, 1.0)
    glossy = nt.nodes.new("ShaderNodeBsdfGlossy")
    glossy.inputs["Color"].default_value = (0.85, 0.97, 1.00, 1.0)
    glossy.inputs["Roughness"].default_value = 0.05
    lw = nt.nodes.new("ShaderNodeLayerWeight")
    lw.inputs["Blend"].default_value = 0.22
    ramp = nt.nodes.new("ShaderNodeValToRGB")
    ramp.color_ramp.elements[0].position = 0.0
    ramp.color_ramp.elements[0].color = (0.025, 0.025, 0.025, 1.0)  # Crystal clear straight-on!
    ramp.color_ramp.elements[1].position = 1.0
    ramp.color_ramp.elements[1].color = (0.48, 0.48, 0.48, 1.0)     # Crisp glass edge glint!
    nt.links.new(lw.outputs["Facing"], ramp.inputs["Fac"])
    nt.links.new(ramp.outputs["Color"], mix.inputs["Fac"])
    nt.links.new(transp.outputs["BSDF"], mix.inputs[1])
    nt.links.new(glossy.outputs["BSDF"], mix.inputs[2])
    nt.links.new(mix.outputs["Shader"], out.inputs["Surface"])
    mats["acrylic"] = m

    # 5. Optical Light Tunnels (Crystal-Clear TIR Polycarbonate with Rich Guided LED Glow!)
    def make_lightpipe_mat(name, tint_rgb, emit_strength=1.45):
        mp = bpy.data.materials.new(name)
        bsdf = mp.node_tree.nodes["Principled BSDF"]
        base = tuple(0.12 + 0.88 * c for c in tint_rgb) + (1.0,)
        bsdf.inputs["Base Color"].default_value = base
        bsdf.inputs["Roughness"].default_value = 0.08
        bsdf.inputs["IOR"].default_value = 1.58
        bsdf.inputs["Transmission Weight"].default_value = 0.80
        bsdf.inputs["Emission Color"].default_value = tint_rgb + (1.0,)
        bsdf.inputs["Emission Strength"].default_value = emit_strength
        bsdf.inputs["Coat Weight"].default_value = 0.55
        return mp

    mats["lp_amber"] = make_lightpipe_mat("Mat_LightPipe_Amber_65C02", (1.00, 0.44, 0.01), 1.45)
    mats["lp_cyan"]  = make_lightpipe_mat("Mat_LightPipe_Cyan_Z80",    (0.00, 0.78, 1.00), 1.45)
    mats["lp_blue"]  = make_lightpipe_mat("Mat_LightPipe_Blue_BT",     (0.05, 0.34, 1.00), 1.45)

    # Clear frosted optical alignment spine tying the 3 light tunnels
    ms = bpy.data.materials.new("Mat_LightPipe_Spine")
    bsdf = ms.node_tree.nodes["Principled BSDF"]
    bsdf.inputs["Base Color"].default_value = (0.84, 0.90, 0.96, 1.0)
    bsdf.inputs["Roughness"].default_value = 0.14
    bsdf.inputs["IOR"].default_value = 1.54
    bsdf.inputs["Transmission Weight"].default_value = 0.84
    mats["lp_spine"] = ms

    # 6. McMaster-Carr 18-8 Stainless Steel Button-Head Hex Screw
    m = bpy.data.materials.new("Mat_Stainless_18_8")
    bsdf = m.node_tree.nodes["Principled BSDF"]
    bsdf.inputs["Base Color"].default_value = (0.72, 0.74, 0.78, 1.0)
    bsdf.inputs["Metallic"].default_value = 0.98
    bsdf.inputs["Roughness"].default_value = 0.24
    bsdf.inputs["Anisotropic"].default_value = 0.35
    mats["stainless"] = m

    # 7. Matte Black Elastomer Rubber Feet
    m = bpy.data.materials.new("Mat_Rubber_Feet")
    bsdf = m.node_tree.nodes["Principled BSDF"]
    bsdf.inputs["Base Color"].default_value = (0.025, 0.027, 0.030, 1.0)
    bsdf.inputs["Roughness"].default_value = 0.68
    bsdf.inputs["Specular IOR Level"].default_value = 0.25
    mats["rubber"] = m

    # 8. Architectural Exploded Alignment Guide Lines (animated alpha!)
    m = bpy.data.materials.new("Mat_Guide_Lines")
    nt = m.node_tree
    nt.nodes.clear()
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    mix = nt.nodes.new("ShaderNodeMixShader")
    transp = nt.nodes.new("ShaderNodeBsdfTransparent")
    emit = nt.nodes.new("ShaderNodeEmission")
    emit.inputs["Color"].default_value = (0.18, 0.24, 0.32, 1.0)
    emit.inputs["Strength"].default_value = 0.9
    mix.inputs["Fac"].default_value = 0.0  # Animated to 0.65 when exploded!
    nt.links.new(transp.outputs["BSDF"], mix.inputs[1])
    nt.links.new(emit.outputs["Emission"], mix.inputs[2])
    nt.links.new(mix.outputs["Shader"], out.inputs["Surface"])
    mats["guides"] = m
    mats["guides_fac"] = mix.inputs["Fac"]

    # 9. Clean Studio Floor (matte subtle architectural ground plane)
    m = bpy.data.materials.new("Mat_Studio_Floor")
    bsdf = m.node_tree.nodes["Principled BSDF"]
    bsdf.inputs["Base Color"].default_value = (0.82, 0.84, 0.87, 1.0)
    bsdf.inputs["Roughness"].default_value = 0.85
    bsdf.inputs["Specular IOR Level"].default_value = 0.15
    mats["floor"] = m

    return mats


def create_dashed_guide_lines(collection, mat_guides):
    """Create crisp dashed vertical architectural guide rods along all 4 M3 bolt axes."""
    guide_root = make_empty("Axis_Guides", loc=(0, 0, 0), collection=collection)
    dash_len = 2.4 * MM
    gap_len = 2.4 * MM
    r = 0.18 * MM
    z_start = -44.0 * MM
    z_end = 92.0 * MM

    # Build a single combined mesh of all dashes for zero overhead
    mesh = bpy.data.meshes.new("M3_Axis_Guides_Mesh")
    verts = []
    faces = []
    segs = 8

    for (hx, hy) in M3_HOLES_MM:
        wx = OX + hx * MM - CX
        wy = OY + hy * MM - CY
        z = z_start
        while z + dash_len <= z_end:
            base = len(verts)
            for k in range(segs):
                a = 2.0 * math.pi * k / segs
                verts.append((wx + r * math.cos(a), wy + r * math.sin(a), z))
            for k in range(segs):
                a = 2.0 * math.pi * k / segs
                verts.append((wx + r * math.cos(a), wy + r * math.sin(a), z + dash_len))
            for k in range(segs):
                kn = (k + 1) % segs
                faces.append((base + k, base + kn, base + segs + kn, base + segs + k))
            z += dash_len + gap_len

    mesh.from_pydata(verts, [], faces)
    mesh.update()
    obj = bpy.data.objects.new("M3_Axis_Guides", mesh)
    obj.data.materials.append(mat_guides)
    obj.visible_shadow = False
    collection.objects.link(obj)
    obj.parent = guide_root
    return obj


def setup_studio_lighting_and_camera():
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.device = "GPU"
    scene.cycles.samples = args.samples
    scene.cycles.use_adaptive_sampling = True
    scene.cycles.adaptive_threshold = 0.025
    scene.cycles.use_denoising = True
    scene.render.use_persistent_data = True
    scene.cycles.max_bounces = 8
    scene.cycles.diffuse_bounces = 4
    scene.cycles.glossy_bounces = 4
    scene.cycles.transmission_bounces = 8
    scene.cycles.transparent_max_bounces = 8

    # Ensure Metal GPU is selected
    prefs = bpy.context.preferences.addons["cycles"].preferences
    prefs.compute_device_type = "METAL"
    prefs.get_devices()
    for d in prefs.devices:
        d.use = (d.type == "METAL")

    w_str, h_str = args.res.lower().split("x")
    scene.render.resolution_x = int(w_str)
    scene.render.resolution_y = int(h_str)
    scene.render.resolution_percentage = 100
    scene.render.fps = 30
    scene.render.image_settings.file_format = "PNG"

    # AgX color management for rich, crisp industrial-design contrast
    scene.view_settings.view_transform = "AgX"
    try:
        scene.view_settings.look = "AgX - Medium High Contrast"
    except Exception:
        pass
    scene.view_settings.exposure = -0.25

    # Clean architectural light-slate studio world backdrop
    world = bpy.data.worlds.new("Studio_World")
    scene.world = world
    nt = world.node_tree
    bg = nt.nodes["Background"]
    bg.inputs["Color"].default_value = (0.58, 0.62, 0.68, 1.0)
    bg.inputs["Strength"].default_value = 0.48

    col_studio = make_collection("Studio")

    # Studio shadow-catcher ground plane below exploded rubber feet
    bpy.ops.mesh.primitive_plane_add(size=2.0, location=(0.0, 0.0, -0.068))
    floor = bpy.context.active_object
    floor.name = "Studio_Floor"
    floor.is_shadow_catcher = True
    for c in list(floor.users_collection):
        c.objects.unlink(floor)
    col_studio.objects.link(floor)

    # 3-Point Industrial-Design Softbox Lighting (calibrated for true 0.14m scale!)
    def add_area_light(name, loc, target, energy, size_x, size_y, color):
        ld = bpy.data.lights.new(name=name, type="AREA")
        ld.shape = "RECTANGLE"
        ld.energy = energy
        ld.size = size_x
        ld.size_y = size_y
        ld.color = color
        lo = bpy.data.objects.new(name, ld)
        lo.location = loc
        direction = mathutils.Vector(target) - mathutils.Vector(loc)
        lo.rotation_euler = direction.to_track_quat("-Z", "Y").to_euler()
        col_studio.objects.link(lo)
        return lo

    # Warm-neutral studio key softbox (angled side-front so it sculpts bevels & doesn't glare off acrylic!)
    add_area_light("Key_Softbox", (-0.42, -0.30, 0.34), (0.0, 0.0, 0.02), 3.8, 0.34, 0.24, (1.00, 0.97, 0.93))
    # Cool architectural fill softbox (front-right mid)
    add_area_light("Fill_Softbox", (0.44, -0.20, 0.20), (0.0, 0.0, 0.02), 1.4, 0.40, 0.26, (0.86, 0.93, 1.00))
    # Crisp rim / back-edge kicker (high elevation so reflection clears horizontal acrylic window!)
    add_area_light("Rim_Kicker", (0.42, 0.28, 0.58), (0.0, 0.0, 0.02), 3.6, 0.34, 0.14, (0.95, 0.98, 1.00))
    # Soft under-fill bounce (illuminates the stainless M3 screw button heads & underside counterbores!)
    add_area_light("Under_Bounce", (-0.22, -0.34, -0.24), (0.0, 0.0, -0.02), 1.1, 0.36, 0.24, (0.94, 0.96, 1.00))

    # Orthographic Isometric Camera on an Orbit Rig
    cam_pivot = make_empty("Camera_Orbit_Pivot", loc=(0.0, 0.0, 0.016), collection=col_studio)
    cam_data = bpy.data.cameras.new("Iso_Camera")
    cam_data.type = "ORTHO"
    cam_data.ortho_scale = 0.205
    cam_data.clip_start = 0.01
    cam_data.clip_end = 10.0
    cam_obj = bpy.data.objects.new("Iso_Camera", cam_data)
    # Classic isometric elevation (~31 deg above horizon -> shows both front light tunnels + PCB top + underside screws!)
    dist = 0.72
    elev = math.radians(31.0)
    cam_obj.location = (0.0, -dist * math.cos(elev), dist * math.sin(elev))
    direction = mathutils.Vector((0.0, 0.0, 0.0)) - cam_obj.location
    cam_obj.rotation_euler = direction.to_track_quat("-Z", "Y").to_euler()
    cam_obj.parent = cam_pivot
    col_studio.objects.link(cam_obj)
    scene.camera = cam_obj

    # Start isometric azimuth at -36 deg (clean front-right/front-left 3/4 view showing front LEDs + left DIP-40 CPUs!)
    # Wait: negative Z rotation swings camera toward (-X, -Y), looking from front-left!
    # At -38 deg, camera sits at (-X, -Y) -> sees front fascia (light tunnels + microSD) AND left-side W65C02S/Z84C00 bay prominently!
    cam_pivot.rotation_euler = (0.0, 0.0, math.radians(-38.0))
    return cam_pivot, cam_obj


def add_key(obj, data_path, frame, value, idx=-1):
    if idx >= 0:
        getattr(obj, data_path)[idx] = value
        obj.keyframe_insert(data_path=data_path, index=idx, frame=frame)
    else:
        setattr(obj, data_path, value)
        obj.keyframe_insert(data_path=data_path, frame=frame)


def smooth_all_fcurves():
    """Apply buttery-smooth Bezier ease-in-out to all keyframes."""
    for act in bpy.data.actions:
        # Blender 5.x layered action slots API or legacy fcurves
        fcurves = []
        if hasattr(act, "layers"):
            for layer in act.layers:
                for strip in layer.strips:
                    for bag in strip.channelbags:
                        fcurves.extend(bag.fcurves)
        if hasattr(act, "fcurves"):
            fcurves.extend(act.fcurves)
        for fc in fcurves:
            for kp in fc.keyframe_points:
                kp.interpolation = "BEZIER"
                kp.handle_left_type = "AUTO_CLAMPED"
                kp.handle_right_type = "AUTO_CLAMPED"


def build_scene():
    clear_scene()
    mats = build_materials()
    col_parts = make_collection("JES_Console_Assembly")

    # Root assembly empty
    asm_root = make_empty("JES_Console_Root", loc=(0, 0, 0), collection=col_parts)

    # Create animated layer parent empties (all at origin when assembled!)
    e_feet      = make_empty("Layer_01_Rubber_Feet",     parent=asm_root, collection=col_parts)
    e_screws    = make_empty("Layer_02_M3_Screws",       parent=asm_root, collection=col_parts)
    e_bottom    = make_empty("Layer_03_Bottom_Plinth",   parent=asm_root, collection=col_parts)
    e_pcb       = make_empty("Layer_04_PCB_Rev05",       parent=asm_root, collection=col_parts)
    e_cpu_6502  = make_empty("Layer_05A_CPU_W65C02S",    parent=asm_root, collection=col_parts)
    e_cpu_z80   = make_empty("Layer_05B_CPU_Z84C00",     parent=asm_root, collection=col_parts)
    e_lightpipe = make_empty("Layer_06_Light_Tunnels",   parent=asm_root, collection=col_parts)
    e_acrylic   = make_empty("Layer_07_Acrylic_Window",  parent=asm_root, collection=col_parts)
    e_top       = make_empty("Layer_08_Top_Deck",        parent=asm_root, collection=col_parts)
    e_trim_fr   = make_empty("Layer_09A_Crimson_Front",  parent=asm_root, collection=col_parts)
    e_trim_top  = make_empty("Layer_09B_Crimson_Top",    parent=asm_root, collection=col_parts)

    # 1. Import all OpenSCAD assembly-aligned enclosure & light-tunnel meshes
    import_stl_part("Rubber_Feet",        "console_rubber_feet.stl",     mats["rubber"],   e_feet,      col_parts, smooth_angle=35.0)
    import_stl_part("Bottom_Plinth",      "console_bottom.stl",          mats["bottom"],   e_bottom,    col_parts, smooth_angle=32.0)
    import_stl_part("Top_Deck",           "console_top.stl",             mats["top"],      e_top,       col_parts, smooth_angle=32.0)
    import_stl_part("Crimson_Front_Bar",  "console_trim_front.stl",      mats["trim"],     e_trim_fr,   col_parts, smooth_angle=32.0)
    import_stl_part("Crimson_Top_Stripe", "console_trim_top.stl",        mats["trim"],     e_trim_top,  col_parts, smooth_angle=32.0)
    acrylic_obj = import_stl_part("Acrylic_Window",     "console_acrylic_window.stl",  mats["acrylic"],  e_acrylic,   col_parts, smooth_angle=30.0)
    acrylic_obj.visible_shadow = False  # Let studio light illuminate W65C02S & Z84C00 cleanly through window!

    # All 3 optical 45°-TIR light tunnels + alignment spine
    import_stl_part("LightTunnel_D3_65C02_Amber", "console_lightpipe_d3.stl",    mats["lp_amber"], e_lightpipe, col_parts, smooth_angle=25.0)
    import_stl_part("LightTunnel_D4_Z80_Cyan",    "console_lightpipe_d4.stl",    mats["lp_cyan"],  e_lightpipe, col_parts, smooth_angle=25.0)
    import_stl_part("LightTunnel_D2_BT_Blue",     "console_lightpipe_d2.stl",    mats["lp_blue"],  e_lightpipe, col_parts, smooth_angle=25.0)
    import_stl_part("LightTunnel_Spine",          "console_lightpipe_spine.stl", mats["lp_spine"], e_lightpipe, col_parts, smooth_angle=25.0)

    # 2. Import Full-Color KiCad Rev 0.5 PCB (measure exact Z bottom of FR4 substrate to align to OZ!)
    pcb_holder, pcb_objs = import_glb_group("PCB_Rev05", "console_pcb_with_sockets.glb", e_pcb, col_parts)
    bpy.context.view_layer.update()
    # Find board substrate bottom Z in GLB local coords
    pcb_z_candidates = []
    for o in pcb_objs:
        if o.type == "MESH" and ("PCB" in o.name or "soldermask" in o.name):
            zs = [(o.matrix_world @ mathutils.Vector(v)).z for v in o.bound_box]
            pcb_z_candidates.extend(zs)
    pcb_z_min = min(pcb_z_candidates) if pcb_z_candidates else -PCB_T
    pcb_z_max = max(pcb_z_candidates) if pcb_z_candidates else 0.0
    print(f"Measured PCB substrate Z: [{pcb_z_min*1000:.3f}, {pcb_z_max*1000:.3f}] mm (thickness {(pcb_z_max-pcb_z_min)*1000:.3f} mm)")

    # Align PCB bottom face exactly onto OZ (floor_t + standoff_h = 7.60 mm) and XY origin onto (OX-CX, OY-CY)
    pcb_offset = (OX - CX, OY - CY, OZ - pcb_z_min)
    pcb_holder.location = pcb_offset

    # Add 3 tiny realistic glowing LED emitters right over D3, D4, D2 on the PCB!
    for label, lx, ly, rgb in LED_POS_MM:
        ld = bpy.data.lights.new(name=f"LED_{label}_Light", type="POINT")
        ld.energy = 0.015
        ld.shadow_soft_size = 0.0012
        ld.color = rgb
        lo = bpy.data.objects.new(f"LED_{label}_Light", ld)
        lo.location = (OX + lx * MM - CX, OY + ly * MM - CY, OZ + PCB_T + 1.1 * MM)
        lo.parent = e_pcb
        col_parts.objects.link(lo)

    # 3. Import separate W65C02S (U1A) & Z84C00 (U1B) DIP-40 chips with identical PCB offset!
    import_glb_group("CPU_W65C02S", "cpu_w65c02s.glb", e_cpu_6502, col_parts, offset=pcb_offset)
    import_glb_group("CPU_Z84C00",  "cpu_z84c00.glb",  e_cpu_z80,  col_parts, offset=pcb_offset)

    # 4. Import the user's ACTUAL McMaster-Carr 92095A183 M3x12mm Screw (.STEP -> GLB) and instance x4!
    before = set(bpy.data.objects)
    bpy.ops.import_scene.gltf(filepath=os.path.join(ASSETS, "screw_92095A183.glb"))
    screw_imported = [o for o in bpy.data.objects if o not in before]
    screw_meshes = [o for o in screw_imported if o.type == "MESH"]
    assert len(screw_meshes) >= 1, "No mesh found in screw_92095A183.glb"
    base_screw_mesh = screw_meshes[0].data
    # Apply polished 18-8 stainless steel shader and smooth shading
    base_screw_mesh.materials.clear()
    base_screw_mesh.materials.append(mats["stainless"])
    for p in base_screw_mesh.polygons:
        p.use_smooth = True
    # Remove temporary imported objects (we'll create 4 clean properly oriented instances)
    for o in screw_imported:
        bpy.data.objects.remove(o, do_unlink=True)

    # Screw local head underside is at Z = +7.595 mm; flipping 180 deg around X points shaft UP (+Z)!
    # Seat button-head underside flush on the bottom counterbore shelf at Z = 1.50 mm!
    HEAD_UNDERSIDE_Z = 7.595 * MM
    COUNTERBORE_SHELF_Z = 1.50 * MM

    screw_pivots = []
    for idx, (hx, hy) in enumerate(M3_HOLES_MM, start=1):
        wx = OX + hx * MM - CX
        wy = OY + hy * MM - CY
        # Pivot sits at the exact bolt axis at Z = COUNTERBORE_SHELF_Z for clean axial spin!
        spiv = make_empty(f"Screw_M3_H{idx}_Pivot", loc=(wx, wy, COUNTERBORE_SHELF_Z),
                          parent=e_screws, collection=col_parts)
        sobj = bpy.data.objects.new(f"Screw_92095A183_H{idx}", base_screw_mesh)
        # Rotate 180 deg around X so threaded shaft points +Z (UP into upper shell bosses)
        # and button head sits inside underside counterbore (Z = -0.15..1.50 mm)!
        sobj.rotation_euler = (math.pi, 0.0, 0.0)
        sobj.location = (0.0, 0.0, HEAD_UNDERSIDE_Z)
        sobj.parent = spiv
        col_parts.objects.link(sobj)
        screw_pivots.append(spiv)

    # 5. Subtle mechanical bolt-axis dashed guide lines
    create_dashed_guide_lines(col_parts, mats["guides"])

    # 6. Studio lighting & Orthographic Isometric Camera
    cam_pivot, cam_obj = setup_studio_lighting_and_camera()

    # =========================================================================
    # ANIMATION CHOREOGRAPHY (360 frames @ 30 fps = 12.0s seamless loop!)
    #   F1..24    : Assembled hero console hold
    #   F24..140  : Staggered smooth explosion along true mechanical axes
    #   F140..220 : Full exploded showcase + smooth isometric orbital sweep
    #   F220..336 : Staggered smooth re-assembly (screws spin home!)
    #   F336..360 : Assembled hero hold (seamless loop back to F1)
    # =========================================================================
    scene = bpy.context.scene
    scene.frame_start = 1
    scene.frame_end = 360

    # Helper to animate a part's explosion offset with staggered start/end frames
    def animate_part(emp, axis_idx, delta_m, f_exp0, f_exp1, f_asm0, f_asm1):
        add_key(emp, "location", 1,      0.0,     idx=axis_idx)
        add_key(emp, "location", f_exp0, 0.0,     idx=axis_idx)
        add_key(emp, "location", f_exp1, delta_m, idx=axis_idx)
        add_key(emp, "location", f_asm0, delta_m, idx=axis_idx)
        add_key(emp, "location", f_asm1, 0.0,     idx=axis_idx)
        add_key(emp, "location", 360,    0.0,     idx=axis_idx)

    # Carefully tuned vertical Z offsets (meters) so EVERY layer has a crisp band & fits 16:9 with zero crop!
    #   Top Crimson Stripe     : +84 mm
    #   Front Crimson Bar      : +68 mm Z AND -22 mm Y (slides cleanly forward out of bezel!)
    #   Upper Retro-Gray Deck  : +68 mm
    #   Clear Acrylic Window   : +49 mm (hovering visibly with glass edge sheen below upper deck!)
    #   3x TIR Light Tunnels   : +33 mm (floating cleanly above D3/D4/D2 SMD LEDs & clear of CPUs!)
    #   Twin DIP-40 CPUs       : +16 mm (lifted cleanly out of their turned-pin sockets!)
    #   PCB Rev 0.5            :   0 mm (visual anchor!)
    #   Charcoal Bottom Plinth : -22 mm
    #   4x McMaster M3 Screws  : -40 mm (unthreading & spinning 720 deg!)
    #   4x Rubber Feet         : -54 mm
    animate_part(e_trim_top,  2, +84.0 * MM,  24,  96, 264, 336)
    animate_part(e_trim_fr,   2, +68.0 * MM,  28, 108, 252, 332)
    animate_part(e_trim_fr,   1, -22.0 * MM,  24,  88, 272, 336)  # Slides forward along -Y!
    animate_part(e_top,       2, +68.0 * MM,  28, 114, 246, 332)
    animate_part(e_acrylic,   2, +49.0 * MM,  36, 120, 240, 324)
    animate_part(e_lightpipe, 2, +33.0 * MM,  44, 126, 234, 316)
    animate_part(e_cpu_6502,  2, +16.0 * MM,  52, 130, 230, 308)
    animate_part(e_cpu_z80,   2, +16.0 * MM,  58, 136, 224, 302)  # Slight playful stagger!
    animate_part(e_bottom,    2, -22.0 * MM,  34, 118, 242, 326)
    animate_part(e_screws,    2, -40.0 * MM,  24, 110, 250, 336)
    animate_part(e_feet,      2, -54.0 * MM,  30, 122, 238, 330)

    # Spin all 4 McMaster M3 screws smoothly as they unthread & re-thread (2 full turns = 720 deg)!
    for spiv in screw_pivots:
        add_key(spiv, "rotation_euler", 1,   0.0,           idx=2)
        add_key(spiv, "rotation_euler", 24,  0.0,           idx=2)
        add_key(spiv, "rotation_euler", 110, 4.0 * math.pi, idx=2)
        add_key(spiv, "rotation_euler", 250, 4.0 * math.pi, idx=2)
        add_key(spiv, "rotation_euler", 336, 0.0,           idx=2)
        add_key(spiv, "rotation_euler", 360, 0.0,           idx=2)

    # Fade in dashed bolt-axis guide lines smoothly during explosion
    gf = mats["guides_fac"]
    for f, val in [(1, 0.0), (50, 0.0), (110, 0.65), (250, 0.65), (310, 0.0), (360, 0.0)]:
        gf.default_value = val
        gf.keyframe_insert(data_path="default_value", frame=f)

    # Smooth orthographic camera framing & gentle isometric inspection arc while exploded!
    # Exploded stack spans Z = [-55..+112] mm -> center Z ~ +23 mm, ortho_scale 0.382m keeps
    # generous balanced studio margin above top deck AND below lowest front rubber foot & McMaster screw!
    for f, z_c, sc, az_deg in [
        (1,   0.014, 0.195, -38.0),
        (24,  0.014, 0.195, -38.0),
        (136, 0.023, 0.382, -38.0),
        (180, 0.023, 0.382, -16.0),  # Smooth inspection arc revealing light tunnels & screws!
        (224, 0.023, 0.382, -38.0),
        (336, 0.014, 0.195, -38.0),
        (360, 0.014, 0.195, -38.0),
    ]:
        add_key(cam_pivot, "location",       f, z_c,                 idx=2)
        add_key(cam_pivot, "rotation_euler", f, math.radians(az_deg), idx=2)
        cam_obj.data.ortho_scale = sc
        cam_obj.data.keyframe_insert(data_path="ortho_scale", frame=f)

    smooth_all_fcurves()
    bpy.ops.wm.save_as_mainfile(filepath=BLEND_PATH)
    print(f"Saved Blender scene: {BLEND_PATH}")


def render_previews():
    os.makedirs(PREVIEWS, exist_ok=True)
    scene = bpy.context.scene
    scene.cycles.samples = 48
    for frame, tag in [
        (1,   "01_assembled"),
        (80,  "02_mid_explode"),
        (145, "03_exploded_iso"),
        (180, "04_exploded_orbit"),
    ]:
        scene.frame_set(frame)
        out = os.path.join(PREVIEWS, f"{tag}_f{frame:03d}.png")
        scene.render.filepath = out
        bpy.ops.render.render(write_still=True)
        print(f"Rendered preview: {out}")


def render_full_animation():
    os.makedirs(FRAMES_DIR, exist_ok=True)
    scene = bpy.context.scene
    scene.cycles.samples = args.samples
    scene.render.filepath = os.path.join(FRAMES_DIR, "frame_")
    bpy.ops.render.render(animation=True)
    print(f"Rendered full 360-frame animation to {FRAMES_DIR}")


if __name__ == "__main__":
    build_scene()
    if args.preview:
        render_previews()
    if args.render:
        render_full_animation()
