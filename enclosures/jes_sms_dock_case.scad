// ============================================================================
// JES-DS50 Rev 0.6 — SMS 50-Pin USB-C Cartridge Reader Dock (1986 Master System Mk1)
// Iconic angular matte-black body + stepped graphite plinth + bold crimson
// accent bars + full-depth 110.6 x 18.2 mm symmetric recessed SMS cartridge chute well
// (down to Z=12.1mm, Z_underside=10.8mm clearing all SMD components cleanly) +
// low-profile KSC221J SW2 pocket & captive READ/EJECT button plunger + retained 45°-TIR lightpipes.
//
// Exact PCB alignment: hardware/cart_dock_sms/build_sms_dock_pcb.py (110 x 66 mm)
//   - 4x M3 mounts: (4.8,61.2), (105.2,61.2), (4.8,4.8), (105.2,4.8)
//   - J_SMS 50-pin 2.54mm slot (Sullins EBC25DCWN, Pin 1/2 RIGHT, Pin 49/50 LEFT): X=55.0, Y=17.0
//   - Rear (3.10mm PCB-edge USB-C): J_USB(55.0), SW1 BOOTSEL(17.5,59.2)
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

plinth_w = pcb_w + 2 * (wall + clr);            // 116.1 mm
plinth_h = pcb_h + 2 * (wall + clr);            // 72.1 mm
deck_overhang = 2.8;
deck_w = plinth_w + 2 * deck_overhang;          // 121.7 mm
deck_h = plinth_h + 2 * deck_overhang;          // 77.7 mm

oz        = floor_t + standoff_h;               // 7.0 mm
z_pcb_top = oz + pcb_t;                         // 8.6 mm (fixed +1.6mm pcb_t!)
split_z   = z_pcb_top + 2.4;                    // 11.0 mm
total_h   = z_pcb_top + 15.6;                   // 24.2 mm (clears Sullins EBC25DCWN top @ Z=24.09mm!)
roof_t    = 3.0;
bevel     = 2.2;

// Full-depth symmetric Sega Master System cartridge chute well (>= 110.5 x 18.0 mm down to Z=12.10 mm, Z_underside=10.80 mm!)
well_w       = 110.6;
well_d       = 18.4;
z_well_floor = 12.10;

ox = deck_overhang + wall + clr;                // 5.85 mm
oy = deck_overhang + wall + clr;                // 5.85 mm

m3_holes = [
    [4.8,   61.2],
    [105.2, 61.2],
    [4.8,   4.8],
    [105.2, 4.8]
];

slot_cx = ox + 55.0;                            // 60.85 mm
slot_cy = oy + 17.0;                            // 22.85 mm
well_x0 = slot_cx - well_w / 2;                 // 5.55 mm
well_y0 = oy + 7.80;                            // 13.65 mm (9.20mm front / 9.20mm rear = 18.40mm 100% symmetric SMS well!)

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

