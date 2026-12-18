// ============================================================================
// JES SMS 50-Pin USB-C Cartridge Reader Dock — 1986 Sega Master System Mk1 Shell
// Iconic angular matte-black body + stepped graphite plinth + bold crimson
// diagonal-chamfer accent bar + swept angular SMS cartridge buttresses +
// signature SMS Mk1 geometric vent ribs & grid typography.
//
// Exact PCB alignment: hardware/cart_dock_sms/build_sms_dock_pcb.py (110 x 66 mm)
//   - 4x M3 mounts: (4.8,61.2), (105.2,61.2), (4.8,4.8), (105.2,4.8)
//   - J_SMS 50-pin 2.54mm slot center: X=55.0, Y=17.0
//   - Rear: J_USB(55.0), SW1 BOOTSEL(17.5,59.2)
//   - Front: D1/D2/D3 LEDs (13.0, 20.0, 27.0 @ Y=5.0), SW2 READ/EJECT (94.0, 5.8)
// ============================================================================

PART = "assembly";
$fn = 36;

pcb_w = 110.0;
pcb_h = 66.0;
pcb_t = 1.6;
clr   = 0.45;
wall  = 2.6;
floor_t = 2.4;
standoff_h = 4.6;

plinth_w = pcb_w + 2 * (wall + clr);        // 116.1 mm
plinth_h = pcb_h + 2 * (wall + clr);        // 72.1 mm
deck_overhang = 2.2;
deck_w = plinth_w + 2 * deck_overhang;       // 120.5 mm
deck_h = plinth_h + 2 * deck_overhang;       // 76.5 mm

split_z  = floor_t + standoff_h + pcb_t + 2.4; // 11.0 mm
total_h  = floor_t + standoff_h + 15.6;         // 22.6 mm
roof_t   = 2.6;
bevel    = 2.2;
shroud_h = 18.0;

ox = deck_overhang + wall + clr;
oy = deck_overhang + wall + clr;
oz = floor_t + standoff_h;

m3_holes = [
    [4.8,   61.2],
    [105.2, 61.2],
    [4.8,   4.8],
    [105.2, 4.8]
];

slot_cx = ox + 55.0;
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

module beveled_deck(w, d, h, ch = 2.2, top_b = 2.2) {
    hull() {
        cbox(w, d, h - top_b, ch);
        translate([top_b, top_b, h - 0.01])
            cbox(w - 2 * top_b, d - 2 * top_b, 0.01, max(0.8, ch - 0.4));
    }
}

module rear_usb_cutout() {
    z_top = oz + pcb_t;
    translate([ox + 55.0 - 5.8, deck_h - deck_overhang - wall - 4.0, z_top - 0.8])
        cube([11.6, deck_overhang + wall + 8.0, 5.8]);
}

