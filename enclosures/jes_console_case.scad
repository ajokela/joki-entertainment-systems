// ============================================================================
// Joki Entertainment System (Model JES-01 Rev 0.8) — Mid-1980s Console Shell
// Inspired by 1985 NES-001 (Lance Barr stepped two-tone plinth + recessed
// black vent trench + crimson pinstripe) & 1986 Sega Master System Mk1 bevels.
//
// Exact PCB alignment: hardware/build_jes_phase0_pcb.py (136.0 x 86.0 mm)
//   - 4x M3 mounts: H1(4.5,81.5), H2(132.2,74.5), H3(4.5,4.5), H4(132.2,4.5)
//   - Rear (3.10mm PCB-edge USB-C): J_USB(22.5), J_ACC(44.5), J_HDMI(82.0)
//   - Front: J_SD(117.6), SW1 RESET(71.0,6.2), SW2 PAIR(82.0,6.2), SW3 BOOT(96.5,6.2)
//   - Twin DIP-40 Showcase Bay: U1A W65C02S + U1B Z84C00 (X=8.5..59.0, Y=6.5..64.0)
//
// Printable Parts (-D 'PART="..."'):
//   "bottom"     -> Dark charcoal stepped lower plinth
//   "top"        -> 1985 warm retro-gray chamfered upper console deck (flat on Z=0)
//   "trim"       -> Snap-in crimson racing stripe (flat on Z=0)
//   "lightpipes" -> Retained 90-deg 45°-TIR optical lightpipe comb (flat on Z=0)
//   "buttons"    -> 2x Captive flanged button plungers for SW1 RESET & SW2 PAIR (flat on Z=0)
//   "assembly"   -> Full multi-tone preview with captive buttons & illuminated LEDs
// ============================================================================

PART = "assembly";
$fn = 36;

pcb_w = 136.0;
pcb_h = 86.0;
pcb_t = 1.6;
clr   = 0.45;
wall  = 2.6;
floor_t = 2.4;
standoff_h = 5.2;

plinth_w = pcb_w + 2 * (wall + clr);       // 142.1 mm
plinth_h = pcb_h + 2 * (wall + clr);       // 92.1 mm
deck_overhang = 2.4;
deck_w = plinth_w + 2 * deck_overhang;      // 146.9 mm
deck_h = plinth_h + 2 * deck_overhang;      // 96.9 mm

split_z = floor_t + standoff_h + pcb_t + 2.8; // 12.0 mm
total_h = 28.5;
roof_t  = 3.2;
bevel   = 2.2;

ox = deck_overhang + wall + clr;            // 5.45 mm
oy = deck_overhang + wall + clr;            // 5.45 mm
oz = floor_t + standoff_h;                  // 7.60 mm
z_pcb_top = oz + pcb_t;                     // 9.20 mm

m3_holes = [
    [4.5,   81.5],
    [132.2, 74.5],
    [4.5,   4.5],
    [132.2, 4.5]
];

module cbox(w, d, h, ch = 1.6) {
    linear_extrude(height = h)
        polygon([
            [ch, 0], [w - ch, 0],
            [w, ch], [w, d - ch],
            [w - ch, d], [ch, d],
            [0, d - ch], [0, ch]
        ]);
}

module beveled_deck(w, d, h, ch = 1.8, top_b = 2.2) {
    hull() {
        cbox(w, d, h - top_b, ch);
        translate([top_b, top_b, h - 0.01])
            cbox(w - 2 * top_b, d - 2 * top_b, 0.01, max(0.8, ch - 0.4));
    }
}

// Generous rear cable overmold pockets (<=0.65mm setback to mating lip, zero bottom-lip collision!)
module usbc_rear_pocket(cx) {
    z_usb_c = z_pcb_top + 1.60;             // 10.80 mm USB-C tongue centerline
    y_lip   = oy + pcb_h + 0.62;            // 92.07 mm (3.10mm PCB-edge GCT USB4105 mating lip)
    y_pock  = y_lip + 0.60;                 // 92.67 mm (0.60 mm <= 0.80 mm setback!)
    // Inner shell pass-through bore (10.2 x 4.4 mm)
    translate([cx - 5.1, oy + pcb_h - 2.0, z_usb_c - 2.2])
        cube([10.2, (deck_h - (oy + pcb_h)) + 3.0, 4.4]);
    // Outer overmold pocket (14.6 x 9.0 mm >= 14.0 x 8.5 mm, 45-deg print-friendly roof/floor bevel)
    hull() {
        translate([cx - 7.3, y_pock, z_usb_c - 4.5])
            cube([14.6, (deck_h - y_pock) + 1.0, 9.0]);
        translate([cx - 7.9, deck_h - 0.2, z_usb_c - 5.1])
            cube([15.8, 1.2, 10.2]);
    }
}

