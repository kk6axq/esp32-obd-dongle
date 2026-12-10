// ESP32CAN OBD-II dongle housing - two printed parts, no fasteners.
//
//   shell : a sleeve closed at the USB end.  It slides onto the assembly along
//           the long axis; two rails plus an end lip sit in the slot that runs
//           round the OBD connector.  Constant section along X, so it prints
//           standing on its closed (USB) end with no supports.
//   cap   : closes the open end, puts a fourth lip in the slot and snaps into
//           the shell with two barbed arms (release: press the barbs in through
//           the side windows).
//
// Frame: origin at board centre, X = long axis (USB-C at -X), Z = 0 on the PCB
// top face (Xiao side), connector hangs down in -Z.
// All board numbers come from pcb_params.scad (run gen_params.py).

include <pcb_params.scad>

part = "assembly";   // shell | cap | assembly | exploded | section_x | section_y | check | print | clash_shell | clash_cap | clash_parts

/* [Measured on the real parts - not in the KiCad model] */
conn_band   = 2.0;    // PCB mating face down to the top of the slot
slot_h      = 1.8;    // slot height (Z)
slot_d      = 1.8;    // slot depth, all the way round
xiao_gap    = 6.75;   // PCB top face to Xiao PCB bottom face

/* [Shell] */
wall        = 1.6;    // side walls (upper), end walls, roof
clr         = 0.2;    // housing to PCB / connector outline, per side
xiao_clr    = 0.3;    // housing to Xiao PCB edge, per side
slot_clr_z  = 0.1;    // rail to slot faces, top and bottom
slot_clr_d  = 0.2;    // rail tip to slot floor
r_top       = 2.5;    // outer rounding, roof edges
r_bot       = 0.8;    // outer rounding, bottom edges
r_plan      = 2.0;    // outer rounding, vertical corners

/* [USB-C opening: sized for the plug overmould, which has to enter the wall] */
plug_w      = 12.6;
plug_h      = 7.0;
plug_r      = 2.5;
plug_roof   = 1.0;    // minimum material left above the opening

/* [Snap] */
arm_t       = 1.2;
arm_clr     = 0.15;   // arm to shell wall
arm_tip_gap = 1.0;    // arm tip to the end of the Xiao
barb_h      = 0.7;
barb_len    = 2.6;
barb_ramp   = 1.7;

$fs = 0.3; $fa = 4;
eps = 0.01;

// ---------------------------------------------------------------- derived
z_pcb_bot   = -pcb_t;
z_slot_top  = z_pcb_bot - conn_band;
z_slot_bot  = z_slot_top - slot_h;
z_rail_top  = z_slot_top - slot_clr_z;
z_bot       = z_slot_bot + slot_clr_z;          // housing underside

z_xiao_bot  = xiao_gap;
z_xiao_top  = z_xiao_bot + xiao_t;
z_usb_top   = z_xiao_top + xiao_usb_h;
z_usb_c     = z_xiao_top + xiao_usb_h / 2;
z_step      = 0;                                // cavity widens above the PCB top face: the Xiao AND its
                                                // 2.54 mm header strips are wider than the carrier PCB
z_roof_in   = max(z_usb_top + 0.5, z_usb_c + plug_h / 2 + plug_roof - wall);
z_top       = z_roof_in + wall;

xiao_cx     = xiao_x + xiao_dx;
x_xiao_min  = xiao_cx - xiao_len / 2;
x_xiao_max  = xiao_cx + xiao_len / 2;
x_usb_face  = x_xiao_min - xiao_usb_over;

x_in_min    = -pcb_len / 2 - clr;               // cavity, USB end
x_in_max    =  pcb_len / 2 + clr;               // cavity, cap end = shell/cap split
x_out_min   = x_in_min - wall;
x_out_max   = x_in_max + wall;

y_in_lo     = pcb_w / 2 + clr;                  // cavity half width at PCB/connector
y_in_hi     = max(y_in_lo, xiao_w / 2 + xiao_clr); // ... at the Xiao
y_out       = y_in_hi + wall;
y_rail      = pcb_w / 2 - slot_d + slot_clr_d;  // rail tip
x_lip       = pcb_len / 2 - slot_d + slot_clr_d;// end-lip tip

arm_y       = y_in_hi - arm_clr;                // arm outer face
arm_x_tip   = x_xiao_max + arm_tip_gap;
arm_z0      = z_xiao_bot - 0.75;                // above the SMD parts on the carrier
arm_z1      = z_roof_in - 1.2;                  // below the rounded roof corner
barb_x0     = arm_x_tip + 0.4;
barb_x1     = barb_x0 + barb_len;
barb_z0     = arm_z0 + 1.0;
barb_z1     = arm_z1 - 0.8;

