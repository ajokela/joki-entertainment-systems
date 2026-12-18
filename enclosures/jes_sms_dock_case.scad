// ============================================================================
// JES SMS 50-Pin USB-C Cartridge Reader Dock — 3D-Printable Desktop Enclosure
// Matches hardware/cart_dock_sms/build_sms_dock_pcb.py (110.0 x 66.0 mm)
//
// Features:
//   - Integrated 18mm tall cartridge guide shroud cradling 108x16mm US/EU SMS carts
//   - Exact alignment over J_SMS (50-pin 2.54mm slot @ X=55.0, Y=17.0)
//   - Rear USB-C cutout (X=55.0), rear BOOTSEL pinhole (X=17.5)
//   - Front READ/EJECT button (X=94.0) + PWR/CART/ERR LED viewports
//
// Render parts via -D 'PART="bottom"' | 'PART="top"' | 'PART="assembly"'
// ============================================================================

PART = "assembly";
$fn = 48;

pcb_w = 110.0;
pcb_h = 66.0;
pcb_t = 1.6;
clr   = 0.45;
wall  = 2.6;
floor_t = 2.4;
standoff_h = 4.6;
deck_h = 15.6;
shroud_h = 18.0;

outer_w = pcb_w + 2 * (wall + clr);
outer_h = pcb_h + 2 * (wall + clr);
outer_r = 5.0;
base_h  = floor_t + standoff_h + pcb_t + 2.5;
total_h = floor_t + standoff_h + deck_h;

ox = wall + clr;
oy = wall + clr;
oz = floor_t + standoff_h;

m3_holes = [
    [4.8,   61.2],
    [105.2, 61.2],
    [4.8,   4.8],
    [105.2, 4.8]
];

slot_cx = ox + 55.0;
slot_cy = oy + 17.0;

module rbox(w, d, h, r) {
    hull() {
        for (x = [r, w - r], y = [r, d - r])
            translate([x, y, 0]) cylinder(r = r, h = h);
    }
}

module rear_usb_cutout() {
    z_top = oz + pcb_t;
    translate([ox + 55.0 - 5.6, outer_h - wall - 3.0, z_top - 0.8])
        cube([11.2, wall + 6.0, 5.6]);
}

module sms_dock_bottom() {
    difference() {
        union() {
            difference() {
                rbox(outer_w, outer_h, base_h, outer_r);
                translate([wall, wall, floor_t])
                    rbox(outer_w - 2 * wall, outer_h - 2 * wall, base_h + 1, outer_r - wall);
            }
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
            // Reinforcement rails under 50-pin SMS insertion slot
            translate([slot_cx - 34.0, slot_cy - 6.6, floor_t])
                cube([68.0, 2.2, standoff_h]);
            translate([slot_cx - 34.0, slot_cy + 4.4, floor_t])
                cube([68.0, 2.2, standoff_h]);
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

module sms_dock_top() {
    top_h = total_h - base_h;
    roof_t = 2.6;
    // Authentic US/EU SMS cart shell: 108.0 x 16.2 mm -> cradle well 109.0 x 17.2 mm
    well_w = 109.0;
    well_d = 17.2;
    shroud_wall = 1.8;

    difference() {
        union() {
            translate([0, 0, base_h]) {
                difference() {
                    rbox(outer_w, outer_h, top_h, outer_r);
                    translate([wall, wall, -0.5])
                        rbox(outer_w - 2 * wall, outer_h - 2 * wall, top_h - roof_t + 0.5, outer_r - wall);
                    translate([wall - 1.25, wall - 1.25, -0.1])
                        rbox(outer_w - 2 * (wall - 1.25), outer_h - 2 * (wall - 1.25), 1.8, outer_r - wall + 1.25);
                }
            }
            // Sculpted Open-Front SMS Cartridge Guide Cradle:
            // Full-height rear backrest + side cheeks hold tall SMS carts straight while
            // leaving the front label, PWR/CART/ERR LEDs, and READ/EJECT button 100% open!
            difference() {
                translate([slot_cx - (well_w / 2 + shroud_wall), slot_cy - (well_d / 2 + shroud_wall), total_h - 0.5])
                    rbox(well_w + 2 * shroud_wall, well_d + 2 * shroud_wall, shroud_h + 0.5, 3.0);
                translate([slot_cx - (well_w / 2 - 4.0), -2.0, total_h + 2.5])
                    cube([well_w - 8.0, slot_cy + 2.0, shroud_h + 4.0]);
                translate([-2.0, -2.0, total_h - 0.1])
                    cube([ox + 33.0, oy + 7.8, shroud_h + 4.0]);
                translate([ox + 83.0, -2.0, total_h - 0.1])
                    cube([outer_w - (ox + 83.0) + 4.0, oy + 8.5, shroud_h + 4.0]);
            }

            for (p = m3_holes) {
                translate([ox + p[0], oy + p[1], oz + pcb_t + 0.3])
                    cylinder(d = 6.4, h = total_h - (oz + pcb_t + 0.3) - 1.0);
            }
        }

        translate([slot_cx - well_w / 2, slot_cy - well_d / 2, total_h - 0.2])
            rbox(well_w, well_d, shroud_h + 2.0, 1.2);
        // Through-opening in roof for 50-pin card-edge connector (72.0 x 10.2 mm)
        translate([slot_cx - 36.0, slot_cy - 5.1, total_h - roof_t - 1.0])
            rbox(72.0, 10.2, roof_t + 2.0, 1.0);

        for (p = m3_holes) {
            translate([ox + p[0], oy + p[1], oz + pcb_t]) cylinder(d = 2.8, h = 9.0);
        }

        // Front READ/EJECT (X=94.0, Y=5.8) & rear BOOTSEL (X=17.5, Y=59.2)
        translate([ox + 94.0, oy + 5.8,  total_h - roof_t - 1.0]) cylinder(d = 5.6, h = roof_t + 2.0);
        translate([ox + 17.5, oy + 59.2, total_h - roof_t - 1.0]) cylinder(d = 3.2, h = roof_t + 2.0);

        // Front LED viewports: PWR (13.0), CART (20.0), ERR (27.0) @ Y=5.0
        for (lx = [13.0, 20.0, 27.0]) {
            translate([ox + lx, oy + 5.0, total_h - roof_t - 1.0]) cylinder(d = 2.4, h = roof_t + 2.0);
        }

        // Embossed top deck badge behind shroud
        translate([slot_cx, oy + 47.0, total_h - 0.7])
            linear_extrude(height = 1.0)
                text("JES SMS DOCK", size = 5.8, font = "Helvetica:style=Bold", halign = "center", valign = "center");
        translate([slot_cx, oy + 39.0, total_h - 0.6])
            linear_extrude(height = 0.9)
                text("50-PIN USB-C", size = 3.2, font = "Helvetica:style=Bold", halign = "center", valign = "center");

        rear_usb_cutout();
    }
}

if (PART == "bottom") {
    sms_dock_bottom();
} else if (PART == "top") {
    sms_dock_top();
} else {
    color([0.16, 0.17, 0.20]) sms_dock_bottom();
    color([0.15, 0.42, 0.78]) translate([0, 0, 0.3]) sms_dock_top(); // Classic Sega cobalt blue top!
}