module hdmi_rear_pocket(cx) {
    z_hdmi_c = z_pcb_top + 3.10;            // 12.30 mm HDMI tongue centerline
    y_lip    = oy + pcb_h + 0.50;           // 91.95 mm (Molex 208658-1001 mating lip)
    y_pock   = y_lip + 0.65;                // 92.60 mm (0.65 mm <= 0.80 mm setback!)
    // Inner shell pass-through bore (16.4 x 7.0 mm)
    translate([cx - 8.2, oy + pcb_h - 2.0, z_hdmi_c - 3.5])
        cube([16.4, (deck_h - (oy + pcb_h)) + 3.0, 7.0]);
    // Outer HDMI overmold pocket (22.6 x 12.4 mm >= 22.0 x 12.0 mm)
    hull() {
        translate([cx - 11.3, y_pock, z_hdmi_c - 6.2])
            cube([22.6, (deck_h - y_pock) + 1.0, 12.4]);
        translate([cx - 11.9, deck_h - 0.2, z_hdmi_c - 6.8])
            cube([23.8, 1.2, 13.6]);
    }
}

module rear_port_cutouts() {
    usbc_rear_pocket(ox + 22.5);            // J_USB (PWR/DBG)
    usbc_rear_pocket(ox + 44.5);            // J_ACC (USB-C Host)
    hdmi_rear_pocket(ox + 82.0);            // J_HDMI (Type-A)
}

module front_port_cutouts() {
    hull() {
        translate([ox + 117.6 - 8.2, deck_overhang + wall - 0.5, z_pcb_top - 1.4])
            cube([16.4, 4.5, 7.6]);
        translate([ox + 117.6 - 10.0, -0.5, z_pcb_top - 1.4])
            cube([20.0, 0.5, 7.6]);
    }
}

module console_bottom() {
    px = deck_overhang;
    py = deck_overhang;
    difference() {
        union() {
            translate([px, py, 0]) {
                difference() {
                    cbox(plinth_w, plinth_h, split_z, 1.6);
                    translate([wall, wall, floor_t])
                        cbox(plinth_w - 2 * wall, plinth_h - 2 * wall, split_z + 1.0, 1.0);
                }
                // Inner locating tongue (1.20 mm wide, +1.30 mm proud above split_z)
                difference() {
                    translate([wall - 1.2, wall - 1.2, split_z - 0.1])
                        cbox(plinth_w - 2 * (wall - 1.2), plinth_h - 2 * (wall - 1.2), 1.4, 1.2);
                    translate([wall, wall, split_z - 0.2])
                        cbox(plinth_w - 2 * wall, plinth_h - 2 * wall, 1.8, 1.0);
                }
            }
            for (p = m3_holes) {
                translate([ox + p[0], oy + p[1], floor_t - 0.1])
                    cylinder(d = 6.6, h = standoff_h + 0.1);
            }
            translate([ox + 33.4 - 1.5, oy + 14.0, floor_t])
                cube([3.0, 48.0, standoff_h]);
        }

        for (p = m3_holes) {
            translate([ox + p[0], oy + p[1], -0.5]) cylinder(d = 3.2, h = floor_t + standoff_h + 2.0);
            translate([ox + p[0], oy + p[1], -0.1]) cylinder(d = 6.2, h = 1.6);
        }
        for (fx = [px + 12, px + plinth_w - 12], fy = [py + 12, py + plinth_h - 12]) {
            translate([fx, fy, -0.1]) cylinder(d = 10.2, h = 0.9);
        }
        for (vx = [px + 34 : 5.5 : px + plinth_w - 34]) {
            translate([vx, py + 22, -0.5]) cube([2.4, 46, floor_t + 1.0]);
        }

        rear_port_cutouts();
        front_port_cutouts();
    }
}

