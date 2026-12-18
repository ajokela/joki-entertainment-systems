# Task: Final Polish of `promo/jes_1985_commercial.blend` (TV Walnut Riser, Photographic Woodgrain, 1985 Props, Zero Overlap)

You are connected to the live **Blender 5.2.2 LTS** instance holding `/Users/alexjokela/projects/joki-entertainment-systems/promo/jes_1985_commercial.blend`.

TypeSafe.ai's **Jev (`jev-1.14.0`)** just scored v2 much higher (`aesthetic_1985 = 3.10 / 4`, `shot1_hero` moved from `REBUILD` to `REFINE`, `shot2_dual_cpu` glitches dropped from `0.68` to `0.33`!), and isolated the final 3 fixes needed to hit photorealistic `SHIP` quality:
1. Eliminate the remaining lower-left overlap where the tall NES cartridge blocks the bottom-left corner of the CRT screen.
2. Replace the wavy procedural wood texture & bright neon puddle reflections on the tabletop with crisp photographic satin walnut woodgrain and strong grounded contact shadows.
3. Add authentic 1985 context props behind/beside the console (especially for `shot2_dual_cpu`, where Jev asked for `add_1985_props_or_backdrop`).

## Exact Surgical Fixes to Apply

### 1. Elevate the 1985 CRT TV on a Sleek 7.2 cm Walnut Media Riser (Zero Overlap!)
- Create a clean beveled mid-century **1985 Walnut TV Media Riser** (`TV_Walnut_Riser`, `0.60 m wide × 0.40 m deep × 0.072 m tall`, centered at `X = 0.000, Y = +0.345, Z = 0.000..0.072 m`) with a clean recessed dark shadow bay on the front face (like a 1985 stereo/VCR credenza shelf!).
- Elevate `CRT_TV_Rig` cleanly onto top of `TV_Walnut_Riser` (`Z = +0.072 m`) so its rubber feet rest flush on the riser top at `Z = 0.072 m`!
- Now the entire glowing CRT screen sits cleanly ABOVE the NES Cartridge, JES Console, and SMS Cartridge with **ZERO visual obstruction in ANY camera angle**!

### 2. Apply Real Photographic Satin American Walnut Texture (Kill Wavy Stripes & Neon Puddles!)
- Load these two newly generated `2048×1024` textures:
  - `/Users/alexjokela/projects/joki-entertainment-systems/promo/textures/walnut_albedo.png` (`colorspace_settings.name = 'sRGB'`)
  - `/Users/alexjokela/projects/joki-entertainment-systems/promo/textures/walnut_rough.png` (`colorspace_settings.name = 'Non-Color'`)
- Update the walnut material on the **credenza tabletop**, **`TV_Walnut_Riser`**, and **`TV_Cabinet`**:
  - Connect `Texture Coordinate (Generated or Object)` → `Mapping` (appropriate clean scale so fine wood grain runs horizontally left-to-right along `X` with NO stretching or wave blobs!) → `Image Texture (walnut_albedo.png, projection='BOX', projection_blend=0.2)` → `Base Color`.
  - Connect `Image Texture (walnut_rough.png, projection='BOX', projection_blend=0.2)` → `Math (ADD, +0.06)` → `Roughness` (giving rich satin oiled walnut `0.44–0.62`, NEVER wet neon-reflecting mirror plastic!) AND into a subtle `Bump` node (`Strength = 0.05`, `Distance = 0.002`) → `Normal`.
- Tame the neon rim lights' tabletop glare: tighten the spread / raise the angle of the Cyan and Magenta rim lights (`spread = radians(55)` if Area Light, and lower `specular_factor = 0.35`, `energy`: Cyan `8.0`, Magenta `4.5`) so they kiss the hardware bevels and TV walnut edges cleanly WITHOUT flooding the foreground wooden table with huge pink/cyan reflection pools!
- Ensure the tabletop casts crisp, dark Ambient Occlusion / contact shadows under EVERY grounded object (`NES Dock`, `JES Console`, `SMS Dock`, `Gamepad`, `TV_Walnut_Riser`, and props).

