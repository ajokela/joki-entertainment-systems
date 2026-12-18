// ============================================================================
// Joki Entertainment System (JES) Phase 0 Rev 0.4 — Mid-1980s Console Shell
// Inspired by 1985 NES-001 (Lance Barr stepped two-tone plinth + recessed
// black vent trench + crimson pinstripe) & 1986 Sega Master System Mk1 bevels.
//
// Exact PCB alignment: hardware/build_jes_phase0_pcb.py (136.0 x 86.0 mm)
//   - 4x M3 mounts: H1(4.5,81.5), H2(132.2,74.5), H3(4.5,4.5), H4(132.2,4.5)
//   - Rear: J_USB(22.5), J_ACC(44.5), J_HDMI(82.0)
//   - Front: J_SD(118.0), SW1 RESET(71.0,6.2), SW2 PAIR(82.0,6.2), SW3 BOOT(96.5,6.2)
//   - Twin DIP-40 Showcase Bay: U1A W65C02S + U1B Z84C00 (X=8.5..59.0, Y=6.5..64.0)
//
// Printable Parts (-D 'PART="..."'):
//   "bottom"     -> Dark charcoal stepped lower plinth
//   "top"        -> 1985 warm retro-gray chamfered upper console deck
//   "trim"       -> Snap-in crimson racing stripe (print in red!)
//   "lightpipes" -> Snap-in 90-deg 45°-TIR optical light pipes (print in clear PLA/PETG!)
//   "assembly"   -> Full multi-tone preview with illuminated front-fascia LEDs
// ============================================================================

PART = "assembly";
$fn = 36;

// Exact PCB dimensions
pcb_w = 136.0;
pcb_h = 86.0;
pcb_t = 1.6;
clr   = 0.45;
wall  = 2.6;
floor_t = 2.4;
standoff_h = 5.2;  // generous clearance for DIP-40 solder tails

// Iconic 1985 Stepped Two-Tier Geometry:
// Lower dark plinth matches PCB + wall; upper deck overhangs slightly with sharp 45° chamfer!
plinth_w = pcb_w + 2 * (wall + clr);       // 142.1 mm
plinth_h = pcb_h + 2 * (wall + clr);       // 92.1 mm
deck_overhang = 2.4;                        // classic NES-001 stepped upper overhang!
deck_w = plinth_w + 2 * deck_overhang;      // 146.9 mm
deck_h = plinth_h + 2 * deck_overhang;      // 96.9 mm

split_z = floor_t + standoff_h + pcb_t + 2.8; // 12.0 mm (clean split seam!)
total_h = 28.5;                                // sleek low-slung 1980s console height
roof_t  = 2.6;
bevel   = 2.2;                                 // crisp 45° top edge architectural bevel

// PCB local origin inside assembly coordinates (centered in deck_w x deck_h)
ox = deck_overhang + wall + clr;
oy = deck_overhang + wall + clr;
oz = floor_t + standoff_h;

m3_holes = [
    [4.5,   81.5], // H1 rear-left
    [132.2, 74.5], // H2 rear-right (clear of ESP32 antenna)
    [4.5,   4.5],  // H3 front-left
    [132.2, 4.5]   // H4 front-right
];

// Crisp 1980s 45-degree octagonal-chamfered rectangular prism (zero blobby rounded corners!)
module cbox(w, d, h, ch = 1.6) {
    linear_extrude(height = h)
        polygon([
            [ch, 0], [w - ch, 0],
            [w, ch], [w, d - ch],
            [w - ch, d], [ch, d],
            [0, d - ch], [0, ch]
        ]);
}

// Architectural prism with top 45-degree perimeter roof bevel
module beveled_deck(w, d, h, ch = 1.8, top_b = 2.2) {
    hull() {
        cbox(w, d, h - top_b, ch);
        translate([top_b, top_b, h - 0.01])
            cbox(w - 2 * top_b, d - 2 * top_b, 0.01, max(0.8, ch - 0.4));
    }
}

module rear_port_cutouts() {
    z_top = oz + pcb_t;
    // J_USB (PWR/DBG) @ PCB X=22.5
    translate([ox + 22.5 - 5.8, deck_h - deck_overhang - wall - 4.0, z_top - 0.8])
        cube([11.6, deck_overhang + wall + 8.0, 5.8]);
    // J_ACC (USB-C Host) @ PCB X=44.5
    translate([ox + 44.5 - 5.8, deck_h - deck_overhang - wall - 4.0, z_top - 0.8])
        cube([11.6, deck_overhang + wall + 8.0, 5.8]);
    // J_HDMI (Type-A) @ PCB X=82.0
    translate([ox + 82.0 - 8.8, deck_h - deck_overhang - wall - 4.0, z_top - 0.8])
        cube([17.6, deck_overhang + wall + 8.0, 8.0]);
}