// Generous rear USB-C cable overmold pocket (0.60mm <= 0.80mm setback, 14.6 x 9.0 mm, zero bottom-lip collision!)
module rear_usb_cutout() {
    cx      = ox + 55.0;
    z_usb_c = z_pcb_top + 1.60;                 // 10.20 mm USB-C tongue centerline
    y_lip   = oy + pcb_h + 0.62;                // 72.47 mm (3.10mm PCB-edge GCT USB4105 mating lip)
    y_pock  = y_lip + 0.60;                     // 73.07 mm (0.60 mm setback!)
    translate([cx - 5.1, oy + pcb_h - 2.0, z_usb_c - 2.2])
        cube([10.2, (deck_h - (oy + pcb_h)) + 3.0, 4.4]);
    hull() {
        translate([cx - 7.3, y_pock, z_usb_c - 4.5])
            cube([14.6, (deck_h - y_pock) + 1.0, 9.0]);
        translate([cx - 7.9, deck_h - 0.2, z_usb_c - 5.1])
            cube([15.8, 1.2, 10.2]);
    }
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
                    translate([wall - 1.2, wall - 1.2, split_z - 0.1])
                        cbox(plinth_w - 2 * (wall - 1.2), plinth_h - 2 * (wall - 1.2), 1.1, 1.2);
                    translate([wall, wall, split_z - 0.2])
                        cbox(plinth_w - 2 * wall, plinth_h - 2 * wall, 1.4, 1.0);
                }
            }
            for (p = m3_holes) {
                translate([ox + p[0], oy + p[1], floor_t - 0.1]) cylinder(d = 6.6, h = standoff_h + 0.1);
            }
            // Twin reinforcement ribs clearing Sullins EBC25DCWN 3.18mm PC dip-solder tails (1.58mm below PCB vs 4.60mm standoffs = 3.02mm floor clearance!)
            translate([slot_cx - 34.0, slot_cy - 6.6, floor_t]) cube([68.0, 2.2, standoff_h]);
            translate([slot_cx - 34.0, slot_cy + 4.4, floor_t]) cube([68.0, 2.2, standoff_h]);
        }

        // Notch left/right inner registration tongue locally alongside the deep cartridge chute tub
        translate([0, well_y0 - 1.6, split_z])
            cube([deck_w, well_d + 3.4, 2.0]);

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