module sms_dock_bottom() {
    px = deck_overhang;
    py = deck_overhang;
    difference() {
        union() {
            translate([px, py, 0]) {
                difference() {
                    cbox(plinth_w, plinth_h, split_z, 1.8);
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
            translate([slot_cx - 34.0, slot_cy - 6.6, floor_t]) cube([68.0, 2.2, standoff_h]);
            translate([slot_cx - 34.0, slot_cy + 4.4, floor_t]) cube([68.0, 2.2, standoff_h]);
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

// 1986 Sega Master System Mk1 angular wedge backrest + swept side cheeks!
module sms_swept_cradle() {
    well_w = 109.0;
    well_d = 17.2;
    back_t = 3.0;
    side_t = 2.4;
    y_back = slot_cy + well_d / 2;
    y_front = slot_cy - well_d / 2;

    // Futuristic 1986 angled backrest wedge (tapers sharply like SMS Mk1 hood!)
    hull() {
        translate([slot_cx - (well_w / 2 + side_t), y_back, total_h - 0.5])
            cube([well_w + 2 * side_t, back_t + 4.2, 0.5]);
        translate([slot_cx - (well_w / 2 + side_t), y_back, total_h + shroud_h - 0.5])
            cube([well_w + 2 * side_t, back_t, 0.5]);
    }
    for (sx = [-1, 1]) {
        x0 = (sx < 0) ? (slot_cx - well_w / 2 - side_t) : (slot_cx + well_w / 2);
        hull() {
            translate([x0, y_front + 2.0, total_h - 0.5])
                cube([side_t, (y_back + back_t) - (y_front + 2.0), 0.5]);
            translate([x0, y_front + 9.0, total_h + shroud_h - 0.5])
                cube([side_t, (y_back + back_t) - (y_front + 9.0), 0.5]);
        }
    }
}

module sms_dock_top() {
    upper_h = total_h - split_z;
    difference() {
        union() {
            translate([0, 0, split_z]) {
                difference() {
                    beveled_deck(deck_w, deck_h, upper_h, 2.2, bevel);
                    translate([deck_overhang + wall, deck_overhang + wall, -0.5])
                        cbox(plinth_w - 2 * wall, plinth_h - 2 * wall, upper_h - roof_t + 0.5, 1.0);
                    translate([deck_overhang - 0.15, deck_overhang - 0.15, -0.1])
                        cbox(plinth_w + 0.3, plinth_h + 0.3, 1.8, 1.8);
                }
            }
            sms_swept_cradle();
            for (p = m3_holes) {
                translate([ox + p[0], oy + p[1], oz + pcb_t + 0.3])
                    cylinder(d = 6.4, h = total_h - (oz + pcb_t + 0.3) - 1.2);
            }
        }

        // Through-opening in roof for 50-pin card-edge connector (72.0 x 10.2 mm)
        translate([slot_cx - 36.0, slot_cy - 5.1, total_h - roof_t - 1.0])
            cbox(72.0, 10.2, roof_t + 2.0, 0.8);

        for (p = m3_holes) {
            translate([ox + p[0], oy + p[1], oz + pcb_t]) cylinder(d = 2.8, h = 9.0);
        }

        // FRONT-FASCIA 3-BAR LED LENS APERTURES (Visible straight from the front!)
        //   D1 (PWR Green @ 13.0, 5.0), D2 (CART Cyan @ 20.0, 5.0), D3 (ERR Red @ 27.0, 5.0)
        translate([ox + 9.5, -0.3, 12.1]) cube([21.0, 1.0, 3.6]);
        for (lx = [13.0, 20.0, 27.0]) {
            translate([ox + lx - 1.8, -0.5, 12.8]) cube([3.6, deck_overhang + wall + 5.0, 2.2]);
        }

        // Recessed front-right SMS trapezoidal READ/EJECT button bay (X=94.0, Y=5.8)
        translate([ox + 94.0 - 4.4, oy + 5.8 - 3.6, total_h - 1.0]) cbox(8.8, 7.2, 1.5, 0.6);
        translate([ox + 94.0 - 2.7, oy + 5.8 - 2.7, total_h - roof_t - 1.0]) cbox(5.4, 5.4, roof_t + 2.0, 0.6);

        // Rear BOOTSEL pinhole (X=17.5, Y=59.2)
        translate([ox + 17.5, oy + 59.2, total_h - roof_t - 1.0]) cylinder(d = 3.2, h = roof_t + 2.0);

        // Signature SMS Mk1 angular rear-deck louver fins
        for (vy = [37.0 : 4.2 : 58.0]) {
            translate([ox + 76.0, oy + vy, total_h - 1.1]) cube([26.0, 1.8, 1.5]);
        }

        // Bold SMS Mk1 crimson front accent bar + top deck stripe channel
        translate([bevel + 1.0, -0.2, total_h - bevel - 3.6])
            cube([deck_w - 2 * (bevel + 1.0), 1.4, 2.4]);
        translate([ox + 16.0, oy + 35.5, total_h - 0.9])
            cube([52.0, 1.8, 1.2]);

        // Bold 1986 Master System style typography
        translate([ox + 42.0, oy + 50.0, total_h - 0.7])
            linear_extrude(height = 1.0)
                text("MASTER DOCK", size = 5.0, font = "Helvetica:style=Bold", halign = "center", valign = "center");
        translate([ox + 42.0, oy + 41.5, total_h - 0.6])
            linear_extrude(height = 0.9)
                text("JES · 50-PIN Z80 BUS", size = 2.6, font = "Helvetica:style=Bold", halign = "center", valign = "center");

        rear_usb_cutout();
    }
}

module sms_dock_trim() {
    translate([bevel + 1.2, 0.0, total_h - bevel - 3.4])
        cube([deck_w - 2 * (bevel + 1.2), 1.3, 2.0]);
    translate([ox + 16.2, oy + 35.7, total_h - 0.8])
        cube([51.6, 1.4, 1.0]);
}

module sms_tir_pipe(lx) {
    z_pickup = oz + pcb_t + 1.1;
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

module sms_dock_lightpipes() {
    for (lx = [13.0, 20.0, 27.0]) sms_tir_pipe(lx);
    translate([ox + 13.0, oy + 2.2, 11.4]) cube([14.0, 1.2, 1.2]);
}

if (PART == "bottom") {
    sms_dock_bottom();
} else if (PART == "top") {
    sms_dock_top();
} else if (PART == "trim") {
    cube([deck_w - 2 * (bevel + 1.2), 2.0, 1.3]);
    translate([0, 6.0, 0]) cube([51.6, 1.4, 1.0]);
} else if (PART == "lightpipes") {
    rotate([-90, 0, 0]) sms_dock_lightpipes();
} else {
    color([0.14, 0.14, 0.16]) sms_dock_bottom(); // Deep SMS graphite plinth
    color([0.22, 0.23, 0.26]) sms_dock_top();    // 1986 Sega Master System Mk1 matte black/charcoal deck!
    color([0.84, 0.12, 0.16]) sms_dock_trim();   // Iconic SMS Crimson Red stripe!
    // Glowing front-fascia LEDs: PWR (Green), CART (Cyan), ERR (Red)
    color([0.12, 0.90, 0.28]) sms_tir_pipe(13.0);
    color([0.08, 0.85, 0.96]) sms_tir_pipe(20.0);
    color([0.96, 0.18, 0.16]) sms_tir_pipe(27.0);
}