### 3. Add Tasteful 1985 Desktop Props & Clean Micro-Details
- **1985 VHS Tape Prop (`VHS_Cassette_85`):** Place a realistic matte-black VHS cassette (`188 × 104 × 25 mm`, beveled box with recessed top flap seam, two dark transparent reel windows showing white/dark tape spools inside, and a crisp white/crimson spine & top label) resting flat at `Z = 0.000` on the credenza right-foreground/midground (`X = +0.285, Y = -0.175, Z = 0.000`, `rot_z = radians(-26)`), well clear of the SMS Dock and JES Console!
- **Stacked Retro Cartridges Prop (`Spare_Carts_Stack`):** Place 2 neatly stacked gray/black retro cartridges resting horizontally flat on the credenza far-left beside the TV riser (`X = -0.370, Y = +0.175, Z = 0.000`, subtly angled `+8°` and `+16°`) to add lived-in 1985 authenticity!
- **Console Micro-Fixes:**
  - Lower the 3 added tactile switch caps (`RESET`, `BT PAIR`, `BOOTSEL`) by `-1.1 mm` in local Z so they sit neatly recessed/flush inside the top deck switch openings (not poking awkwardly proud).
  - Locate the small bright white rear-center standoff dot visible inside the top CPU showcase window (check if it's part of `console_bottom`, `console_top`, or a separate standoff peg) — if it's a separate cylinder/peg or bright top-shell boss, mask or cover it cleanly with a tiny matte-charcoal cap (`JES_Charcoal`) so the CPU showcase bay looks sleek and uniform!

### 4. Perfect All 4 Camera Framings & Render Previews (`960×720`, 64 EEVEE samples)
Verify every camera with `mcp__blender__look` before rendering the final PNGs:
1. **`Cam_Hero_Family` → `/Users/alexjokela/projects/joki-entertainment-systems/promo/previews/shot1_hero.png`**:
   - Balanced 1985 broadcast hero shot (`45 mm`), full elevated woodgrain CRT TV with breathing room above top bezel, ZERO cartridge blocking the CRT screen, JES Console centered, NES & SMS Docks cleanly flanking left & right, Wireless Gamepad front-left, VHS tape front-right, rich grounded walnut tabletop!
2. **`Cam_Dual_CPU` → `/Users/alexjokela/projects/joki-entertainment-systems/promo/previews/shot2_dual_cpu.png`**:
   - Dramatic low-angle 3/4 macro (`focal_length = 68 mm`, elevation `~27°–30°`, shallow DOF `f/4.5` focused dead-on the twin DIP-40 chips) framing the entire JES Console cleanly in the foreground (both `WDC W65C02S6TPG-14` and `ZiLOG Z84C0008PEG` + 80 silver pins + glowing Amber/Cyan/Blue front LEDs + microSD card razor-sharp!) while the **softly bokeh-blurred glowing CRT TV screen & walnut riser** glow warmly in the upper background (answering Jev's `add_1985_props_or_backdrop`!!).
3. **`Cam_CRT_Showcase` → `/Users/alexjokela/projects/joki-entertainment-systems/promo/previews/shot3_crt.png`**:
   - Clean heroic medium close-up (`50 mm`) framing the **entire elevated 1985 woodgrain CRT TV** (full top walnut bezel visible, NEVER cropped!) displaying crisp vibrant `NEON HORIZON 512`, with the JES Console's glowing front LEDs & top window anchoring the bottom foreground and ZERO NES cartridge blocking the CRT screen!
4. **`Cam_Docks_Hero` → `/Users/alexjokela/projects/joki-entertainment-systems/promo/previews/shot4_docks.png`**:
   - Dynamic low 3/4 commercial angle (`48 mm`) sweeping cleanly across the NES 72-Pin Dock (`NEON HORIZON` cartridge), braided USB-C cable, JES Console, and SMS 50-Pin Master Dock (`EMERALD HILL` cartridge), with the full elevated CRT TV cleanly composed behind them (zero screen obstruction, zero top-bezel clipping)!

## 5. Pack & Save
- Pack all external images (`bpy.ops.file.pack_all()`) and save `/Users/alexjokela/projects/joki-entertainment-systems/promo/jes_1985_commercial.blend`.
- Confirm all 4 preview PNGs saved cleanly and print render time per frame.