// Positive snap-in retention clips under the 1.2mm acrylic showcase window pocket
module acrylic_snap_clips() {
    z_clip = total_h - roof_t - 0.9;        // 24.40 .. 25.40 mm (below Z=25.30..26.60 acrylic groove)
    // Left & Right snap clips (0.45mm inward lip with 45-deg entry ramp)
    for (sx = [0, 1]) {
        cx = (sx == 0) ? (ox + 6.2 - 1.2) : (ox + 6.2 + 55.1 - 0.45);
        lx = (sx == 0) ? (ox + 6.2) : (ox + 6.2 + 55.1 - 0.45);
        translate([cx, oy + 28.0, z_clip])
            cube([1.65, 14.0, 1.1]);
        translate([lx, oy + 28.0, z_clip])
            cube([0.45, 14.0, 0.55]);
    }
}

module console_top() {
    upper_h = total_h - split_z;
    reb_in  = wall - 1.35;                  // 1.25 mm inside outer plinth face -> 0.00mm exterior seam gap!
    difference() {
        union() {
            translate([0, 0, split_z]) {
                difference() {
                    beveled_deck(deck_w, deck_h, upper_h, 2.0, bevel);
                    translate([deck_overhang + wall, deck_overhang + wall, -0.5])
                        cbox(plinth_w - 2 * wall, plinth_h - 2 * wall, upper_h - roof_t + 0.5, 1.0);
                    // Closed-seam inner registration groove matching bottom tongue (0.15mm/side slip fit)
                    translate([deck_overhang + reb_in, deck_overhang + reb_in, -0.1])
                        cbox(plinth_w - 2 * reb_in, plinth_h - 2 * reb_in, 1.55, 1.2);
                }
            }
            for (p = m3_holes) {
                translate([ox + p[0], oy + p[1], z_pcb_top + 0.3])
                    cylinder(d = 6.4, h = total_h - (z_pcb_top + 0.3) - 1.2);
            }
            // Underside captive guide chimneys for SW1 (71.0, 6.2) & SW2 (82.0, 6.2) button plungers
            for (bx = [71.0, 82.0]) {
                translate([ox + bx - 4.4, oy + 6.2 - 4.4, 20.5])
                    cbox(8.8, 8.8, (total_h - roof_t) - 20.5 + 0.4, 0.9);
            }
            acrylic_snap_clips();
        }

        for (p = m3_holes) {
            translate([ox + p[0], oy + p[1], z_pcb_top]) cylinder(d = 2.8, h = 14.0);
        }

        // 1. NES-001 RECESSED LONGITUDINAL VENT TRENCH
        translate([ox + 71.0, oy + 32.0, total_h - 1.4])
            cube([48.0, deck_h - (oy + 32.0) + 1.0, 2.0]);
        for (vy = [36.0 : 4.6 : 78.0]) {
            translate([ox + 74.0, oy + vy, total_h - roof_t - 1.0])
                cube([42.0, 2.2, roof_t + 2.0]);
        }

        // 2. SIGNATURE TWIN DIP-40 SILICON SHOWCASE WINDOW + SNAP-RETAINED 1.2mm ACRYLIC POCKET
        translate([ox + 8.0, oy + 7.0, total_h - roof_t - 2.0])
            cbox(51.5, 57.0, roof_t + 3.0, 1.4);
        hull() {
            translate([ox + 8.0, oy + 7.0, total_h - 0.8]) cbox(51.5, 57.0, 0.1, 1.4);
            translate([ox + 7.1, oy + 6.1, total_h + 0.2]) cbox(53.3, 58.8, 0.1, 1.8);
        }
        // 1.2mm acrylic seat at Z = 25.30..26.65mm (above snap clips at Z = 24.40..24.95mm!)
        translate([ox + 6.2, oy + 5.2, total_h - roof_t])
            cbox(55.1, 60.6, 1.35, 1.6);

        // 3. RECESSED FRONT CONTROL BAY + CAPTIVE BUTTON GUIDE CHAMBERS
        translate([ox + 66.5, oy + 2.0, total_h - 1.2])
            cbox(35.0, 9.2, 2.0, 0.8);
        for (bx = [71.0, 82.0]) {
            // Upper 5.4 x 5.4 mm square-chamfered cap guide bore
            translate([ox + bx - 2.7, oy + 6.2 - 2.7, total_h - roof_t - 1.0])
                cbox(5.4, 5.4, roof_t + 2.0, 0.6);
            // Lower 7.3 x 7.3 mm flange pocket inside guide chimney (stops flange at Z = 25.30 mm!)
            translate([ox + bx - 3.65, oy + 6.2 - 3.65, 20.0])
                cbox(7.3, 7.3, (total_h - roof_t) - 20.0, 0.8);
        }
        // BOOTSEL pinhole (X=96.5, Y=6.2)
        translate([ox + 96.5, oy + 6.2, total_h - roof_t - 1.0]) cylinder(d = 3.2, h = roof_t + 2.0);

        // 3B. FRONT-FASCIA LED LENS APERTURES + INTERNAL STOP-SHOULDER POCKETS & SPINE GROOVE
        for (lx = [23.2, 49.8, 89.0]) {
            translate([ox + lx - 3.6, -0.2, 15.4]) cube([7.2, 1.1, 4.6]);
            translate([ox + lx - 2.4, -0.5, 16.5]) cube([4.8, deck_overhang + wall + 1.2, 2.45]);
            // Internal positive-stop collar pocket behind front wall (y >= deck_overhang + wall - 0.1)
            translate([ox + lx - 3.3, deck_overhang + wall - 0.1, 16.45])
                cube([6.6, 2.2, 2.55]);
        }
        // Forward spine clearance groove inside front wall (y = oy - 0.35 .. oy + 1.35 -> clears SW1/SW2 by >=1.85mm!)
        translate([ox + 20.0, oy - 0.35, 16.45])
            cube([73.0, 1.70, 2.55]);

        // Rear-left PWR (D1) & USB-H (D5) top indicator viewports
        translate([ox + 10.5, oy + 74.8, total_h - roof_t - 1.0]) cylinder(d = 2.4, h = roof_t + 2.0);
        translate([ox + 33.6, oy + 73.8, total_h - roof_t - 1.0]) cylinder(d = 2.4, h = roof_t + 2.0);

        // 4. FRONT RACING STRIPE INLAY CHANNEL
        translate([bevel + 1.0, -0.2, total_h - bevel - 4.2])
            cube([deck_w - 2 * (bevel + 1.0), 1.4, 2.4]);
        translate([ox + 66.5, oy + 14.5, total_h - 0.9])
            cube([58.0, 2.0, 1.2]);

        // 5. MID-1980s ARCHITECTURAL TYPOGRAPHY
        translate([ox + 95.5, oy + 23.0, total_h - 0.7])
            linear_extrude(height = 1.0)
                text("JOKI", size = 9.0, font = "Helvetica:style=Bold", halign = "center", valign = "center");

        for (gz = [split_z + 3.2, split_z + 6.2]) {
            translate([-0.2, deck_overhang + 12.0, gz]) cube([1.0, plinth_h - 24.0, 1.2]);
            translate([deck_w - 0.8, deck_overhang + 12.0, gz]) cube([1.0, plinth_h - 24.0, 1.2]);
        }

        rear_port_cutouts();
        front_port_cutouts();
    }
}

