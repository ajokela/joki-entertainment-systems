// ============================================================================
// Joki Entertainment System (JES) Phase 0 Rev 0.4 — 3D-Printable Console Case
// Matches hardware/build_jes_phase0_pcb.py (136.0 x 86.0 mm, 4x M3 mounts)
//
// Features:
//   - Twin DIP-40 W65C02S + Z84C00 top exhibition showcase window (with acrylic lip)
//   - Rear cutouts for J_USB (PWR/DBG), J_ACC (USB-C Host), and J_HDMI (Type-A)
//   - Front push-push microSD slot + RESET / BT PAIR / BOOTSEL access + LED viewports
//   - Retro ribbed cooling vents over RP2350B & ESP32-WROOM-32E
//
// Render parts via -D 'PART="bottom"' | 'PART="top"' | 'PART="assembly"'
// ============================================================================

PART = "assembly"; // "bottom", "top", or "assembly"
$fn = 48;

// Exact PCB dimensions & tolerances
pcb_w = 136.0;
pcb_h = 86.0;
pcb_t = 1.6;
clr   = 0.45;  // radial PCB fit clearance
wall  = 2.6;
floor_t = 2.4;
standoff_h = 5.0; // space under PCB for DIP-40 solder tails (3.5mm)
lid_h = 20.5;     // total height above PCB bottom (clears DIP-40 sockets + seated CPUs)

outer_w = pcb_w + 2 * (wall + clr);
outer_h = pcb_h + 2 * (wall + clr);
outer_r = 5.5;
base_h  = floor_t + standoff_h + pcb_t + 3.0; // split line above PCB deck
total_h = floor_t + standoff_h + lid_h;

// PCB origin inside case local coordinates (X=0..136 left->right, Y=0..86 front->rear)
ox = wall + clr;
oy = wall + clr;
oz = floor_t + standoff_h; // PCB bottom Z; PCB top surface = oz + pcb_t

// Exact Rev 0.4 M3 mounting hole coordinates (local to PCB)
m3_holes = [
    [4.5,   81.5], // H1 rear-left
    [132.2, 74.5], // H2 rear-right (outside ESP32 antenna keepout)
    [4.5,   4.5],  // H3 front-left
    [132.2, 4.5]   // H4 front-right
];

module rbox(w, d, h, r) {
    hull() {
        for (x = [r, w - r], y = [r, d - r])
            translate([x, y, 0]) cylinder(r = r, h = h);
    }
}

module rear_cutouts() {
    z_top = oz + pcb_t;
    // J_USB (PWR/DBG) @ PCB X=22.5
    translate([ox + 22.5 - 5.6, outer_h - wall - 3.0, z_top - 0.8])
        cube([11.2, wall + 6.0, 5.6]);
    // J_ACC (USB-C Host) @ PCB X=44.5
    translate([ox + 44.5 - 5.6, outer_h - wall - 3.0, z_top - 0.8])
        cube([11.2, wall + 6.0, 5.6]);
    // J_HDMI (Type-A) @ PCB X=82.0
    translate([ox + 82.0 - 8.6, outer_h - wall - 3.0, z_top - 0.8])
        cube([17.2, wall + 6.0, 7.8]);
}

module front_cutouts() {
    z_top = oz + pcb_t;
    // J_SD Push-Push microSD slot @ PCB X=118.0
    translate([ox + 118.0 - 7.8, -2.0, z_top - 0.6])
        cube([15.6, wall + 5.0, 4.4]);
}

module console_bottom() {
    difference() {
        union() {
            // Main outer bottom shell
            difference() {
                rbox(outer_w, outer_h, base_h, outer_r);
                translate([wall, wall, floor_t])
                    rbox(outer_w - 2 * wall, outer_h - 2 * wall, base_h + 1, outer_r - wall);
            }
            // Inner lip for clean two-part shell registration
            difference() {
                translate([wall - 1.1, wall - 1.1, base_h - 0.1])
                    rbox(outer_w - 2 * (wall - 1.1), outer_h - 2 * (wall - 1.1), 1.8, outer_r - wall + 1.1);
                translate([wall, wall, base_h - 0.2])
                    rbox(outer_w - 2 * wall, outer_h - 2 * wall, 2.2, outer_r - wall);
            }
            // 4x M3 PCB standoffs
            for (p = m3_holes) {
                translate([ox + p[0], oy + p[1], floor_t - 0.1])
                    cylinder(d = 6.6, h = standoff_h + 0.1);
            }
            // Extra center support rib under twin DIP-40 bays (prevents PCB flex during IC insertion)
            translate([ox + 33.4 - 1.5, oy + 14.0, floor_t])
                cube([3.0, 48.0, standoff_h]);
        }

        // Through-bolt countersunk M3 holes from underside
        for (p = m3_holes) {
            translate([ox + p[0], oy + p[1], -0.5])
                cylinder(d = 3.2, h = floor_t + standoff_h + 2.0);
            translate([ox + p[0], oy + p[1], -0.1])
                cylinder(d = 6.0, h = 1.6);
        }

        // Rubber foot recesses (10mm dia x 0.8mm deep)
        for (fx = [12, outer_w - 12], fy = [12, outer_h - 12]) {
            translate([fx, fy, -0.1]) cylinder(d = 10.2, h = 0.9);
        }

        // Bottom passive ventilation slots
        for (vx = [40 : 6 : outer_w - 40]) {
            translate([vx, 24, -0.5]) cube([2.6, 38, floor_t + 1.0]);
        }

        rear_cutouts();
        front_cutouts();
    }
}

