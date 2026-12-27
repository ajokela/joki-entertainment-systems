// ============================================================================
// JES-DN72 Rev 0.6 — NES 72-Pin USB-C Cartridge Reader Dock (1985 NES-001 Shell)
// Stepped dark charcoal plinth + warm retro-gray chamfered upper deck +
// full-depth 122.2 x 21.4 mm symmetric recessed NES-001 cartridge chute well (down to Z=12.1mm,
// Z_underside=10.8mm clearing all SMD components cleanly) with an opening for the cartridge's rim,
// so that the cartridge goes all the way into the slot + low-profile KSC221J SW2 pocket &
// captive stepped READ/EJECT button plunger + retained 45°-TIR front lightpipes.
//
// Exact PCB alignment: hardware/cart_dock_nes/build_nes_dock_pcb.py (124 x 68 mm)
//   - 4x M3 mounts: (4.8,63.2), (119.2,63.2), (4.8,4.8), (119.2,4.8)
//   - J_NES 72-pin 2.50mm slot center: X=62.0, Y=17.0
//   - Rear (3.10mm PCB-edge USB-C): J_USB(62.0), SW1 BOOTSEL(23.0,61.2)
//   - Front: D1/D2/D3 LEDs (16.5, 24.0, 31.5 @ Y=5.0), SW2 READ/EJECT (108.0, 4.7)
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

plinth_w = pcb_w + 2 * (wall + clr);            // 130.1 mm
plinth_h = pcb_h + 2 * (wall + clr);            // 74.1 mm
deck_overhang = 2.8;
deck_w = plinth_w + 2 * deck_overhang;          // 135.7 mm
deck_h = plinth_h + 2 * deck_overhang;          // 79.7 mm

oz        = floor_t + standoff_h;               // 7.0 mm
z_pcb_top = oz + pcb_t;                         // 8.6 mm (fixed +1.6mm pcb_t!)
split_z   = z_pcb_top + 2.4;                    // 11.0 mm
total_h   = z_pcb_top + 15.6;                   // 24.2 mm (clears J_NES top @ Z=24.00mm!)
roof_t    = 3.0;
bevel     = 2.0;

// Full-depth symmetric NES-001 cartridge chute well (>= 122.0 x 21.2 mm down to Z=12.10 mm, Z_underside=10.80 mm!)
well_w       = 122.2;
well_d       = 21.6;
z_well_floor = 12.10;

// The cartridge's rim goes through the well floor. Published shell: 17 mm thick; its lower part is about 106 mm wide and
// the card edge sits 5.8 to 6.6 mm inside it. With a slot 15.5 mm tall and 8.5 mm deep the rim ends about 0.8 mm above
// the board when the card is home. Resting on the well floor, the card would go in only about 5.8 of 8.5 mm.
// The ledge at each end stops the rim above the 0.7 mm resistor packs.
rim_w        = 108.0;                           // opening, 1 mm more than the rim on each side
rim_d        = 18.6;
z_rim_stop   = 9.55;                            // top of the two ledges, 0.95 above the board
z_rim_under  = 8.70;                            // their underside, 0.10 above the board
rim_ledge_x  = 50.9;                            // from here outwards; the slot's body ends at 49.2
rim_ledge_d  = 10.0;

ox = deck_overhang + wall + clr;                // 5.85 mm
oy = deck_overhang + wall + clr;                // 5.85 mm

m3_holes = [
    [4.8,   63.2],
    [119.2, 63.2],
    [4.8,   4.8],
    [119.2, 4.8]
];

slot_cx = ox + 62.0;                            // 67.85 mm
slot_cy = oy + 17.0;                            // 22.85 mm
well_x0 = slot_cx - well_w / 2;                 // 6.75 mm
well_y0 = oy + 6.20;                            // 12.05 mm (10.80mm front / 10.80mm rear = 21.60mm 100% symmetric well!)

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

