# Task: Stage the 1985 Joki Entertainment System (JES) Commercial Scene in Blender 5.2.2

You are connected to a live **Blender 5.2.2 LTS** instance via the Blender MCP (`mcp__blender__*`).
Build a museum-grade, photorealistic **1985 electronics commercial studio scene** featuring the real CAD-exported **Joki Entertainment System (JES) Phase 0** hardware, save it to `/Users/alexjokela/projects/joki-entertainment-systems/promo/jes_1985_commercial.blend`, and render **3 preview stills** (`960x720`, 4:3) for visual adjudication by TypeSafe.ai's Jev.

## Important Blender 5.2.2 API Notes
- Use `bpy.ops.wm.stl_import(filepath=...)` (NOT `bpy.ops.import_mesh.stl`, which was removed in Blender 4+).
- Check `bpy.context.scene.render.engine` enum values (`'BLENDER_EEVEE'` in Blender 5.2; fall back cleanly if named `'BLENDER_EEVEE_NEXT'`). Enable raytracing / screen-space reflections & soft shadows if available on `scene.eevee`.
- For Principled BSDF materials in Blender 5.x, use `'Emission Color'` and `'Emission Strength'`, `'Roughness'`, `'Metallic'`, `'Specular IOR Level'`, `'Coat Weight'`.
- Always check node / socket names dynamically or guard with `if name in bsdf.inputs:` so nothing throws KeyError.
- Enable Compositor Fog Glow glare softly (`threshold=1.5`, `mix=-0.7` or subtle size) — check Blender 5.2 compositor API (`scene.use_nodes = True` or `scene.compositing_node_group` if Blender 5.2 changed it; wrap compositor setup safely in try/except so rendering never breaks).
- Clear default scene objects cleanly first (`Cube`, `Light`, `Camera`).

## Coordinate Convention (Metric Meters, Tabletop at `Z = 0.0`)
- **Scale:** All STL files in `/tmp/jes_blender_stls/` are in **millimeters** with local origin `(0, 0, 0)` at the front-left-bottom corner and the **front fascia (LEDs & microSD bay) facing `-Y`**.
- **Import Scale:** Scale every imported STL by `0.001` (meters) and apply scale.
- **Cameras sit at `-Y` looking toward `+Y`** so all front fascias, cartridge labels, and the CRT screen face directly toward the cameras!

## Assets to Import & Build

### 1. JES Phase 0 Console (`JES_Console_Rig`, centered at `X=0.000, Y=-0.100, Z=0.000`, `rot_z = radians(-7)`)
Import these 6 exact assembled-coordinate STLs (all parented under an Empty `JES_Console_Rig`, shifted locally by `(-0.07345, -0.04845, 0.0)` so the console sits centered on the rig pivot with bottom resting cleanly on `Z=0.0`):
- `/tmp/jes_blender_stls/console_bottom.stl` → Matte 1985 NES Charcoal ABS (`#2B2D31`, roughness `0.42`, subtle micro-grain bump)
- `/tmp/jes_blender_stls/console_top.stl` → Classic 1985 NES Warm Light Gray ABS (`#C8C5BC`, roughness `0.36`, subtle micro-grain bump)
- `/tmp/jes_blender_stls/console_trim.stl` → Iconic Crimson Racing Red ABS (`#D81E24`, roughness `0.24`, coat `0.25`)
- `/tmp/jes_blender_stls/console_led_amber.stl` → Glowing 65C02 Amber Lens (emissive `#FFA810`, emission strength `12.0`)
- `/tmp/jes_blender_stls/console_led_cyan.stl` → Glowing Z80 Cyan Lens (emissive `#10E8FF`, emission strength `12.0`)
- `/tmp/jes_blender_stls/console_led_blue.stl` → Glowing Bluetooth Blue Lens (emissive `#2478FF`, emission strength `10.0`)

