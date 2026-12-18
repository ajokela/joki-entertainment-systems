// ============================================================================
// JES NES 72-Pin USB-C Cartridge Reader Dock — 3D-Printable Desktop Enclosure
// Matches hardware/cart_dock_nes/build_nes_dock_pcb.py (124.0 x 68.0 mm)
//
// Features:
//   - Integrated 26mm tall flared cartridge guide shroud cradling 120x17mm NES carts
//   - Exact alignment over J_NES (72-pin 2.50mm slot @ X=62.0, Y=17.0)
//   - Rear USB-C cutout (X=62.0), rear BOOTSEL pinhole (X=23.0)
//   - Front READ/EJECT button (X=108.0) + PWR/CART/ERR LED viewports
//
// Render parts via -D 'PART="bottom"' | 'PART="top"' | 'PART="assembly"'
// ============================================================================

PART = "assembly";
$fn = 48;

pcb_w = 124.0;
pcb_h = 68.0;
pcb_t = 1.6;
clr   = 0.45;
wall  = 2.6;
floor_t = 2.4;
standoff_h = 4.6; // clears 72-pin vertical slot solder tails below PCB
deck_h = 15.6;    // height above PCB bottom to top deck (flush with top of J_NES slot!)
shroud_h = 18.0;  // cartridge alignment cradle rising above deck

outer_w = pcb_w + 2 * (wall + clr);
outer_h = pcb_h + 2 * (wall + clr);
outer_r = 5.0;
base_h  = floor_t + standoff_h + pcb_t + 2.5;
total_h = floor_t + standoff_h + deck_h;

ox = wall + clr;
oy = wall + clr;
oz = floor_t + standoff_h;

m3_holes = [
    [4.8,   63.2],
    [119.2, 63.2],
    [4.8,   4.8],
    [119.2, 4.8]
];

// J_NES slot center in PCB local coords (Y=118-101=17.0)
slot_cx = ox + 62.0;
slot_cy = oy + 17.0;

module rbox(w, d, h, r) {
    hull() {
        for (x = [r, w - r], y = [r, d - r])
            translate([x, y, 0]) cylinder(r = r, h = h);
    }
}

module rear_usb_cutout() {
    z_top = oz + pcb_t;
    translate([ox + 62.0 - 5.6, outer_h - wall - 3.0, z_top - 0.8])
        cube([11.2, wall + 6.0, 5.6]);
}

module nes_dock_bottom() {
    difference() {
        union() {
            difference() {
                rbox(outer_w, outer_h, base_h, outer_r);
                translate([wall, wall, floor_t])
                    rbox(outer_w - 2 * wall, outer_h - 2 * wall, base_h + 1, outer_r - wall);
            }
            // Registration lip
            difference() {
                translate([wall - 1.1, wall - 1.1, base_h - 0.1])
                    rbox(outer_w - 2 * (wall - 1.1), outer_h - 2 * (wall - 1.1), 1.6, outer_r - wall + 1.1);
                translate([wall, wall, base_h - 0.2])
                    rbox(outer_w - 2 * wall, outer_h - 2 * wall, 2.0, outer_r - wall);
            }
            for (p = m3_holes) {
                translate([ox + p[0], oy + p[1], floor_t - 0.1])
                    cylinder(d = 6.6, h = standoff_h + 0.1);
            }
            // Heavy reinforcement support beam directly under the 72-pin insertion zone!
            translate([slot_cx - 46.0, slot_cy - 6.8, floor_t])
                cube([92.0, 2.2, standoff_h]);
            translate([slot_cx - 46.0, slot_cy + 4.6, floor_t])
                cube([92.0, 2.2, standoff_h]);
        }

        for (p = m3_holes) {
            translate([ox + p[0], oy + p[1], -0.5]) cylinder(d = 3.2, h = floor_t + standoff_h + 2.0);
            translate([ox + p[0], oy + p[1], -0.1]) cylinder(d = 6.0, h = 1.5);
        }
        for (fx = [12, outer_w - 12], fy = [12, outer_h - 12]) {
            translate([fx, fy, -0.1]) cylinder(d = 10.2, h = 0.9);
        }
        rear_usb_cutout();
    }
}

module nes_dock_top() {
    top_h = total_h - base_h;
    roof_t = 2.6;
    // Authentic NES cartridge shell: 120.5 x 17.5 mm -> cradle well 121.4 x 18.2 mm
    // Front/back wall 1.8mm keeps front wall at Y = oy + 6.1mm (clear of LEDs @ Y=5.0)
    // and we sculpt a clean front-right relief around SW2 READ/EJECT button!
    well_w = 121.4;
    well_d = 18.2;
    shroud_wall = 1.8;