module console_trim() {
    translate([bevel + 1.2, 0.0, total_h - bevel - 4.0])
        cube([deck_w - 2 * (bevel + 1.2), 1.3, 2.0]);
    translate([ox + 66.7, oy + 14.7, total_h - 0.8])
        cube([57.6, 1.6, 1.0]);
}

// Captive flanged button plunger for C&K KSC621J (7.68mm tall -> actuator top @ Z = 16.88mm)
module console_single_button(bx, by) {
    z_base = z_pcb_top + 7.85;              // 17.05 mm (0.17 mm pre-play above 16.88 mm switch top)
    z_flg0 = 23.60;
    z_flg1 = 25.00;                         // 0.30 mm clearance below Z=25.30 mm roof shelf
    z_cap  = total_h + 0.20;                // 28.70 mm (+1.40 mm proud of Z=27.30 mm control bay!)
    cx = ox + bx;
    cy = oy + by;
    union() {
        // Lower actuation stem (4.9 x 4.9 mm)
        translate([cx - 2.45, cy - 2.45, z_base])
            cbox(4.9, 4.9, z_flg0 - z_base + 0.1, 0.5);
        // Captive retention flange (6.8 x 6.8 x 1.4 mm)
        translate([cx - 3.40, cy - 3.40, z_flg0])
            cbox(6.8, 6.8, z_flg1 - z_flg0, 0.7);
        // Upper tactile cap (4.9 x 4.9 mm with crisp 0.35 mm top bevel)
        translate([cx - 2.45, cy - 2.45, z_flg1 - 0.1])
            beveled_deck(4.9, 4.9, z_cap - (z_flg1 - 0.1), 0.5, 0.35);
    }
}