// ---------------------------------------------------------------- checks
assert(z_top - (z_usb_c + plug_h / 2) >= plug_roof - eps, "no material above the USB opening");
assert(plug_w / 2 + 1 < y_in_hi, "USB opening wider than the cavity");
assert(y_rail < pcb_w / 2 - 0.8, "rails barely engage the slot");
assert(arm_z0 > 3.0, "snap arms would foul parts on the carrier PCB");
assert(x_in_max - barb_x1 > 4, "snap arms too short");
assert(arm_y - arm_t > 0 && barb_h < wall, "barb deeper than the wall");
arm_len = x_in_max - (barb_x0 + barb_ramp);
strain  = 1.5 * arm_t * barb_h / (arm_len * arm_len);
echo(str("outer size  X ", x_out_max - x_out_min, "  Y ", 2 * y_out, "  Z ", z_top - z_bot));
echo(str("rail engagement in slot ", pcb_w / 2 - y_rail, " mm, rail thickness ", z_rail_top - z_bot));
echo(str("USB receptacle face is ", x_usb_face - x_out_min, " mm behind the outer wall face"));
echo(str("snap arm length ", arm_len, " mm, peak strain ", round(strain * 1000) / 10, " %"));
if (strain > 0.015) echo("WARNING: snap arm strain above 1.5 % - lengthen the arm or reduce barb_h");

// ---------------------------------------------------------------- helpers
// extrude a 2D shape drawn in (Y,Z) along X from x0 to x1
module xprism(x0, x1) { translate([x0, 0, 0]) rotate([90, 0, 90]) linear_extrude(x1 - x0) children(); }
module rrect(x0, y0, x1, y1, r) {
    hull() for (p = [[x0 + r, y0 + r], [x1 - r, y0 + r], [x0 + r, y1 - r], [x1 - r, y1 - r]]) translate(p) circle(r);
}
module box(x0, x1, y0, y1, z0, z1) { translate([x0, y0, z0]) cube([x1 - x0, y1 - y0, z1 - z0]); }

module outer_profile() {            // (Y,Z)
    hull() {
        for (s = [-1, 1]) {
            translate([s * (y_out - r_top), z_top - r_top]) circle(r_top);
            translate([s * (y_out - r_bot), z_bot + r_bot]) circle(r_bot);
        }
    }
}
module body_outer() {
    intersection() {
        xprism(x_out_min, x_out_max) outer_profile();
        translate([0, 0, z_bot - 1]) linear_extrude(z_top - z_bot + 2)
            rrect(x_out_min, -y_out, x_out_max, y_out, r_plan);
    }
}

// ---------------------------------------------------------------- shell
module cavity() {
    // connector band + PCB + parts under the Xiao
    box(x_in_min, x_in_max + 1, -y_in_lo, y_in_lo, z_rail_top, z_step + eps);
    // Xiao level
    xprism(x_in_min, x_in_max + 1) hull() {
        translate([-y_in_hi, z_step]) square([2 * y_in_hi, eps]);
        for (s = [-1, 1]) translate([s * (y_in_hi - 1), z_roof_in - 1]) circle(1);
    }
    // gap between the rails; stops short at the USB end to leave the end lip
    box(-x_lip, x_in_max + 1, -y_rail, y_rail, z_bot - 1, z_rail_top + eps);
}
module usb_opening() {
    xprism(x_out_min - 1, x_in_min + eps) translate([0, z_usb_c])
        rrect(-plug_w / 2, -plug_h / 2, plug_w / 2, plug_h / 2, plug_r);
    // 0.5 mm lead-in on the outside (also hides elephant foot: this face is on the bed)
    hull() {
        xprism(x_out_min - eps, x_out_min) translate([0, z_usb_c])
            rrect(-plug_w / 2 - 0.5, -plug_h / 2 - 0.5, plug_w / 2 + 0.5, plug_h / 2 + 0.5, plug_r + 0.5);
        xprism(x_out_min + 0.5, x_out_min + 0.5 + eps) translate([0, z_usb_c])
            rrect(-plug_w / 2, -plug_h / 2, plug_w / 2, plug_h / 2, plug_r);
    }
}
module snap_windows() {
    for (s = [-1, 1]) scale([1, s, 1])
        box(barb_x0 - 0.3, barb_x1 + 0.1, y_in_hi - 0.3, y_out + 1, barb_z0 - 0.3, barb_z1 + 0.3);
}
module rail_leadin() {              // ease the rails onto the connector
    for (s = [-1, 1]) scale([1, s, 1]) hull() {
        box(x_in_max - eps, x_in_max, y_rail - 0.6, y_rail + eps, z_bot - 1, z_rail_top);
        box(x_in_max - 1.5, x_in_max - 1.5 + eps, y_rail - eps, y_rail, z_bot - 1, z_rail_top);
    }
}
module shell() {
    difference() {
        intersection() { body_outer(); box(x_out_min - 1, x_in_max, -50, 50, -50, 50); }
        cavity();
        usb_opening();
        snap_windows();
        rail_leadin();
    }
}