module front_port_cutouts() {
    z_top = oz + pcb_t;
    // J_SD Push-Push microSD @ PCB X=117.6 (Hirose DM3AT-SF-PEJM5):
    //   - Inner card-entry slot: 16.4 x 5.2 mm clearing metal shell & seated card
    //   - Outer 45°-flared fingertip relief bay (19.6 x 8.4 mm) through the 5.45mm front overhang
    //     so fingertips can easily push-click (+0.88mm) and pinch-pull the ejected card (+4.88mm)!
    //   - Stays cleanly below the front crimson racing stripe (Z=22.1mm).
    translate([ox + 117.6 - 8.2, -2.0, z_top - 1.2])
        cube([16.4, deck_overhang + wall + 6.5, 5.4]);
    hull() {
        translate([ox + 117.6 - 8.2, deck_overhang + wall - 0.5, z_top - 1.2])
            cube([16.4, 0.5, 5.4]);
        translate([ox + 117.6 - 10.0, -0.5, z_top - 2.4])
            cube([20.0, 0.5, 8.2]);
    }
}

module console_bottom() {
    px = deck_overhang;
    py = deck_overhang;
    difference() {
        union() {
            // Stepped lower charcoal plinth
            translate([px, py, 0]) {
                difference() {
                    cbox(plinth_w, plinth_h, split_z, 1.6);
                    translate([wall, wall, floor_t])
                        cbox(plinth_w - 2 * wall, plinth_h - 2 * wall, split_z + 1.0, 1.0);
                }
                // Inner locating step for upper shell registration
                difference() {
                    translate([wall - 1.1, wall - 1.1, split_z - 0.1])
                        cbox(plinth_w - 2 * (wall - 1.1), plinth_h - 2 * (wall - 1.1), 1.8, 1.2);
                    translate([wall, wall, split_z - 0.2])
                        cbox(plinth_w - 2 * wall, plinth_h - 2 * wall, 2.2, 1.0);
                }
            }
            // 4x M3 standoffs
            for (p = m3_holes) {
                translate([ox + p[0], oy + p[1], floor_t - 0.1])
                    cylinder(d = 6.6, h = standoff_h + 0.1);
            }
            // Central DIP-40 anti-flex rib
            translate([ox + 33.4 - 1.5, oy + 14.0, floor_t])
                cube([3.0, 48.0, standoff_h]);
        }

        // Countersunk M3 screw bores from underside
        for (p = m3_holes) {
            translate([ox + p[0], oy + p[1], -0.5]) cylinder(d = 3.2, h = floor_t + standoff_h + 2.0);
            translate([ox + p[0], oy + p[1], -0.1]) cylinder(d = 6.2, h = 1.6);
        }
        // Corner rubber-foot recesses
        for (fx = [px + 12, px + plinth_w - 12], fy = [py + 12, py + plinth_h - 12]) {
            translate([fx, fy, -0.1]) cylinder(d = 10.2, h = 0.9);
        }
        // Bottom ventilation louver array
        for (vx = [px + 34 : 5.5 : px + plinth_w - 34]) {
            translate([vx, py + 22, -0.5]) cube([2.4, 46, floor_t + 1.0]);
        }

        rear_port_cutouts();
        front_port_cutouts();
    }
}