// Generous rear USB-C cable overmold pocket (0.60mm <= 0.80mm setback, 14.6 x 9.0 mm, zero bottom-lip collision!)
module rear_usb_cutout() {
    cx      = ox + 62.0;
    z_usb_c = z_pcb_top + 1.60;                 // 10.20 mm USB-C tongue centerline
    y_lip   = oy + pcb_h + 0.62;                // 74.47 mm (3.10mm PCB-edge GCT USB4105 mating lip)
    y_pock  = y_lip + 0.60;                     // 75.07 mm (0.60 mm setback!)
    translate([cx - 5.1, oy + pcb_h - 2.0, z_usb_c - 2.2])
        cube([10.2, (deck_h - (oy + pcb_h)) + 3.0, 4.4]);
    hull() {
        translate([cx - 7.3, y_pock, z_usb_c - 4.5])
            cube([14.6, (deck_h - y_pock) + 1.0, 9.0]);
        translate([cx - 7.9, deck_h - 0.2, z_usb_c - 5.1])
            cube([15.8, 1.2, 10.2]);
    }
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
                    translate([wall - 1.2, wall - 1.2, split_z - 0.1])
                        cbox(plinth_w - 2 * (wall - 1.2), plinth_h - 2 * (wall - 1.2), 1.1, 1.2);
                    translate([wall, wall, split_z - 0.2])
                        cbox(plinth_w - 2 * wall, plinth_h - 2 * wall, 1.4, 1.0);
                }
            }
            for (p = m3_holes) {
                translate([ox + p[0], oy + p[1], floor_t - 0.1]) cylinder(d = 6.6, h = standoff_h + 0.1);
            }
            translate([slot_cx - 46.0, slot_cy - 6.8, floor_t]) cube([92.0, 2.2, standoff_h]);
            translate([slot_cx - 46.0, slot_cy + 4.6, floor_t]) cube([92.0, 2.2, standoff_h]);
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

