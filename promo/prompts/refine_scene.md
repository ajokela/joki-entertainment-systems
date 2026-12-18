# Task: Refine `promo/jes_1985_commercial.blend` to Pass TypeSafe.ai Jev Adjudication (`SHIP`)

You are connected to the live **Blender 5.2.2 LTS** instance holding `/Users/alexjokela/projects/joki-entertainment-systems/promo/jes_1985_commercial.blend`.

TypeSafe.ai's visual adjudicator **Jev (`jev-1.14.0`)** just evaluated our v1 preview renders and returned these exact failure diagnostics:
- `shot1_hero.png`: `REBUILD` (`grounded_prob=0.20`, `hardware_craft=2.29`, `composition=1.84`, `has_visual_glitches=0.61`, `top_refinement="fix_model_placement_or_scale"`).
- `shot2_dual_cpu.png`: `REFINE` (`grounded_prob=0.16`, `hardware_craft=2.41`, `aesthetic_1985=2.04`, `composition=1.37`, `has_visual_glitches=0.68`, `top_refinement="fix_model_placement_or_scale"` + `improve_materials_and_leds` + `improve_lighting_and_atmosphere`).
- `shot4_docks.png`: `REBUILD` (`grounded_prob=0.15`, `hardware_craft=2.00`, `composition=1.72`, `has_visual_glitches=0.77`, `top_refinement="fix_model_placement_or_scale"`).

Apply EVERY SINGLE ONE of these surgical fixes to elevate every shot to genuine **$200,000 1985 Sony/Nintendo studio commercial photography** and pass Jev's `SHIP` gate!

## 1. Fix All Visual Glitches & Hardware Placement (`has_visual_glitches -> 0.0`)
1. **Eliminate Console Top-Deck Text Overlap / Z-Fighting:**
   - Remove the flat `badge_jes` plane that was sitting on top of the 3D-embossed lettering & micro-stripe on `console_top.stl`! The real CAD shell already has clean embossed `65C02`, `Z80`, and front nomenclature molded in 3D. Deleting that overlapping flat decal immediately cures the garbled text glitch in `shot2_dual_cpu.png`.
2. **Center the Twin DIP-40 CPUs (`W65C02S` + `Z84C00`) Dead-Center Inside the Top Showcase Window:**
   - In v1 `shot2_dual_cpu.png`, both DIP-40 chips were shifted too far forward (`-Y`) so the front lip of the console window clipped `"WDC"` and `"ZiLOG"`.
   - Measure the exact window opening in `console_top.stl` (approx `X_local = 13.45..64.95 mm, Y_local = 12.45..69.45 mm`, center `Y_local ≈ 41.0 mm`) — check where the chip objects actually sit in local coords right now and shift BOTH DIP-40 sockets, IC bodies, all 80 pins, and IC top labels cleanly toward `+Y` (approx `+7 mm` to `+9 mm`, and scale chip length to `46 mm` if needed) so **100% of both chips, all 80 gleaming silver pins, AND the full `"WDC W65C02S6TPG-14"` and `"ZiLOG Z84C0008PEG"` silkscreens are completely unobstructed inside the window from a 35° front-quarter camera angle**!
   - Also check that tiny white corner standoff peg visible in the upper-left corner of the window: darken the console bottom interior or make that standoff matte charcoal so no distracting white peg pokes into the window.
3. **Add Finished Tactile Button Caps into the 3 Console Top Switch Openings:**
   - In v1 `shot2_dual_cpu.png`, the 2 square openings (`RESET`, `BT PAIR`) and 1 round opening (`BOOTSEL`) on the front-right top deck showed empty green PCB holes!
   - Place crisp beveled dark-charcoal rubberized switch caps cleanly seated inside those 3 openings (flush / protruding `0.8 mm` above the upper deck, e.g. `RESET` crimson-accented dark cap, `BT PAIR` charcoal cap, recessed `BOOTSEL` pin button). Now the console looks like a real finished consumer product!
4. **Fix CRT Screen Softbox Reflection Glitch:**
   - In v1 `shot1_hero.png` and `shot4_docks.png`, a giant white rectangular area light reflected straight across the top-left of `CRT_Screen`, obliterating `"NEON"` in `NEON HORIZON 512`.
   - Fix BOTH:
     a) Disable glossy ray visibility (`light_obj.visible_glossy = False` or `diffuse_factor=1.0, specular_factor=0.15` on `Light` data!) on the big Overhead and Key softbox lights so NO ugly white rectangle ever reflects in the CRT glass!
     b) On `CRT_Screen` material, lower `Specular IOR Level` to `0.25`, `Coat Weight` to `0.35`, `Roughness` to `0.14`, and set `Emission Strength = 2.0` so every pixel of `NEON HORIZON 512` (including the rainbow bar and `"NEON HORIZON 512"`) is rich, saturated, vibrant, and 100% glare-free!
