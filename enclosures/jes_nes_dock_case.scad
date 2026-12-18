// ============================================================================
// JES NES 72-Pin USB-C Cartridge Reader Dock — 1985 NES-001 Retro Shell
// Stepped dark charcoal plinth + warm retro-gray chamfered upper deck +
// swept angular cartridge buttresses + recessed NES louver trench + crimson stripe.
//
// Exact PCB alignment: hardware/cart_dock_nes/build_nes_dock_pcb.py (124 x 68 mm)
//   - 4x M3 mounts: (4.8,63.2), (119.2,63.2), (4.8,4.8), (119.2,4.8)
//   - J_NES 72-pin 2.50mm slot center: X=62.0, Y=17.0
//   - Rear: J_USB(62.0), SW1 BOOTSEL(23.0,61.2)
//   - Front: D1/D2/D3 LEDs (16.5, 24.0, 31.5 @ Y=5.0), SW2 READ/EJECT (108.0, 5.8)
// ============================================================================

PART = "assembly";
$fn = 36;

pcb_w = 124.0;
pcb_h = 68.0;
pcb_t = 1.6;
clr   = 0.45;
wall  = 2.6;
floor_t = 2.4;
standoff_h = 4.6;

plinth_w = pcb_w + 2 * (wall + clr);        // 130.1 mm
plinth_h = pcb_h + 2 * (wall + clr);        // 74.1 mm
deck_overhang = 2.2;                         // classic 1985 stepped plinth!
deck_w = plinth_w + 2 * deck_overhang;       // 134.5 mm
deck_h = plinth_h + 2 * deck_overhang;       // 78.5 mm

split_z  = floor_t + standoff_h + pcb_t + 2.4; // 11.0 mm
total_h  = floor_t + standoff_h + 15.6;         // 22.6 mm (flush with J_NES top shoulders)
roof_t   = 2.6;
bevel    = 2.0;
shroud_h = 18.0;

ox = deck_overhang + wall + clr;
oy = deck_overhang + wall + clr;
oz = floor_t + standoff_h;

m3_holes = [
    [4.8,   63.2],
    [119.2, 63.2],
    [4.8,   4.8],
    [119.2, 4.8]
];

slot_cx = ox + 62.0;
slot_cy = oy + 17.0;

module cbox(w, d, h, ch = 1.5) {
    linear_extrude(height = h)
        polygon([
            [ch, 0], [w - ch, 0],
            [w, ch], [w, d - ch],
            [w - ch, d], [ch, d],
            [0, d - ch], [0, ch]
        ]);
}

module beveled_deck(w, d, h, ch = 1.8, top_b = 2.0) {
    hull() {
        cbox(w, d, h - top_b, ch);
        translate([top_b, top_b, h - 0.01])
            cbox(w - 2 * top_b, d - 2 * top_b, 0.01, max(0.8, ch - 0.4));
    }
}

module rear_usb_cutout() {
    z_top = oz + pcb_t;
    translate([ox + 62.0 - 5.8, deck_h - deck_overhang - wall - 4.0, z_top - 0.8])
        cube([11.6, deck_overhang + wall + 8.0, 5.8]);
}

module nes_dock_bottom() {
    px = deck_overhang;
    py = deck_overhang;
    difference() {
        union() {
            translate([px, py, 0]) {
                difference() {
                    cbox(plinth_w, plinth_h, split_z, 1.5);
                    translate([wall, wall, floor_t])
                        cbox(plinth_w - 2 * wall, plinth_h - 2 * wall, split_z + 1.0, 1.0);
                }
                difference() {
                    translate([wall - 1.1, wall - 1.1, split_z - 0.1])
                        cbox(plinth_w - 2 * (wall - 1.1), plinth_h - 2 * (wall - 1.1), 1.6, 1.2);
                    translate([wall, wall, split_z - 0.2])
                        cbox(plinth_w - 2 * wall, plinth_h - 2 * wall, 2.0, 1.0);
                }
            }
            for (p = m3_holes) {
                translate([ox + p[0], oy + p[1], floor_t - 0.1]) cylinder(d = 6.6, h = standoff_h + 0.1);
            }
            // Twin reinforcement beams directly under the 72-pin insertion force axis
            translate([slot_cx - 46.0, slot_cy - 6.8, floor_t]) cube([92.0, 2.2, standoff_h]);
            translate([slot_cx - 46.0, slot_cy + 4.6, floor_t]) cube([92.0, 2.2, standoff_h]);
        }

        for (p = m3_holes) {
            translate([ox + p[0], oy + p[1], -0.5]) cylinder(d = 3.2, h = floor_t + standoff_h + 2.0);
            translate([ox + p[0], oy + p[1], -0.1]) cylinder(d = 6.2, h = 1.5);
        }
        for (fx = [px + 12, px + plinth_w - 12], fy = [py + 12, py + plinth_h - 12]) {
            translate([fx, fy, -0.1]) cylinder(d = 10.2, h = 0.9);
        }
        rear_usb_cutout();
    }
}