module nes_dock_top() {
    upper_h = total_h - split_z;
    reb_in  = wall - 1.35;                      // Closed exterior seam step (0.00mm gap!)
    difference() {
        union() {
            translate([0, 0, split_z]) {
                difference() {
                    beveled_deck(deck_w, deck_h, upper_h, 1.8, bevel);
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
            translate([well_x0 - 1.4, well_y0 - 1.0, z_well_floor - 0.05])
                cbox(well_w + 2.8, well_d + 2.4, (total_h - roof_t + 0.5) - (z_well_floor - 0.05), 0.9);

            // Captive button plunger guide chimney for SW2 (X=108.0, Y_bore=2.90 / Y_SW2=4.70)
            translate([ox + 108.0 - 4.1, deck_overhang + wall + 0.10, z_well_floor + 0.55])
                cbox(8.2, (well_y0 - 0.10) - (deck_overhang + wall + 0.10), (total_h - roof_t + 0.4) - (z_well_floor + 0.55), 0.7);

            for (p = m3_holes) {
                translate([ox + p[0], oy + p[1], z_pcb_top + 0.3])
                    cylinder(d = 6.4, h = total_h - (z_pcb_top + 0.3) - 1.2);
            }
        }

        // FULL-DEPTH SYMMETRIC RECESSED NES CARTRIDGE CHUTE WELL (122.2 x 21.6 mm clear down to Z = 12.10 mm!)
        translate([well_x0, well_y0, z_well_floor])
            cbox(well_w, well_d, total_h - z_well_floor + 1.0, 0.45);
        // Smooth 45-deg top entry lead-in chamfer around cartridge chute mouth
        hull() {
            translate([well_x0, well_y0, total_h - 0.65])
                cbox(well_w, well_d, 0.1, 0.45);
            translate([well_x0 - 0.65, well_y0 - 0.65, total_h + 0.1])
                cbox(well_w + 1.3, well_d + 1.3, 0.1, 0.75);
        }

        // Opening in the chute floor for the cartridge's rim, with the 72-pin slot (up to 98.42 x 9.40 mm) inside it.
        translate([slot_cx - rim_w / 2, slot_cy - rim_d / 2, z_well_floor - 2.5])
            cbox(rim_w, rim_d, 4.0, 0.8);
        // Lead-in, 0.45 mm deep so that the floor's edge stays 0.85 mm thick
        hull() {
            translate([slot_cx - rim_w / 2, slot_cy - rim_d / 2, z_well_floor - 0.45])
                cbox(rim_w, rim_d, 0.01, 0.8);
            translate([slot_cx - rim_w / 2 - 0.6, slot_cy - rim_d / 2 - 0.6, z_well_floor + 0.01])
                cbox(rim_w + 1.2, rim_d + 1.2, 0.01, 0.8);
        }

        // Blind M3 screw holes (front bosses stop at Z=11.45mm leaving 0.65mm solid chute floor above!)
        for (p = m3_holes) {
            translate([ox + p[0], oy + p[1], z_pcb_top])
                cylinder(d = 2.8, h = (p[1] < 10.0) ? 2.85 : 11.0);
        }

        // Underside clearance pocket for low-profile SW2 (C&K KSC221J LFS, 3.50mm -> Z_top=12.10mm, pocket ceiling Z=12.65mm = +0.55mm!)
        translate([ox + 108.0 - 4.2, oy + 4.7 - 3.7, z_pcb_top - 0.25])
            cbox(8.4, 7.4, (z_well_floor + 0.55) - (z_pcb_top - 0.25), 0.6);

        // FRONT-FASCIA 3-BAR LED APERTURES + POSITIVE INTERNAL RETENTION POCKETS
        for (lx = [16.5, 24.0, 31.5]) {
            translate([ox + lx - 1.8, -0.5, 13.3]) cube([3.6, deck_overhang + wall + 1.0, 2.2]);
            translate([ox + lx - 2.6, deck_overhang + wall - 0.1, 13.25])
                cube([5.2, 1.9, 2.3]);
        }
        // Forward spine groove (clears front M3 bosses & LEDs cleanly)
        translate([ox + 15.0, oy - 0.25, 13.25])
            cube([18.0, 1.5, 2.3]);

        // Recessed front-right READ/EJECT button bay + guide bore + captive flange chamber + foot archway (X=108.0, Y_bore=2.90, Y_SW2=4.70)
        translate([ox + 108.0 - 3.8, oy + 0.65, total_h - 0.9]) cbox(7.6, 4.5, 1.5, 0.6);
        translate([ox + 108.0 - 2.4, oy + 1.20, total_h - roof_t - 0.7]) cbox(4.8, 3.4, roof_t + 1.7, 0.45);
        translate([ox + 108.0 - 3.2, oy + 0.30, z_well_floor + 0.45]) cbox(6.4, 4.8, (total_h - roof_t - 0.2) - (z_well_floor + 0.45), 0.55);
        translate([ox + 108.0 - 2.6, oy + 4.20, z_well_floor + 0.45]) cbox(5.2, 2.4, 2.00, 0.4);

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
        translate([ox + 48.0, oy + 49.0, total_h - 0.7])
            linear_extrude(height = 1.0)
                text("NES", size = 8.6, font = "Helvetica:style=Bold", halign = "center", valign = "center");

        rear_usb_cutout();
    }

    // Rim stops: one ledge at each end of the opening, hanging from the well floor, 0.85 mm thick and just above the board
    for (s = [-1, 1]) {
        translate([slot_cx + s * (rim_w / 2 + 0.8) - 0.8, slot_cy - rim_ledge_d / 2, z_rim_under])
            cube([1.6, rim_ledge_d, z_well_floor - 1.0 - z_rim_under]);
        translate([slot_cx + (s > 0 ? rim_ledge_x : -(rim_w / 2 + 0.8)), slot_cy - rim_ledge_d / 2, z_rim_under])
            cube([rim_w / 2 + 0.8 - rim_ledge_x, rim_ledge_d, z_rim_stop - z_rim_under]);
    }
}

module nes_dock_trim() {
    translate([bevel + 1.2, 0.0, total_h - bevel - 3.4])
        cube([deck_w - 2 * (bevel + 1.2), 1.3, 1.8]);
}

// Captive stepped READ/EJECT button plunger for low-profile SW2 (C&K KSC221J LFS, 3.50mm -> Z_top = 12.10mm)
module nes_dock_button() {
    z_base  = z_pcb_top + 4.05;                 // 12.65 mm (+0.55 mm static Z-clearance above 12.10 mm SW2 top!)
    z_foot1 = 14.15;                            // Stepped foot ceiling (0.40 mm below Z=14.55 mm archway)
    z_flg0  = 19.30;
    z_flg1  = 20.65;                            // 0.35 mm below Z=21.00 mm flange chamber ceiling
    z_cap   = total_h + 0.25;                   // 24.45 mm (+1.15 mm proud of Z=23.30 mm button bay)
    cx = ox + 108.0;
    union() {
        // Stepped lower actuation foot over SW2 (Y_pcb=4.70, 2.9 mm actuator) while recessed behind well_y0=oy+6.20!
        translate([cx - 2.15, oy + 1.45, z_base])
            cbox(4.3, 4.50, z_foot1 - z_base, 0.4);
        // Vertical plunger column stem (4.3 x 2.9 mm centered at Y_pcb=2.90)
        translate([cx - 2.15, oy + 1.45, z_base])
            cbox(4.3, 2.90, z_flg0 - z_base + 0.1, 0.4);
        // Captive retention flange (5.8 x 4.2 x 1.35 mm inside 6.4 x 4.8 mm chamber)
        translate([cx - 2.90, oy + 0.60, z_flg0])
            cbox(5.8, 4.20, z_flg1 - z_flg0, 0.5);
        // Sliding upper tactile cap (4.3 x 2.9 mm inside 4.8 x 3.4 mm guide bore = 0.25mm/side clearance)
        translate([cx - 2.15, oy + 1.45, z_flg1 - 0.1])
            beveled_deck(4.3, 2.90, z_cap - (z_flg1 - 0.1), 0.4, 0.28);
    }
}

module nes_tir_pipe(lx) {
    z_pickup  = z_pcb_top + 1.35;               // 9.95 mm (>= +0.55 mm clearance above 0603 LED!)
    z_lens    = 13.45;
    lens_h    = 1.90;                           // Z_top = 15.35 mm coplanar datum!
    lens_w    = 3.30;
    y_led     = oy + 5.0;
    y_wall_in = deck_overhang + wall + 0.15;
    union() {
        translate([ox + lx - lens_w / 2, -0.3, z_lens])
            cube([lens_w, y_led + 0.3, lens_h]);
        // Positive internal stop shoulder (4.8mm wide > 3.6mm fascia slot!)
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

module nes_dock_lightpipes() {
    for (lx = [16.5, 24.0, 31.5]) nes_tir_pipe(lx);
    // Coplanar alignment spine (top flush at Z = 13.45 + 1.90 = 15.35 mm!)
    translate([ox + 16.5, oy - 0.05, 13.45]) cube([15.0, 1.15, 1.90]);
}

if (PART == "bottom") {
    nes_dock_bottom();
} else if (PART == "top") {
    // Flipped 100% flat onto Z = 0.000 top deck plane for clean support-free FDM printing!
    translate([0, deck_h, total_h]) rotate([180, 0, 0]) nes_dock_top();
} else if (PART == "trim") {
    cube([deck_w - 2 * (bevel + 1.2), 1.8, 1.3]);
} else if (PART == "lightpipes") {
    translate([0, 18.0, 15.35]) rotate([180, 0, 0]) nes_dock_lightpipes();
} else if (PART == "buttons") {
    translate([-(ox + 108.0) + 5.0, -(oy + 2.90) + 5.0, -(z_pcb_top + 4.05)]) nes_dock_button();
} else {
    color([0.20, 0.21, 0.23]) nes_dock_bottom();
    color([0.78, 0.77, 0.74]) nes_dock_top();
    color([0.82, 0.14, 0.16]) nes_dock_trim();
    color([0.24, 0.25, 0.28]) nes_dock_button();
    color([0.12, 0.90, 0.28]) nes_tir_pipe(16.5);
    color([0.16, 0.56, 1.00]) nes_tir_pipe(24.0);
    color([0.96, 0.18, 0.16]) nes_tir_pipe(31.5);
}