5. **Fix Model Placement & Scale Hierarchy (Hero Layout on Credenza):**
   - Make the **1985 Woodgrain CRT TV** slightly grander and properly scaled behind the console family (`scale = 1.18`, placed cleanly at `X = 0.000, Y = +0.345, Z = 0.000`) so it feels like a genuine substantial 19-inch 1985 CRT anchoring the scene, NEVER dwarfed by a cartridge!
   - Add crisp **dark recessed horizontal speaker grille slats** (`8` thin dark grooves) across the lower half of the CRT TV's brushed-aluminum control panel (below the power LED/button) and a subtle horizontal metallic `"COLOR 512"` trim strip at top of the control bezel so the TV looks authentically 1985 Sony/Zenith!
   - Seat the **NES Cartridge** `14 mm` deeper into the NES 72-Pin Dock slot (real NES cartridges insert ~25 mm into the 72-pin edge connector!) so its exposed height above the dock is authentic (`~105 mm` above the dock top instead of towering awkwardly), and bevel its edges (`Bevel` modifier `1.2 mm`) with realistic warm retro-gray ABS (`#A8A59C`, NOT bright white!).
   - Position the hardware family with clean architectural balance and **ZERO visual collision with the CRT screen**:
     - `JES_Console_Rig`: front-center at `X = 0.000, Y = -0.075, Z = 0.000`, `rot_z = radians(-5)`
     - `JES_NES_Dock_Rig`: cleanly flanking left at `X = -0.245, Y = +0.025, Z = 0.000`, `rot_z = radians(+20)` (clear of the CRT screen!)
     - `JES_SMS_Dock_Rig`: cleanly flanking right at `X = +0.245, Y = +0.025, Z = 0.000`, `rot_z = radians(-20)` (clear of the CRT screen!)
     - `Gamepad_Rig`: foreground front-left at `X = -0.145, Y = -0.195, Z = 0.000`, `rot_z = radians(+18)` (clearly separated from console so it never intrudes on macro shots!)
   - Re-route the two braided USB-C cables smoothly along the tabletop (`Z = 0.0025 m`) connecting the rear of `JES_Console_Rig` neatly to `JES_NES_Dock_Rig` and `JES_SMS_Dock_Rig` (make sure cables sit flat on `Z = 0.0025 m`, NEVER floating!).
   - Verify EVERY object's lowest bounding-box `Z` rests cleanly on `Z = 0.000` (no floating gaps, no sinking into the table!).

## 2. Upgrade Materials, Contact Grounding & 1985 Commercial Lighting
1. **Authentic 1985 Warm Putty-Gray ABS (Fix Overexposed White Blowout!):**
   - Darken the console & NES dock warm light-gray ABS material from washed-out `#C8C5BC` down to authentic 1985 NES molded gray **`#9E9A90`** (`Roughness = 0.42`, subtle high-frequency injection-molded fine noise Bump `Scale = 800`, `Strength = 0.025`) so the 45° bevels, cooling louver shadows, embossed `65C02`/`Z80` text, and crimson racing stripe read with tactile magazine-photography clarity!
   - Deepen the crimson racing stripe to rich glossy 1985 Nintendo/Sega red **`#C4161C`** (`Roughness = 0.25`, `Coat = 0.35`).
   - Make the console/dock front-fascia LED lenses glow richly and distinctly (**Amber `#FF8C00` str `5.5`**, **Cyan `#00D8FF` str `5.5`**, **Blue `#1E6BFF` str `5.0`**, **Green `#14DC3C` str `4.5`**) with subtle colored micro-spill onto the dark chamfered lens bezels!
2. **Replace Blobby Woodgrain with Realistic Satin Dark American Walnut:**
   - Rebuild the walnut material for BOTH the tabletop credenza and the CRT TV cabinet using stretched fine wood grain: `Texture Coordinate (Object)` → `Mapping` with `Scale = (2.0, 24.0, 2.0)` (for tabletop) and `(2.0, 2.0, 22.0)` / `(22.0, 2.0, 2.0)` aligned cleanly along the CRT cabinet planks! Combine a `Wave Texture` (Bands, Distortion `3.5`, Detail `6`) + fine `Noise Texture` (`Scale = 45`) through a dark rich American walnut `ColorRamp` (`#1D0F08` → `#3A2012` → `#4E2D1A`), `Roughness = 0.36..0.44` (satin oiled walnut, NOT wet mirror plastic!), subtle fine grain Bump (`Strength = 0.06`).