**Internal Showcase Hardware (parented to `JES_Console_Rig`, shifted by the same `(-0.07345, -0.04845, 0.0)` so it sits dead-center inside the top DIP-40 window `X_local: 13.45..64.95 mm, Y_local: 12.45..69.45 mm`!):**
- **Internal PCB:** `136 × 86 × 1.6 mm` box at `X_local = 5.45..141.45 mm, Y_local = 5.45..91.45 mm, Z_local = 7.6..9.2 mm`. Glossy dark emerald PCB solder mask (`#0B4A26`, roughness `0.22`, coat `0.4`). Add 18 fine metallic gold trace strips & via pads around the DIP sockets on top of the PCB (`Z_local = 9.25 mm`).
- **Two Detailed 40-Pin DIP CPUs visible right through the top showcase window:**
  - `CPU_W65C02S` centered at `X_local = 26.5 mm, Y_local = 41.0 mm` (`Z_local = 9.2..17.5 mm`): black plastic DIP-40 socket base (`16 × 52 × 3.2 mm`), matte dark-charcoal epoxy IC body (`13.8 × 50.8 × 4.2 mm` sitting at `Z_local = 12.4..16.6 mm`), 20 metallic silver-tinned DIP legs along the left side and 20 along the right side (40 total pins cleanly bent downward into the socket!), plus a thin UV-mapped top label plane (`Z_local = 16.68 mm`, rotated 90° so the text reads cleanly along the chip length!) using `/Users/alexjokela/projects/joki-entertainment-systems/promo/textures/ic_65c02.png`.
  - `CPU_Z84C00` centered at `X_local = 51.5 mm, Y_local = 41.0 mm` (`Z_local = 9.2..17.5 mm`): matching DIP-40 socket + black IC body + 40 metallic silver pins + UV-mapped top label plane using `/Users/alexjokela/projects/joki-entertainment-systems/promo/textures/ic_z80.png`.
- **Subtle Internal Accent Glow:** Tiny subtle soft warm-amber and cyan micro-point lights (`energy=0.008`, `radius=0.004`) inside the CPU bay so the twin DIP-40 chips and their 80 silver pins gleam dramatically through the window!
- **Top Nameplate Decal:** Thin plane on the right upper flat deck (`X_local = 73..135 mm, Y_local = 24..39 mm, Z_local = 28.58 mm`) UV-mapped to `/Users/alexjokela/projects/joki-entertainment-systems/promo/textures/badge_jes.png`.
- **microSD Card Accent:** Tiny black/gold microSD card (`11 × 15 × 1.0 mm`) seated inside the front-right microSD fingertip bay (`X_local = 114.45 mm, Y_local = 4.0 mm, Z_local = 10.6 mm`) peeking `1.5 mm` forward so the user's microSD slot access is visibly celebrated!
- Do NOT put an opaque or hazy glass sheet over the window that obscures the CPUs; either omit or use ultra-thin specular highlight rim only (`alpha=0.06`) so the `W65C02S` and `Z84C00` silkscreens remain razor-sharp.

### 2. NES 72-Pin USB-C Cartridge Dock (`JES_NES_Dock_Rig`, at `X=-0.195, Y=-0.055, Z=0.000`, `rot_z = radians(+18)`)
Import these 6 exact STLs (`scale=0.001`, local offset `(-0.06725, -0.03925, 0.0)`):
- `/tmp/jes_blender_stls/nes_bottom.stl` → NES Charcoal ABS (`#2B2D31`)
- `/tmp/jes_blender_stls/nes_top.stl` → NES Warm Light Gray ABS (`#C8C5BC`)
- `/tmp/jes_blender_stls/nes_trim.stl` → Crimson Red ABS (`#D81E24`)
- `/tmp/jes_blender_stls/nes_led_pwr.stl` → Glowing Green (`#1EE846`, strength `9.0`)
- `/tmp/jes_blender_stls/nes_led_cart.stl` → Glowing Cyan (`#10E8FF`, strength `11.0`)
- `/tmp/jes_blender_stls/nes_led_err.stl` → Dim Ruby (`#660A0A`, strength `0.2`)
- **Seated 1985 Gray NES Cartridge** (parented to `JES_NES_Dock_Rig`, centered over the dock slot at `X_local = 67.45 mm, Y_local = 22.45 mm`, base inside slot at `Z_local = 16.0 mm`, rising cleanly to `Z_local = 148.0 mm`):
  - Main ribbed warm-gray cartridge body (`120 × 17 × 132 mm`, `#B8B6AE`, roughness `0.38`) with classic recessed vertical matte-dark-gray grip stripe (`28 mm wide`, `#5E6066`) along the left side (X_local left edge) featuring 14 crisp horizontal molded grip ribs, stepped top bezel lip, and front label plane (`76 × 104 mm`, centered on the right 2/3 of the front `-Y` face) UV-mapped to `/Users/alexjokela/projects/joki-entertainment-systems/promo/textures/label_nes_cart.png`!