module console_top() {
    upper_h = total_h - split_z;
    difference() {
        union() {
            // Iconic stepped upper deck overhanging the lower plinth!
            translate([0, 0, split_z]) {
                difference() {
                    beveled_deck(deck_w, deck_h, upper_h, 2.0, bevel);
                    // Hollow interior
                    translate([deck_overhang + wall, deck_overhang + wall, -0.5])
                        cbox(plinth_w - 2 * wall, plinth_h - 2 * wall, upper_h - roof_t + 0.5, 1.0);
                    // Registration seat onto lower plinth top
                    translate([deck_overhang - 0.15, deck_overhang - 0.15, -0.1])
                        cbox(plinth_w + 0.3, plinth_h + 0.3, 1.9, 1.6);
                }
            }
            // M3 upper bosses
            for (p = m3_holes) {
                translate([ox + p[0], oy + p[1], oz + pcb_t + 0.3])
                    cylinder(d = 6.4, h = total_h - (oz + pcb_t + 0.3) - 1.2);
            }
        }

        // M3 pilot bores
        for (p = m3_holes) {
            translate([ox + p[0], oy + p[1], oz + pcb_t]) cylinder(d = 2.8, h = 12.0);
        }

        // 1. NES-001 INSPIRED RECESSED LONGITUDINAL VENT TRENCH (Right-center racing channel!)
        // Runs cleanly front-to-back at X = ox + 71..116, Y = oy + 28..86
        translate([ox + 71.0, oy + 32.0, total_h - 1.4])
            cube([48.0, deck_h - (oy + 32.0) + 1.0, 2.0]);
        // Deep architectural cooling louver slots inside the recessed trench
        for (vy = [36.0 : 4.6 : 78.0]) {
            translate([ox + 74.0, oy + vy, total_h - roof_t - 1.0])
                cube([42.0, 2.2, roof_t + 2.0]);
        }

        // 2. SIGNATURE TWIN DIP-40 SILICON SHOWCASE WINDOW (W65C02S + Z84C00 + Amber/Cyan LEDs!)
        translate([ox + 8.0, oy + 7.0, total_h - roof_t - 1.0])
            cbox(51.5, 57.0, roof_t + 2.0, 1.4);
        // 45-degree chamfered viewing rim around window
        hull() {
            translate([ox + 8.0, oy + 7.0, total_h - 1.3]) cbox(51.5, 57.0, 0.1, 1.4);
            translate([ox + 6.5, oy + 5.5, total_h + 0.2]) cbox(54.5, 60.0, 0.1, 1.8);
        }
        // Inner 1.5mm clear acrylic snap-in rebate on underside of roof
        translate([ox + 6.2, oy + 5.2, total_h - roof_t - 0.1])
            cbox(55.1, 60.6, 1.3, 1.6);

        // 3. CLASSIC 1985 RECESSED FRONT CONTROL BAY (RESET / PAIR / BOOT)
        translate([ox + 66.5, oy + 2.0, total_h - 1.2])
            cbox(35.0, 9.2, 2.0, 0.8);
        // Square-chamfered retro button apertures (RESET X=71, PAIR X=82, BOOT X=96.5)
        translate([ox + 71.0 - 2.7, oy + 6.2 - 2.7, total_h - roof_t - 1.0]) cbox(5.4, 5.4, roof_t + 2.0, 0.6);
        translate([ox + 82.0 - 2.7, oy + 6.2 - 2.7, total_h - roof_t - 1.0]) cbox(5.4, 5.4, roof_t + 2.0, 0.6);
        translate([ox + 96.5, oy + 6.2, total_h - roof_t - 1.0]) cylinder(d = 3.2, h = roof_t + 2.0);

        // 3B. FRONT-FASCIA HORIZONTAL LED LENS APERTURES (Visible from across the room!)
        //   D3 (65C02 Amber) @ PCB X=23.2, Y=3.2
        //   D4 (Z80 Cyan)    @ PCB X=49.8, Y=3.2
        //   D2 (BT Blue)     @ PCB X=89.0, Y=5.8
        // Recessed horizontal dark-shadow bezel + through-window @ Z = 16.5..18.9 mm
        for (lx = [23.2, 49.8, 89.0]) {
            // Crisp outer chamfered bezel surround on front vertical face
            translate([ox + lx - 3.3, -0.3, 15.8]) cube([6.6, 1.0, 3.8]);
            // Through-channel for 90-degree TIR light pipe into interior
            translate([ox + lx - 2.4, -0.5, 16.5]) cube([4.8, deck_overhang + wall + 4.0, 2.4]);
        }

        // Rear-left PWR (D1) & USB-H (D5) top indicator viewports
        translate([ox + 10.5, oy + 74.8, total_h - roof_t - 1.0]) cylinder(d = 2.4, h = roof_t + 2.0);
        translate([ox + 33.6, oy + 73.8, total_h - roof_t - 1.0]) cylinder(d = 2.4, h = roof_t + 2.0);

        // 4. FRONT RACING STRIPE INLAY CHANNEL (holds snap-in crimson trim strip!)
        translate([bevel + 1.0, -0.2, total_h - bevel - 4.2])
            cube([deck_w - 2 * (bevel + 1.0), 1.4, 2.4]);
        // Top accent stripe channel along front deck
        translate([ox + 66.5, oy + 14.5, total_h - 0.9])
            cube([58.0, 2.0, 1.2]);

        // 5. MID-1980s ARCHITECTURAL TYPOGRAPHY
        translate([ox + 95.5, oy + 24.5, total_h - 0.7])
            linear_extrude(height = 1.0)
                text("JOKI", size = 7.4, font = "Helvetica:style=Bold", halign = "center", valign = "center");
        translate([ox + 95.5, oy + 18.8, total_h - 0.6])
            linear_extrude(height = 0.9)
                text("ENTERTAINMENT SYSTEM", size = 2.65, font = "Helvetica:style=Bold", halign = "center", valign = "center");
        translate([ox + 20.5, oy + 70.5, total_h - 0.6])
            linear_extrude(height = 0.9)
                text("65C02", size = 3.0, font = "Helvetica:style=Bold", halign = "center", valign = "center");
        translate([ox + 47.0, oy + 70.5, total_h - 0.6])
            linear_extrude(height = 0.9)
                text("Z80", size = 3.0, font = "Helvetica:style=Bold", halign = "center", valign = "center");

        // Recessed side grip grooves (classic Atari/NES horizontal fluting!)
        for (gz = [split_z + 3.2, split_z + 6.2]) {
            translate([-0.2, deck_overhang + 12.0, gz]) cube([1.0, plinth_h - 24.0, 1.2]);
            translate([deck_w - 0.8, deck_overhang + 12.0, gz]) cube([1.0, plinth_h - 24.0, 1.2]);
        }

        rear_port_cutouts();
        front_port_cutouts();
    }
}