// ---------------------------------------------------------------- cap
module cap_arm() {                  // +Y arm
    translate([0, 0, arm_z0]) linear_extrude(arm_z1 - arm_z0) {
        polygon([[x_in_max + eps, arm_y], [arm_x_tip + 0.5, arm_y], [arm_x_tip, arm_y - 0.5],
                 [arm_x_tip, arm_y - arm_t], [x_in_max - 2.0, arm_y - arm_t],
                 [x_in_max + eps, arm_y - arm_t - 2.0]]);          // root gusset
    }
    translate([0, 0, barb_z0]) linear_extrude(barb_z1 - barb_z0)
        polygon([[barb_x0, arm_y - eps], [barb_x0 + barb_ramp, arm_y + barb_h],
                 [barb_x1 - 0.15, arm_y + barb_h], [barb_x1, arm_y - eps]]);
}
module cap() {
    intersection() { body_outer(); box(x_in_max, x_out_max + 1, -50, 50, -50, 50); }
    // lip into the slot at this end, between the shell rails
    box(x_lip, x_in_max + eps, -(y_rail - 0.15), y_rail - 0.15, z_bot, z_rail_top);
    for (s = [-1, 1]) scale([1, s, 1]) cap_arm();
}

// ---------------------------------------------------------------- device mock
module outline(inset = 0) {
    rrect(-pcb_len / 2 + inset, -pcb_w / 2 + inset, pcb_len / 2 - inset, pcb_w / 2 - inset, max(pcb_r - inset, 0.05));
}
module device() {
    color("darkgreen") translate([0, 0, z_pcb_bot]) linear_extrude(pcb_t) outline();
    color("dimgray") {
        translate([0, 0, z_slot_top]) linear_extrude(conn_band) outline();          // band above slot
        translate([0, 0, z_slot_bot]) linear_extrude(slot_h) outline(slot_d);       // slot floor
        translate([0, 0, z_slot_bot - 14]) linear_extrude(14) outline();            // rest of connector
    }
    color("silver") {                                                              // press-fit tails, SMD parts
        for (y = [-4.3, 4.3]) box(-14.6, 14.6, y - 0.4, y + 0.4, 0, 2.4);
        box(3, 18, -8.3, 8.3, 0, 2.4);
    }
    color("black") for (s = [-1, 1])                                               // pin headers
        box(xiao_x - 8.9, xiao_x + 8.9, s * 7.62 - 1.27, s * 7.62 + 1.27, 0, z_xiao_bot);
    color("crimson") box(x_xiao_min, x_xiao_max, -xiao_w / 2, xiao_w / 2, z_xiao_bot, z_xiao_top);
    color("gainsboro") {
        box(x_usb_face, x_usb_face + xiao_usb_len, -xiao_usb_w / 2, xiao_usb_w / 2, z_xiao_top, z_usb_top);
        box(x_usb_face + xiao_usb_len + 0.5, x_xiao_max - 4, -6.3, 6.3, z_xiao_top, z_xiao_top + xiao_parts_h);
        for (s = [-1, 1]) box(xiao_x - 8.9, xiao_x + 8.9, s * 7.62 - 0.9, s * 7.62 + 0.9, z_xiao_top, z_xiao_top + 1.2); // solder
    }
}

// ---------------------------------------------------------------- views
module assembly() { device(); color("orange", 0.55) render() shell(); color("steelblue", 0.7) render() cap(); }
module cut(axis, at) {
    difference() {
        children();
        if (axis == "x") box(at - 200, at, -200, 200, -200, 200);
        else             box(-200, 200, at - 200, at, -200, 200);
    }
}

if (part == "shell") render() shell();
else if (part == "cap") render() cap();
else if (part == "assembly") assembly();
else if (part == "exploded") { device(); color("orange") translate([-30, 0, 0]) render() shell(); color("steelblue") translate([25, 0, 0]) render() cap(); }
else if (part == "section_y") cut("y", 0) { device(); color("orange") render() shell(); color("steelblue") render() cap(); }
else if (part == "section_y2") cut("y", -8.0) { device(); color("orange") render() shell(); color("steelblue") render() cap(); }
else if (part == "section_x") cut("x", xiao_cx) { device(); color("orange") render() shell(); color("steelblue") render() cap(); }
else if (part == "section_z") difference() { union() { device(); color("orange") render() shell(); color("steelblue") render() cap(); } box(-200, 200, -200, 200, (barb_z0 + barb_z1) / 2, 200); }
else if (part == "check") { device(); color("orange") render() shell(); color("steelblue") render() cap(); }
else if (part == "parts") { color("orange") render() shell(); color("steelblue") translate([12, 0, 0]) render() cap(); }
else if (part == "print") {
    translate([0, 0, -x_out_min]) rotate([0, -90, 0]) render() shell();              // closed USB end on the bed
    translate([30, 0, x_out_max]) rotate([0, 90, 0]) render() cap();                 // outer face on the bed
}
else if (part == "clash_shell") intersection() { shell(); device(); }
else if (part == "clash_cap")   intersection() { render() cap(); device(); }
else if (part == "clash_parts") intersection() { render() shell(); translate([-0.02, 0, 0]) render() cap(); box(-50, x_in_max - 0.05, -50, 50, -50, 50); }