module console_buttons_printable() {
    z_base = z_pcb_top + 7.85;
    translate([-(ox + 71.0) + 5.0, -(oy + 6.2) + 5.0, -z_base])
        console_single_button(71.0, 6.2);
    translate([-(ox + 82.0) + 17.0, -(oy + 6.2) + 5.0, -z_base])
        console_single_button(82.0, 6.2);
}

// Retained 90-degree 45°-TIR optical light pipe with internal stop collar & coplanar Z_top=18.75mm datum!
module tir_light_pipe(lx, ly, lens_w = 4.4, lens_h = 2.1, z_lens = 16.65) {
    z_pickup = z_pcb_top + 1.1;             // 10.30 mm (0.3mm clear above 0603 LED)
    y_led = oy + ly;
    y_wall_in = deck_overhang + wall + 0.15; // 5.15 mm (just behind 2.6mm front wall)
    union() {
        // Horizontal front lens bar extending +0.3mm proud of front fascia
        translate([ox + lx - lens_w / 2, -0.3, z_lens])
            cube([lens_w, y_led + 0.3, lens_h]);
        // Positive internal retention shoulder (+1.6mm wider = 6.0mm -> cannot push inward!)
        translate([ox + lx - (lens_w + 1.6) / 2, y_wall_in, z_lens])
            cube([lens_w + 1.6, 1.30, lens_h]);
        // Vertical collector leg directly over SMD LED + 45-deg TIR mirror facet
        difference() {
            translate([ox + lx - 1.4, y_led - 1.4, z_pickup])
                cube([2.8, 2.8, (z_lens + lens_h) - z_pickup]);
            translate([ox + lx - 2.0, y_led + 1.4, z_lens])
                rotate([45, 0, 0])
                    cube([4.0, 5.0, 5.0]);
        }
    }
}

module console_lightpipes(single_piece = true) {
    // D3 (65C02 Orange @ 23.2, 3.2), D4 (Z80 Blue @ 49.8, 3.2), D2 (BT Blue @ 89.0, 5.8)
    tir_light_pipe(23.2, 3.2);
    tir_light_pipe(49.8, 3.2);
    tir_light_pipe(89.0, 5.8);
    if (single_piece) {
        // Forward coplanar alignment spine (PCB Y = -0.10 .. +1.15mm -> clears SW1/SW2 @ Y=3.03mm by 1.88mm >= 1.0mm!)
        // Top surface flush at Z = 16.65 + 2.10 = 18.75mm so inverted print sits 100% flat on Z=0!
        translate([ox + 23.2, oy - 0.10, 16.65])
            cube([89.0 - 23.2, 1.25, 2.10]);
    }
}

if (PART == "bottom") {
    console_bottom();
} else if (PART == "top") {
    translate([0, deck_h, total_h]) rotate([180, 0, 0]) console_top();
} else if (PART == "trim") {
    cube([deck_w - 2 * (bevel + 1.2), 2.0, 1.3]);
    translate([0, 6.0, 0]) cube([57.6, 1.6, 1.0]);
} else if (PART == "lightpipes") {
    // Inverted onto 100% coplanar Z_top = 18.75mm datum -> all 3 pipes, collars & spine flat on Z=0!
    translate([0, 20.0, 18.75]) rotate([180, 0, 0]) console_lightpipes(true);
} else if (PART == "buttons") {
    console_buttons_printable();
} else {
    color([0.20, 0.21, 0.23]) console_bottom();
    color([0.78, 0.77, 0.74]) console_top();
    color([0.82, 0.14, 0.16]) console_trim();
    color([0.24, 0.25, 0.28]) {
        console_single_button(71.0, 6.2);
        console_single_button(82.0, 6.2);
    }
    color([1.00, 0.68, 0.08]) tir_light_pipe(23.2, 3.2);
    color([0.16, 0.56, 1.00]) tir_light_pipe(49.8, 3.2);
    color([0.16, 0.48, 1.00]) tir_light_pipe(89.0, 5.8);
}