### 3. SMS 50-Pin USB-C Master Dock (`JES_SMS_Dock_Rig`, at `X=+0.195, Y=-0.055, Z=0.000`, `rot_z = radians(-18)`)
Import these 6 exact STLs (`scale=0.001`, local offset `(-0.06025, -0.03825, 0.0)`):
- `/tmp/jes_blender_stls/sms_bottom.stl` → Deep SMS Graphite (`#1C1D20`)
- `/tmp/jes_blender_stls/sms_top.stl` → 1986 SMS Matte Black/Charcoal (`#2A2C31`, roughness `0.38`)
- `/tmp/jes_blender_stls/sms_trim.stl` → SMS Crimson Red (`#DC1C24`)
- `/tmp/jes_blender_stls/sms_led_pwr.stl` → Glowing Green (`#1EE846`, strength `9.0`)
- `/tmp/jes_blender_stls/sms_led_cart.stl` → Glowing Cyan (`#10E8FF`, strength `11.0`)
- `/tmp/jes_blender_stls/sms_led_err.stl` → Dim Ruby (`#660A0A`, strength `0.2`)
- **Seated 1986 Sega Master System Cartridge** (parented to `JES_SMS_Dock_Rig`, centered over slot at `X_local = 60.45 mm, Y_local = 22.45 mm`, `Z_local = 16.0..88.0 mm`):
  - Iconic matte-black cartridge shell (`108 × 17 × 72 mm`, `#1D1F23`, roughness `0.36`) with top horizontal grip ribs and front label plane (`86 × 60 mm` on `-Y` face) UV-mapped to `/Users/alexjokela/projects/joki-entertainment-systems/promo/textures/label_sms_cart.png`!

### 4. Classic 1985 Woodgrain 19-Inch CRT Television (`CRT_TV_Rig`, at `X=0.000, Y=+0.265, Z=0.000`)
Build a chunky, super-convincing 1985 Trinitron/Zenith walnut-cabinet CRT TV facing `-Y`:
- Outer walnut woodgrain box (`0.47 m wide × 0.34 m deep × 0.38 m tall`, resting cleanly at `Z = 0.008 m` on 4 tiny rubber feet, chamfered front lip + procedural dark walnut woodgrain shader + subtle silver pinstripe bezel border around front).
- Deep dark-charcoal inner front mask (`#18191D`) surrounding a **gently curved 4:3 CRT glass tube mesh** named **`CRT_Screen`** (`0.32 m wide × 0.24 m tall`, centered at `X=-0.038, Y=-0.162, Z=0.205`, subtly bulged forward along `-Y` by `0.014 m` with smooth shading!).
- Map **`CRT_Screen`** UV cleanly `(0..1, 0..1)` upright facing `-Y` using `/Users/alexjokela/projects/joki-entertainment-systems/promo/textures/screen_neon.png` connected to BOTH `Base Color` and `Emission Color` (`Emission Strength = 2.6`, `Roughness = 0.08`, `Coat Weight = 1.0`, `Coat Roughness = 0.04`) so it shines bright, crisp, readable gameplay AND reflects soft studio highlights on its glass!
- Right control panel (`X = +0.145..+0.215, Y = -0.171`): brushed aluminum bezel panel, two detailed knurled chrome/black rotary VHF/UHF channel dials, recessed horizontal speaker vent slats below, glowing red TV power LED, and small metallic silver power button.

### 5. 1985 Wireless Retro Gamepad (`Gamepad_Rig`, at `X=-0.105, Y=-0.220, Z=0.000`, `rot_z = radians(+22)`)
- Classic 1985 rectangular dark-charcoal & warm-gray NES-style controller (`122 × 52 × 16 mm`) with beveled edges, matte-black cross D-pad on left, angled dark-rubber SELECT & START pills in center, two glossy crimson-red concave B & A buttons on right, and a tiny glowing cobalt-blue Bluetooth LED (`#2080FF`, strength `8.0`) on top edge!