module console_top() {
    top_wall_h = total_h - base_h;
    roof_t = 2.6;
    difference() {
        union() {
            // Upper shell skirt + flat retro console roof
            translate([0, 0, base_h]) {
                difference() {
                    rbox(outer_w, outer_h, top_wall_h, outer_r);
                    translate([wall, wall, -0.5])
                        rbox(outer_w - 2 * wall, outer_h - 2 * wall, top_wall_h - roof_t + 0.5, outer_r - wall);
                    // Registration groove matching bottom lip
                    translate([wall - 1.25, wall - 1.25, -0.1])
                        rbox(outer_w - 2 * (wall - 1.25), outer_h - 2 * (wall - 1.25), 2.0, outer_r - wall + 1.25);
                }
            }
            // 4x M3 threaded top-shell bosses meeting PCB top
            for (p = m3_holes) {
                translate([ox + p[0], oy + p[1], oz + pcb_t + 0.3])
                    cylinder(d = 6.4, h = total_h - (oz + pcb_t + 0.3) - 1.0);
            }
        }

        // M3 self-tapping / brass-insert pilot bores in top bosses
        for (p = m3_holes) {
            translate([ox + p[0], oy + p[1], oz + pcb_t])
                cylinder(d = 2.8, h = 11.0);
        }

        // SIGNATURE TWIN DIP-40 CPU SHOWCASE WINDOW (W65C02S + Z84C00 + Amber/Cyan LEDs!)
        translate([ox + 8.5, oy + 6.5, total_h - roof_t - 1.0])
            rbox(50.5, 57.5, roof_t + 2.0, 3.0);
        // Inner 1.6mm acrylic dust-cover rebate around showcase window
        translate([ox + 6.8, oy + 4.8, total_h - roof_t - 0.1])
            rbox(53.9, 60.9, 1.4, 3.8);

        // Front top-deck tactile button openings (RESET X=71, PAIR X=82, BOOT X=96.5)
        translate([ox + 71.0, oy + 6.2, total_h - roof_t - 1.0]) cylinder(d = 5.4, h = roof_t + 2.0);
        translate([ox + 82.0, oy + 6.2, total_h - roof_t - 1.0]) cylinder(d = 5.4, h = roof_t + 2.0);
        translate([ox + 96.5, oy + 6.2, total_h - roof_t - 1.0]) cylinder(d = 3.2, h = roof_t + 2.0);

        // LED light-pipe viewports (D1 PWR, D2 BT, D5 USB-H)
        translate([ox + 10.5, oy + 74.8, total_h - roof_t - 1.0]) cylinder(d = 2.4, h = roof_t + 2.0);
        translate([ox + 89.0, oy + 5.8,  total_h - roof_t - 1.0]) cylinder(d = 2.4, h = roof_t + 2.0);
        translate([ox + 33.6, oy + 73.8, total_h - roof_t - 1.0]) cylinder(d = 2.4, h = roof_t + 2.0);

        // Retro diagonal/parallel cooling slots over RP2350B & ESP32 (right deck)
        for (vy = [32 : 5.0 : 66]) {
            translate([ox + 72.0, oy + vy, total_h - roof_t - 1.0])
                rbox(52.0, 2.2, roof_t + 2.0, 1.0);
        }

        // Embossed top-deck branding right of CPU showcase window
        translate([ox + 98.0, oy + 20.5, total_h - 0.7])
            linear_extrude(height = 1.0)
                text("JES", size = 8.5, font = "Helvetica:style=Bold", halign = "center", valign = "center");
        translate([ox + 98.0, oy + 12.5, total_h - 0.6])
            linear_extrude(height = 0.9)
                text("65C02 + Z80", size = 3.6, font = "Helvetica:style=Bold", halign = "center", valign = "center");

        rear_cutouts();
        front_cutouts();
    }
}

if (PART == "bottom") {
    console_bottom();
} else if (PART == "top") {
    // Flip top shell upside-down for support-free FDM 3D printing
    translate([0, outer_h, total_h]) rotate([180, 0, 0]) console_top();
} else {
    color([0.16, 0.17, 0.20]) console_bottom();
    color([0.24, 0.26, 0.30]) translate([0, 0, 0.3]) console_top();
}