// Swept 1985 trapezoidal backrest & angular side buttresses for NES cartridges
module nes_swept_cradle() {
    well_w = 121.4;
    well_d = 18.2;
    back_t = 3.0;
    side_t = 2.4;
    y_back = slot_cy + well_d / 2;
    y_front = slot_cy - well_d / 2;

    // Angled rear backrest (tapers slightly backward like a 1985 desk console tower!)
    hull() {
        translate([slot_cx - (well_w / 2 + side_t), y_back, total_h - 0.5])
            cube([well_w + 2 * side_t, back_t + 3.0, 0.5]);
        translate([slot_cx - (well_w / 2 + side_t), y_back, total_h + shroud_h - 0.5])
            cube([well_w + 2 * side_t, back_t, 0.5]);
    }

    // Left & Right 45-degree swept angular side cheeks (zero overhangs, iconic 80s profile!)
    for (sx = [-1, 1]) {
        x0 = (sx < 0) ? (slot_cx - well_w / 2 - side_t) : (slot_cx + well_w / 2);
        hull() {
            translate([x0, y_front + 2.0, total_h - 0.5])
                cube([side_t, (y_back + back_t) - (y_front + 2.0), 0.5]);
            translate([x0, y_front + 9.5, total_h + shroud_h - 0.5])
                cube([side_t, (y_back + back_t) - (y_front + 9.5), 0.5]);
        }
    }
}

module nes_dock_top() {
    upper_h = total_h - split_z;
    difference() {
        union() {
            translate([0, 0, split_z]) {
                difference() {
                    beveled_deck(deck_w, deck_h, upper_h, 1.8, bevel);
                    translate([deck_overhang + wall, deck_overhang + wall, -0.5])
                        cbox(plinth_w - 2 * wall, plinth_h - 2 * wall, upper_h - roof_t + 0.5, 1.0);
                    translate([deck_overhang - 0.15, deck_overhang - 0.15, -0.1])
                        cbox(plinth_w + 0.3, plinth_h + 0.3, 1.8, 1.5);
                }
            }
            nes_swept_cradle();
            for (p = m3_holes) {
                translate([ox + p[0], oy + p[1], oz + pcb_t + 0.3])
                    cylinder(d = 6.4, h = total_h - (oz + pcb_t + 0.3) - 1.2);
            }
        }

        // Through-opening in deck for 72-pin vertical slot (98.0 x 10.8 mm)
        translate([slot_cx - 49.0, slot_cy - 5.4, total_h - roof_t - 1.0])
            cbox(98.0, 10.8, roof_t + 2.0, 0.8);

        for (p = m3_holes) {
            translate([ox + p[0], oy + p[1], oz + pcb_t]) cylinder(d = 2.8, h = 9.0);
        }

        // FRONT-FASCIA 3-BAR LED LENS APERTURES (Visible straight from the front!)
        //   D1 (PWR Green @ 16.5, 5.0), D2 (CART Cyan @ 24.0, 5.0), D3 (ERR Red @ 31.5, 5.0)
        // Recessed horizontal front bezel + through-slots for 90-deg TIR light pipes @ Z=12.8..15.0 mm
        translate([ox + 13.0, -0.3, 12.1]) cube([22.0, 1.0, 3.6]);
        for (lx = [16.5, 24.0, 31.5]) {
            translate([ox + lx - 1.8, -0.5, 12.8]) cube([3.6, deck_overhang + wall + 5.0, 2.2]);
        }

        // Recessed front-right square NES button pocket for READ/EJECT (X=108.0, Y=5.8)
        translate([ox + 108.0 - 4.4, oy + 5.8 - 3.6, total_h - 1.0]) cbox(8.8, 7.2, 1.5, 0.6);
        translate([ox + 108.0 - 2.7, oy + 5.8 - 2.7, total_h - roof_t - 1.0]) cbox(5.4, 5.4, roof_t + 2.0, 0.6);

        // Rear BOOTSEL pinhole (X=23.0, Y=61.2)
        translate([ox + 23.0, oy + 61.2, total_h - roof_t - 1.0]) cylinder(d = 3.2, h = roof_t + 2.0);

        // Classic NES rear-right recessed louver groove band
        for (vy = [38.0 : 4.2 : 60.0]) {
            translate([ox + 88.0, oy + vy, total_h - 1.1]) cube([28.0, 1.8, 1.5]);
        }

        // Front crimson racing stripe channel
        translate([bevel + 1.0, -0.2, total_h - bevel - 3.6])
            cube([deck_w - 2 * (bevel + 1.0), 1.4, 2.2]);

        // Retro 1985 typography on rear-left deck
        translate([ox + 48.0, oy + 51.0, total_h - 0.7])
            linear_extrude(height = 1.0)
                text("JES · NES", size = 6.2, font = "Helvetica:style=Bold", halign = "center", valign = "center");
        translate([ox + 48.0, oy + 42.5, total_h - 0.6])
            linear_extrude(height = 0.9)
                text("72-PIN CARTRIDGE DECK", size = 2.6, font = "Helvetica:style=Bold", halign = "center", valign = "center");

        rear_usb_cutout();
    }
}