    difference() {
        union() {
            // Main top body
            translate([0, 0, base_h]) {
                difference() {
                    rbox(outer_w, outer_h, top_h, outer_r);
                    translate([wall, wall, -0.5])
                        rbox(outer_w - 2 * wall, outer_h - 2 * wall, top_h - roof_t + 0.5, outer_r - wall);
                    translate([wall - 1.25, wall - 1.25, -0.1])
                        rbox(outer_w - 2 * (wall - 1.25), outer_h - 2 * (wall - 1.25), 1.8, outer_r - wall + 1.25);
                }
            }
            // Sculpted Open-Front NES Cartridge Guide Cradle:
            // Full-height rear backrest + side cheeks support tall NES carts cleanly while
            // keeping the front label, PWR/CART/ERR LEDs, and READ/EJECT button 100% open!
            difference() {
                translate([slot_cx - (well_w / 2 + shroud_wall), slot_cy - (well_d / 2 + shroud_wall), total_h - 0.5])
                    rbox(well_w + 2 * shroud_wall, well_d + 2 * shroud_wall, shroud_h + 0.5, 3.0);
                // Open front apron cutout above 2.5mm low retaining lip, leaving side cheeks intact
                translate([slot_cx - (well_w / 2 - 4.0), -2.0, total_h + 2.5])
                    cube([well_w - 8.0, slot_cy + 2.0, shroud_h + 4.0]);
                // Keep front-left (LEDs) and front-right (READ/EJECT) completely clear of shroud lip
                translate([-2.0, -2.0, total_h - 0.1])
                    cube([ox + 38.0, oy + 7.8, shroud_h + 4.0]);
                translate([ox + 96.0, -2.0, total_h - 0.1])
                    cube([outer_w - (ox + 96.0) + 4.0, oy + 8.5, shroud_h + 4.0]);
            }

            // M3 bosses
            for (p = m3_holes) {
                translate([ox + p[0], oy + p[1], oz + pcb_t + 0.3])
                    cylinder(d = 6.4, h = total_h - (oz + pcb_t + 0.3) - 1.0);
            }
        }

        // Cartridge cradle cavity (stops cleanly above J_NES slot shoulders)
        translate([slot_cx - well_w / 2, slot_cy - well_d / 2, total_h - 0.2])
            rbox(well_w, well_d, shroud_h + 2.0, 1.2);
        // Through-opening in roof for J_NES 72-pin card-edge housing (97.8 x 10.6 mm)
        translate([slot_cx - 49.0, slot_cy - 5.4, total_h - roof_t - 1.0])
            rbox(98.0, 10.8, roof_t + 2.0, 1.0);

        // M3 pilot holes
        for (p = m3_holes) {
            translate([ox + p[0], oy + p[1], oz + pcb_t]) cylinder(d = 2.8, h = 9.0);
        }

        // Front READ/EJECT button (PCB X=108.0, Y=5.8) & rear BOOTSEL (PCB X=23.0, Y=61.2)
        translate([ox + 108.0, oy + 5.8, total_h - roof_t - 1.0]) cylinder(d = 5.6, h = roof_t + 2.0);
        translate([ox + 23.0,  oy + 61.2, total_h - roof_t - 1.0]) cylinder(d = 3.2, h = roof_t + 2.0);

        // Front LED viewports: PWR (16.5), CART (24.0), ERR (31.5) @ Y=5.0
        for (lx = [16.5, 24.0, 31.5]) {
            translate([ox + lx, oy + 5.0, total_h - roof_t - 1.0]) cylinder(d = 2.4, h = roof_t + 2.0);
        }

        // Embossed top deck badge behind shroud
        translate([slot_cx, oy + 49.0, total_h - 0.7])
            linear_extrude(height = 1.0)
                text("JES NES DOCK", size = 6.2, font = "Helvetica:style=Bold", halign = "center", valign = "center");
        translate([slot_cx, oy + 40.5, total_h - 0.6])
            linear_extrude(height = 0.9)
                text("72-PIN USB-C", size = 3.3, font = "Helvetica:style=Bold", halign = "center", valign = "center");

        rear_usb_cutout();
    }
}

if (PART == "bottom") {
    nes_dock_bottom();
} else if (PART == "top") {
    nes_dock_top();
} else {
    color([0.16, 0.17, 0.20]) nes_dock_bottom();
    color([0.78, 0.22, 0.22]) translate([0, 0, 0.3]) nes_dock_top(); // Classic Famicom/NES crimson top!
}
