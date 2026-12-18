# Task: Quick Final Cleanup of `promo/jes_1985_commercial.blend` (Straight-Grain Walnut, Remove Blocky Props, Tighten CRT Camera)

You are connected to the live **Blender 5.2.2 LTS** instance holding `/Users/alexjokela/projects/joki-entertainment-systems/promo/jes_1985_commercial.blend`.
Keep this pass fast and surgical (do NOT rebuild working assets!). Apply only these 4 exact fixes:

1. **Reload Straight-Grain Satin American Walnut Textures:**
   - Unpack and reload `/Users/alexjokela/projects/joki-entertainment-systems/promo/textures/walnut_albedo.png` (`sRGB`) and `/Users/alexjokela/projects/joki-entertainment-systems/promo/textures/walnut_rough.png` (`Non-Color`) into all image nodes referencing `walnut_albedo` / `walnut_rough`!
   - On `Credenza_Walnut` (tabletop): set Mapping `Rotation Z = 0` so the fine straight wood fibers flow cleanly **horizontally left-to-right** across the credenza (NOT running toward the camera!), with `Scale = (1.2, 1.8, 1.0)` and smooth `Bump Strength = 0.03`.
   - On `TV_Walnut` (TV cabinet & riser): set Mapping `Scale = (1.5, 1.5, 1.5)` so the silky horizontal straight walnut grain wraps cleanly around the 1985 CRT cabinet and walnut riser.

2. **Remove Primitive Blocky Clutter Props:**
   - Delete `VHS_Cassette_85` (and its child objects/shadow decal) and `Spare_Carts_Stack` (and its children/shadow decal). Jev v3 flagged them as blocky oversized primitives that lowered hardware craft and scale balance (`shot2_dual_cpu` jumped to `2.74` craft and `REFINE`, while `shot1`/`shot4` dipped from the oversized VHS box).
   - Keep ONLY the high-craft hardware heroes: `JES_Console_Rig`, `JES_NES_Dock_Rig`, `JES_SMS_Dock_Rig`, `Gamepad_Rig`, `CRT_TV_Rig` on `TV_Walnut_Riser`, and the braided USB-C/HDMI cables!

3. **Subtle Studio Rim Polish & Camera Refinement:**
   - Lower Cyan Rim Light energy to `5.5` and Magenta Rim Light energy to `3.2` (keeping soft warm-tungsten Key Light dominant so the satin walnut tabletop looks rich and natural without overpowering neon puddles).
   - Slightly brighten the CRT backdrop rim halo (`+35%` subtle deep indigo-violet circular glow behind the TV cabinet ONLY so the TV's dark walnut silhouette separates crisply from the midnight-black background!).
   - Tighten **`Cam_CRT_Showcase`** (`55 mm` lens) slightly closer and slightly higher so it frames the glowing elevated 1985 woodgrain CRT TV heroically (~70% of the frame height, full top walnut bezel visible!) with the JES Console's glowing front LEDs & top window anchoring the bottom center foreground (distinct from the wide `Cam_Hero_Family` shot!).
   - Move **`Cam_Dual_CPU`** just 12% closer (`75 mm` lens, keep the glowing CRT bottom edge & SMS Master Dock softly bokeh-blurred behind it!) so the twin DIP-40 `W65C02S` + `Z84C00` chips read even bolder while keeping all of v3's 1985 living-room depth!

4. **Render All 4 Updated Previews (`960×720`, 64 EEVEE samples), Pack & Save:**
   - Render `shot1_hero.png`, `shot2_dual_cpu.png`, `shot3_crt.png`, `shot4_docks.png` into `/Users/alexjokela/projects/joki-entertainment-systems/promo/previews/`.
   - Pack all external images (`bpy.ops.file.pack_all()`) and save `/Users/alexjokela/projects/joki-entertainment-systems/promo/jes_1985_commercial.blend`.