module nes_dock_trim() {
    translate([bevel + 1.2, 0.0, total_h - bevel - 3.4])
        cube([deck_w - 2 * (bevel + 1.2), 1.3, 1.8]);
}

module nes_tir_pipe(lx) {
    z_pickup = oz + pcb_t + 1.1; // 0.3mm above 0603 LED
    z_lens   = 12.95;
    lens_h   = 1.9;
    lens_w   = 3.3;
    y_led    = oy + 5.0;
    union() {
        translate([ox + lx - lens_w / 2, -0.3, z_lens])
            cube([lens_w, y_led + 0.3, lens_h]);
        difference() {
            translate([ox + lx - 1.2, y_led - 1.2, z_pickup])
                cube([2.4, 2.4, (z_lens + lens_h) - z_pickup]);
            translate([ox + lx - 1.8, y_led + 1.2, z_lens])
                rotate([45, 0, 0])
                    cube([3.6, 4.5, 4.5]);
        }
    }
}

module nes_dock_lightpipes() {
    for (lx = [16.5, 24.0, 31.5]) nes_tir_pipe(lx);
    // Internal comb spine joining all 3 pipes into a single drop-in clear print
    translate([ox + 16.5, oy + 2.2, 11.4]) cube([15.0, 1.2, 1.2]);
}

if (PART == "bottom") {
    nes_dock_bottom();
} else if (PART == "top") {
    nes_dock_top();
} else if (PART == "trim") {
    cube([deck_w - 2 * (bevel + 1.2), 1.8, 1.3]);
} else if (PART == "lightpipes") {
    rotate([-90, 0, 0]) nes_dock_lightpipes();
} else {
    color([0.20, 0.21, 0.23]) nes_dock_bottom(); // NES Charcoal plinth
    color([0.78, 0.77, 0.74]) nes_dock_top();    // 1985 NES Warm Light Gray deck
    color([0.82, 0.14, 0.16]) nes_dock_trim();   // Classic Crimson pinstripe!
    // Glowing front-fascia LEDs: PWR (Green), CART (Cyan), ERR (Red)
    color([0.12, 0.90, 0.28]) nes_tir_pipe(16.5);
    color([0.08, 0.85, 0.96]) nes_tir_pipe(24.0);
    color([0.96, 0.18, 0.16]) nes_tir_pipe(31.5);
}