### 6. Braided USB-C Interconnect Cables
- Two sleek dark-charcoal braided Bezier curve cables (`bevel_depth = 0.0024 m`) with brushed metallic USB-C connectors routing organically on the tabletop (`Z = 0.003 m`) from the rear of `JES_Console_Rig` out to the rear ports of `JES_NES_Dock_Rig` and `JES_SMS_Dock_Rig`, plus an HDMI cable curving back behind the CRT TV.

### 7. Studio Environment, Lighting & Cameras
- **Tabletop:** Polished dark-walnut credenza plane (`2.0 m × 1.2 m` at `Z = 0.0`) with realistic procedural woodgrain (subtle dark walnut bands, `Roughness = 0.24..0.34` modulated by grain) so the glowing CRT and console LEDs reflect richly on the wood!
- **Backdrop:** Curved dark midnight-indigo studio cyclorama (`Y = +0.85 m`, deep `#080B18`, `Roughness = 0.85`) with a subtle distant 1985 horizon glow bar (soft low-intensity magenta-to-cyan gradient wash at `Z = 0.05..0.35 m` behind the TV — moody, cinematic 1985 commercial studio, NOT cluttered!).
- **Lighting (3-point + CRT practical):**
  - Warm tungsten Key Area Light (`energy=35`, color `#FFE4C4`, size `0.55 m`, at `(-0.48, -0.58, 0.62)` aimed at console).
  - Cool 1985 Electric Cyan Rim Area Light (`energy=22`, color `#38D8FF`, size `0.45 m`, at `(+0.58, +0.18, 0.44)` aimed at console & docks).
  - Subtle Warm Magenta Edge Fill (`energy=10`, color `#FF3890`, size `0.40 m`, at `(-0.55, +0.25, 0.32)` aimed at NES dock & TV walnut side).
  - Soft Overhead Fill (`energy=12`, color `#EEF4FF`, size `0.60 m`, at `(0.0, -0.10, 0.72)`) ensuring crisp top-deck readability and bright metallic gleams inside the twin DIP-40 CPU showcase window.
  - Practical CRT Screen Spill Area Light just in front of the CRT screen (`energy=3.5`, color `#8878FF`, size `0.30 m`, facing `-Y`) casting realistic phosphor spill onto the console and tabletop!
- **Color Management:** `AgX` (`Medium High Contrast`, exposure `0.15`).
- **World Background:** Very dark deep studio navy `#050712` (`strength = 0.15`).

## Create 3 Named Cameras & Render Preview Stills (`960x720`, 4:3, PNG)
Create these 3 cameras in the scene and render one preview still from each:
1. **`Cam_Hero_Family`** → render to `/Users/alexjokela/projects/joki-entertainment-systems/promo/previews/shot1_hero.png`:
   - Wide-medium 1985 commercial hero shot (`focal_length = 42 mm`) framing the entire family: JES Console front-center, NES Dock + Cartridge on left, SMS Dock + Cartridge on right, Wireless Gamepad foreground-left, and the glowing 1985 woodgrain CRT TV rising behind them! Ensure NO subject is cropped off at the edges and the front LEDs & CRT screen are clearly visible!
2. **`Cam_Dual_CPU`** → render to `/Users/alexjokela/projects/joki-entertainment-systems/promo/previews/shot2_dual_cpu.png`:
   - Dramatic 3/4 macro showcase (`focal_length = 65 mm`) zooming in on the JES Console's twin DIP-40 window (`W65C02S` + `Z84C00` clearly legible with gleaming silver pins!), front-fascia Amber/Cyan/Blue LEDs, crimson stripe, microSD card bay, and softly blurred glowing CRT in the background!
3. **`Cam_Docks_Hero`** → render to `/Users/alexjokela/projects/joki-entertainment-systems/promo/previews/shot4_docks.png`:
   - Dramatic medium close-up (`focal_length = 50 mm`) showcasing both modular USB-C cartridge docks (NES 72-Pin with `NEON HORIZON` gray cartridge + SMS 50-Pin with `EMERALD HILL` black grid cartridge), their glowing front LEDs, braided USB-C cables, and the console/CRT behind them!

## Final Actions Before Finishing
1. Save the `.blend` file to `/Users/alexjokela/projects/joki-entertainment-systems/promo/jes_1985_commercial.blend` (with all textures packed or referenced cleanly by absolute path).
2. Verify all 3 preview PNGs exist and report exact render time per frame (so we can plan our 45-second animation render budget accurately!).