module sms_dock_top() {
    upper_h = total_h - split_z;
    reb_in  = wall - 1.35;                      // Closed exterior seam step (0.00mm gap!)
    difference() {
        union() {
            translate([0, 0, split_z]) {
                difference() {
                    beveled_deck(deck_w, deck_h, upper_h, 2.2, bevel);
                    translate([deck_overhang + wall, deck_overhang + wall, -0.5])
                        cbox(plinth_w - 2 * wall, plinth_h - 2 * wall, upper_h - roof_t + 0.5, 1.0);
                    translate([deck_overhang + reb_in, deck_overhang + reb_in, -0.1])
                        cbox(plinth_w - 2 * reb_in, plinth_h - 2 * reb_in, 1.25, 1.2);
                }
            }
            // Integral deep cartridge chute floor (Z=10.80..12.30, +2.20mm above PCB top Z=8.60!)
            // + upper chute sidewalls (Z=12.05..21.70, merging solidly into outer upper deck walls!)
            translate([deck_overhang + wall + 0.15, well_y0 - 1.0, z_well_floor - 1.30])
                cbox(deck_w - 2 * (deck_overhang + wall + 0.15), well_d + 2.4, 1.50, 1.0);
            // Joins both ends of the chute floor to the outer walls, 1.0 mm thick (Z=11.10..12.10). Without it the
            // floor ends exactly at the well and only touches the wall over 0.05 mm. Stays 0.10 mm above the bottom part.
            translate([deck_overhang + 1.20, well_y0 - 1.0, split_z + 0.10])
                cube([deck_w - 2 * (deck_overhang + 1.20), well_d + 2.4, 1.10]);
            translate([well_x0 - 1.15, well_y0 - 1.0, z_well_floor - 0.05])
                cbox(well_w + 2.30, well_d + 2.4, (total_h - roof_t + 0.5) - (z_well_floor - 0.05), 1.0);

            // Captive button plunger guide chimney for SW2 (X=94.0, Y_bore=4.30 / Y_SW2=5.80)
            translate([ox + 94.0 - 4.1, deck_overhang + wall + 0.10, z_well_floor + 0.55])
                cbox(8.2, (well_y0 - 0.10) - (deck_overhang + wall + 0.10), (total_h - roof_t + 0.4) - (z_well_floor + 0.55), 0.7);

            for (p = m3_holes) {
                translate([ox + p[0], oy + p[1], z_pcb_top + 0.3])
                    cylinder(d = 6.4, h = total_h - (z_pcb_top + 0.3) - 1.2);
            }
        }

        // FULL-DEPTH SYMMETRIC RECESSED SMS CARTRIDGE CHUTE WELL (110.6 x 18.4 mm clear down to Z = 12.10 mm!)
        translate([well_x0, well_y0, z_well_floor])
            cbox(well_w, well_d, total_h - z_well_floor + 1.0, 0.45);
        // Smooth 45-deg top entry lead-in chamfer around cartridge chute mouth
        hull() {
            translate([well_x0, well_y0, total_h - 0.65])
                cbox(well_w, well_d, 0.1, 0.45);
            translate([well_x0 - 0.65, well_y0 - 0.65, total_h + 0.1])
                cbox(well_w + 1.3, well_d + 1.3, 0.1, 0.75);
        }

        // Through-opening in chute floor for Sullins EBC25DCWN 50-pin card-edge connector (73.0 x 11.8 mm).
        // The body is up to 70.48 x 9.40 mm (70.10 +/- 0.38 long); the rest is for print tolerance and a board
        // that sits slightly off centre.
        translate([slot_cx - 36.5, slot_cy - 5.9, z_well_floor - 2.5])
            cbox(73.0, 11.8, 4.0, 0.8);

        for (p = m3_holes) {
            translate([ox + p[0], oy + p[1], z_pcb_top])
                cylinder(d = 2.8, h = (p[1] < 10.0) ? 2.85 : 11.0);
        }

        // Underside clearance pocket for low-profile SW2 (C&K KSC221J LFS, 3.50mm -> Z_top=12.10mm, pocket ceiling Z=12.65mm = +0.55mm!)
        translate([ox + 94.0 - 4.2, oy + 5.8 - 3.7, z_pcb_top - 0.25])
            cbox(8.4, 7.4, (z_well_floor + 0.55) - (z_pcb_top - 0.25), 0.6);

        // FRONT-FASCIA 3-BAR LED APERTURES + POSITIVE INTERNAL RETENTION POCKETS
        for (lx = [13.0, 20.0, 27.0]) {
            translate([ox + lx - 1.8, -0.5, 13.3]) cube([3.6, deck_overhang + wall + 1.0, 2.2]);
            translate([ox + lx - 2.6, deck_overhang + wall - 0.1, 13.25])
                cube([5.2, 1.9, 2.3]);
        }
        translate([ox + 11.5, oy - 0.25, 13.25])
            cube([17.0, 1.5, 2.3]);

        // Recessed front-right READ/EJECT button bay + guide bore + captive flange chamber (X=94.0, Y_bore=4.30, Y_SW2=5.80; 1.20mm solid chute wall!)
        translate([ox + 94.0 - 3.8, oy + 1.90, total_h - 0.9]) cbox(7.6, 4.8, 1.5, 0.6);
        translate([ox + 94.0 - 2.4, oy + 2.50, total_h - roof_t - 0.7]) cbox(4.8, 3.6, roof_t + 1.7, 0.45);
        translate([ox + 94.0 - 3.2, oy + 1.60, z_well_floor + 0.45]) cbox(6.4, 5.0, (total_h - roof_t - 0.2) - (z_well_floor + 0.45), 0.55);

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
        translate([ox + 42.0, oy + 49.0, total_h - 0.7])
            linear_extrude(height = 1.0)
                offset(r = -0.22)
                    text("SMS", size = 11.2, spacing = 1.15, font = "Helvetica:style=Bold", halign = "center", valign = "center");

        rear_usb_cutout();
    }
}

module sms_dock_trim() {
    translate([bevel + 1.2, 0.0, total_h - bevel - 3.4])
        cube([deck_w - 2 * (bevel + 1.2), 1.3, 2.0]);
    translate([ox + 16.2, oy + 35.7, total_h - 0.8])
        cube([51.6, 1.4, 1.0]);
}