// Separate snap-in 1985 Crimson Red racing stripe trim (print flat in red PLA!)
module console_trim() {
    // Front racing stripe bar
    translate([bevel + 1.2, 0.0, total_h - bevel - 4.0])
        cube([deck_w - 2 * (bevel + 1.2), 1.3, 2.0]);
    // Top-deck crimson pinstripe below "ENTERTAINMENT SYSTEM"
    translate([ox + 66.7, oy + 14.7, total_h - 0.8])
        cube([57.6, 1.6, 1.0]);
}

// Snap-in 90-degree 45°-TIR optical light pipe for a single front-edge SMD LED
module tir_light_pipe(lx, ly, lens_w = 4.4, lens_h = 2.1, z_lens = 16.65) {
    z_pickup = oz + pcb_t + 1.1; // 0.3mm clear above 0.8mm-tall 0603 LED
    y_led = oy + ly;
    // Vertical pickup column directly over SMD LED + 45-deg TIR prism top + forward lens bar
    union() {
        // Horizontal lens extending proud (+0.3mm) out front fascia at Y=-0.3
        translate([ox + lx - lens_w / 2, -0.3, z_lens])
            cube([lens_w, y_led + 0.3, lens_h]);
        // Vertical collector leg directly above LED, chamfered at 45° on rear top corner for TIR
        difference() {
            translate([ox + lx - 1.4, y_led - 1.4, z_pickup])
                cube([2.8, 2.8, (z_lens + lens_h) - z_pickup]);
            // 45-degree Total Internal Reflection (TIR) mirror facet bouncing light straight forward!
            translate([ox + lx - 2.0, y_led + 1.4, z_lens])
                rotate([45, 0, 0])
                    cube([4.0, 5.0, 5.0]);
        }
    }
}

module console_lightpipes(single_piece = true) {
    // D3 (65C02 Amber @ 23.2, 3.2), D4 (Z80 Cyan @ 49.8, 3.2), D2 (BT Blue @ 89.0, 5.8)
    tir_light_pipe(23.2, 3.2);
    tir_light_pipe(49.8, 3.2);
    tir_light_pipe(89.0, 5.8);
    if (single_piece) {
        // Slim opaque/recessed alignment spine tying all 3 pipes for easy drop-in assembly
        translate([ox + 23.2, oy + 1.6, 14.2])
            cube([89.0 - 23.2, 1.4, 1.4]);
    }
}

if (PART == "bottom") {
    console_bottom();
} else if (PART == "top") {
    translate([0, deck_h, total_h]) rotate([180, 0, 0]) console_top();
} else if (PART == "trim") {
    // Flat print orientation for crimson trim strips
    cube([deck_w - 2 * (bevel + 1.2), 2.0, 1.3]);
    translate([0, 6.0, 0]) cube([57.6, 1.6, 1.0]);
} else if (PART == "lightpipes") {
    // Print flat on side for crystal-clear optical light transmission!
    rotate([-90, 0, 0]) console_lightpipes(true);
} else {
    color([0.20, 0.21, 0.23]) console_bottom(); // NES Charcoal lower plinth
    color([0.78, 0.77, 0.74]) console_top();    // 1985 NES Warm Light Gray upper deck
    color([0.82, 0.14, 0.16]) console_trim();   // Classic Crimson Racing Stripe!
    // Illuminated front-fascia LED lenses (65C02 Amber, Z80 Cyan, BT Blue!)
    color([1.00, 0.68, 0.08]) tir_light_pipe(23.2, 3.2);
    color([0.08, 0.85, 0.96]) tir_light_pipe(49.8, 3.2);
    color([0.16, 0.48, 1.00]) tir_light_pipe(89.0, 5.8);
}