3. **Tame the Backdrop & Ground Every Object with Rich Contact Shadows:**
   - Remove the overly bright pink/cyan horizontal glowing bars that created harsh white-pink reflection smears across the foreground tabletop in v1!
   - Instead, style the studio backdrop cyclorama as a moody, luxurious **1985 Madison Avenue dark indigo-charcoal velvet studio** (`#090C15`, `Roughness = 0.90`) illuminated gently from behind the TV by a **subtle, soft circular radial studio rim glow** (warm magenta-violet + electric cyan studio gels aimed at the rear wall ONLY, low brightness so it creates an iconic 1985 photographic vignette halo behind the CRT without blasting glare onto the table!).
   - Dial in sculpted commercial studio lighting (no blown-out highlights!):
     - **Key Softbox (warm tungsten `#FFE8CC`):** `energy = 16`, `specular_factor = 0.25`, angled cleanly from front-left elevated 45° (`(-0.55, -0.55, 0.65)`) casting crisp soft grounded shadows to the rear-right!
     - **Overhead Soft Fill (`#F0F4FF`):** `energy = 4.5` (down from 12 so top decks NEVER clip white!), `specular_factor = 0.15`.
     - **Electric Cyan Rim (`#38D4FF`):** `energy = 11`, tight grazing back-right rim catching the metallic DIP-40 IC legs, shell bevels, and brushed aluminum TV bezel.
     - **Subtle Warm Magenta Rim (`#FF3B8A`):** `energy = 5`, grazing back-left edge of the NES cartridge and walnut TV corner.
     - **EEVEE Raytracing & AO / Shadows:** Ensure soft shadows + screen-space ambient occlusion / raytracing (`use_raytracing = True`) are enabled cleanly so every rubber foot, cartridge dock, console plinth, and gamepad sits **heavily grounded** with dark crisp contact shadows on the walnut tabletop!
   - Set `view_settings.exposure = -0.15` (`AgX - Medium High Contrast`) and inspect previews via `mcp__blender__look` to guarantee zero clipped highlights and gorgeous shadow depth!

## 3. Refine All 4 Commercial Cameras & Render Updated Previews (`960x720`, 4:3)
Ensure these 4 named cameras exist with magazine-grade composition and **ZERO accidental edge cropping or intruding corner props**:
1. **`Cam_Hero_Family`** → render to `/Users/alexjokela/projects/joki-entertainment-systems/promo/previews/shot1_hero.png`:
   - Classic 1985 commercial balanced hero shot (`focal_length = 45 mm`), framing the entire CRT TV (with breathing room above top bezel!), JES Console centered in front, NES Dock + Cartridge left, SMS Dock + Cartridge right, Wireless Gamepad foreground-left, rich walnut credenza reflection, and moody indigo-halo backdrop!
2. **`Cam_Dual_CPU`** → render to `/Users/alexjokela/projects/joki-entertainment-systems/promo/previews/shot2_dual_cpu.png`:
   - Dramatic 3/4 macro hero showcase (`focal_length = 65 mm`, shallow DOF `f/4.0` focused dead-on the twin DIP-40 chips!) framed at ~`36°` elevation from front-left/center showing the **entire JES Console cleanly with breathing room** (NO cropped console edge, NO photobombing gamepad or NES dock slivers in the frame corners!!), with BOTH `WDC W65C02S6TPG-14` and `ZiLOG Z84C0008PEG` + 80 silver pins + finished button caps + glowing Amber/Cyan/Blue front LEDs + microSD card razor-sharp, and the warm glowing CRT TV softly blurred in the upper background!
3. **`Cam_CRT_Showcase`** → render to `/Users/alexjokela/projects/joki-entertainment-systems/promo/previews/shot3_crt.png`:
   - Intimate 1985 commercial hero angle (`focal_length = 52 mm`) pushing in slightly from front-left toward the curved woodgrain CRT screen (`NEON HORIZON 512` vibrant & crystal-clear, zero glare!) with the JES Console's glowing front LEDs & top window anchoring the bottom foreground!
4. **`Cam_Docks_Hero`** → render to `/Users/alexjokela/projects/joki-entertainment-systems/promo/previews/shot4_docks.png`:
   - Dynamic low-angle 3/4 commercial showcase (`focal_length = 50 mm`, angled ~22° from front-left looking cleanly across the credenza!) celebrating the modular cartridge ecosystem: the warm-gray **NES 72-Pin Dock** (`NEON HORIZON` cartridge) in the left-foreground/midground, braided USB-C interconnect running through the **JES Console** center, and the matte-black **SMS 50-Pin Master Dock** (`EMERALD HILL` cartridge) on the right, with the glowing CRT TV tastefully composed behind them (NOT awkwardly clipped at the top bezel!).

## 4. Save & Verify
- Inspect each refined camera preview using `mcp__blender__look` before final rendering to verify ZERO text overlaps, ZERO CRT glare blobs, ZERO clipped DIP-40 chips, ZERO floating objects, and crisp 1985 commercial contrast!
- Render all 4 previews (`shot1_hero.png`, `shot2_dual_cpu.png`, `shot3_crt.png`, `shot4_docks.png`) at `960x720`, `64` EEVEE samples (benchmarking speed per frame!).
- Pack textures and save `/Users/alexjokela/projects/joki-entertainment-systems/promo/jes_1985_commercial.blend`.