// Captive flanged READ/EJECT button plunger for low-profile SW2 (C&K KSC221J LFS, 3.50mm -> Z_top = 12.10mm)
module sms_dock_button() {
    z_base = z_pcb_top + 4.05;                  // 12.65 mm (+0.55 mm static Z-clearance above 12.10 mm SW2 top!)
    z_flg0 = 19.30;
    z_flg1 = 20.65;                             // 0.35 mm below Z=21.00 mm flange chamber ceiling
    z_cap  = total_h + 0.25;                    // 24.45 mm (+1.15 mm proud of Z=23.30 mm button bay)
    cx = ox + 94.0;
    union() {
        // Lower stem extending over SW2 dead-center at Y_pcb=5.80 inside the 1.60..6.60mm chamber (1.55mm behind well_y0=oy+7.80!)
        translate([cx - 2.20, oy + 2.55, z_base])
            cbox(4.4, 3.70, z_flg0 - z_base + 0.1, 0.4);
        // Captive retention flange (5.8 x 4.50 x 1.35 mm inside 6.4 x 5.0 mm chamber; non-coplanar with stem!)
        translate([cx - 2.90, oy + 1.85, z_flg0])
            cbox(5.8, 4.50, z_flg1 - z_flg0, 0.5);
        // Sliding upper tactile cap (4.3 x 3.1 mm inside 4.8 x 3.6 mm guide bore = 0.25mm/side clearance)
        hull() {
            translate([cx - 2.15, oy + 2.75, z_flg1 - 0.1])
                cbox(4.3, 3.10, (z_cap - (z_flg1 - 0.1)) - 0.28, 0.4);
            translate([cx - 2.15 + 0.28, oy + 2.75 + 0.28, z_cap - 0.01])
                cbox(4.3 - 0.56, 3.10 - 0.56, 0.01, 0.3);
        }
    }
}

module sms_tir_pipe(lx) {
    z_pickup  = z_pcb_top + 1.35;               // 9.95 mm (>= +0.55 mm clearance above 0603 LED!)
    z_lens    = 13.45;
    lens_h    = 1.90;                           // Z_top = 15.35 mm coplanar datum!
    lens_w    = 3.30;
    y_led     = oy + 5.0;
    y_wall_in = deck_overhang + wall + 0.15;
    union() {
        translate([ox + lx - lens_w / 2, -0.3, z_lens])
            cube([lens_w, y_led + 0.3, lens_h]);
        translate([ox + lx - (lens_w + 1.5) / 2, y_wall_in, z_lens])
            cube([lens_w + 1.5, 1.2, lens_h]);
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
    translate([ox + 13.0, oy - 0.05, 13.45]) cube([14.0, 1.15, 1.90]);
}

if (PART == "bottom") {
    sms_dock_bottom();
} else if (PART == "top") {
    // Flipped 100% flat onto Z = 0.000 top deck plane for clean support-free FDM printing!
    translate([0, deck_h, total_h]) rotate([180, 0, 0]) sms_dock_top();
} else if (PART == "trim") {
    cube([deck_w - 2 * (bevel + 1.2), 2.0, 1.3]);
    translate([0, 6.0, 0]) cube([51.6, 1.4, 1.0]);
} else if (PART == "lightpipes") {
    translate([0, 18.0, 15.35]) rotate([180, 0, 0]) sms_dock_lightpipes();
} else if (PART == "buttons") {
    translate([-(ox + 94.0) + 5.0, -(oy + 4.30) + 5.0, -(z_pcb_top + 4.05)]) sms_dock_button();
} else {
    color([0.14, 0.14, 0.16]) sms_dock_bottom();
    color([0.22, 0.23, 0.26]) sms_dock_top();
    color([0.84, 0.12, 0.16]) sms_dock_trim();
    color([0.84, 0.12, 0.16]) sms_dock_button();
    color([0.12, 0.90, 0.28]) sms_tir_pipe(13.0);
    color([0.16, 0.56, 1.00]) sms_tir_pipe(20.0);
    color([0.96, 0.18, 0.16]) sms_tir_pipe(27.0);
}
