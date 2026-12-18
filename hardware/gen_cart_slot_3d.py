#!/usr/bin/env python3
"""
Generate dimensionally accurate VRML 2.0 (.wrl) 3D models for KiCad 10:
  - NES_72Pin_Slot_2.50mm.wrl  (2x36 pins, 2.50mm pitch, 5.00mm row spacing)
  - SMS_50Pin_Slot_2.54mm.wrl  (2x25 pins, 2.54mm pitch, 5.08mm row spacing)

KiCad VRML 2.0 scale convention: 1 VRML unit = 2.54 mm (0.1 inch).
All boxes are generated in millimeters and divided by 2.54 so KiCad imports them
at 1:1 true scale with Scale = (1, 1, 1).
"""

import os

SCALE = 2.54  # mm per KiCad VRML unit


def vrml_box(cx, cy, cz, sx, sy, sz, mat_name):
    return f"""Transform {{
  translation {cx/SCALE:.5f} {cy/SCALE:.5f} {cz/SCALE:.5f}
  children [
    Shape {{
      appearance Appearance {{ material USE {mat_name} }}
      geometry Box {{ size {sx/SCALE:.5f} {sy/SCALE:.5f} {sz/SCALE:.5f} }}
    }}
  ]
}}"""


def generate_card_edge_wrl(
    out_path: str,
    pins_per_row: int,
    pitch: float,
    row_spacing: float,
    body_len: float,
    body_w: float,
    body_h: float,
    slot_len: float,
    slot_w: float,
    slot_depth: float,
):
    parts = [
        "#VRML V2.0 utf8",
        "# Parametric Vertical Card-Edge Cartridge Slot for KiCad 10",
        "Group {",
        "  children [",
        "    # Material library anchors (zero-size dummy holders)",
        "    Shape {",
        "      appearance Appearance {",
        "        material DEF MAT_BODY Material {",
        "          diffuseColor 0.11 0.11 0.12",
        "          specularColor 0.25 0.25 0.27",
        "          shininess 0.35",
        "        }",
        "      }",
        "    }",
        "    Shape {",
        "      appearance Appearance {",
        "        material DEF MAT_SLOT Material {",
        "          diffuseColor 0.04 0.04 0.05",
        "          specularColor 0.05 0.05 0.05",
        "          shininess 0.1",
        "        }",
        "      }",
        "    }",
        "    Shape {",
        "      appearance Appearance {",
        "        material DEF MAT_GOLD Material {",
        "          diffuseColor 0.86 0.68 0.22",
        "          specularColor 0.95 0.85 0.45",
        "          shininess 0.85",
        "        }",
        "      }",
        "    }",
        "    Shape {",
        "      appearance Appearance {",
        "        material DEF MAT_TIN Material {",
        "          diffuseColor 0.78 0.80 0.82",
        "          specularColor 0.90 0.90 0.92",
        "          shininess 0.75",
        "        }",
        "      }",
        "    }",
    ]

    # 1. Main PBT housing base below slot cavity
    base_h = body_h - slot_depth
    parts.append(vrml_box(0.0, 0.0, base_h * 0.5, body_len, body_w, base_h, "MAT_BODY"))

    # 2. Front & Back long walls forming the recessed card slot cavity
    wall_t = (body_w - slot_w) * 0.5
    wall_cz = base_h + slot_depth * 0.5
    wall_cy = (slot_w + wall_t) * 0.5
    parts.append(vrml_box(0.0, +wall_cy, wall_cz, body_len, wall_t, slot_depth, "MAT_BODY"))
    parts.append(vrml_box(0.0, -wall_cy, wall_cz, body_len, wall_t, slot_depth, "MAT_BODY"))

    # 3. Left & Right end caps closing the card slot cavity
    end_len = (body_len - slot_len) * 0.5
    end_cx = (slot_len + end_len) * 0.5
    parts.append(vrml_box(+end_cx, 0.0, wall_cz, end_len, slot_w, slot_depth, "MAT_BODY"))
    parts.append(vrml_box(-end_cx, 0.0, wall_cz, end_len, slot_w, slot_depth, "MAT_BODY"))

    # 4. Subtle dark floor inside the card slot + top rim lip detail
    parts.append(vrml_box(0.0, 0.0, base_h + 0.15, slot_len - 0.2, slot_w - 0.1, 0.3, "MAT_SLOT"))
    # Slight lower mounting standoffs at ends
    parts.append(vrml_box(+end_cx, 0.0, 0.6, end_len + 0.6, body_w + 0.8, 1.2, "MAT_BODY"))
    parts.append(vrml_box(-end_cx, 0.0, 0.6, end_len + 0.6, body_w + 0.8, 1.2, "MAT_BODY"))

    # 5. Gold spring contacts inside slot & tin-plated through-hole solder tails below PCB
    x0 = -0.5 * (pins_per_row - 1) * pitch
    tail_len = 3.2  # extends 1.6mm below 1.6mm PCB
    for i in range(pins_per_row):
        px = x0 + i * pitch
        for sign in (-1.0, +1.0):
            # Gold spring contact finger visible inside the card slot
            parts.append(vrml_box(
                px, sign * (slot_w * 0.5 - 0.32), base_h + slot_depth * 0.52,
                0.75, 0.55, slot_depth * 0.82, "MAT_GOLD"
            ))
            # Solder tail at exact pad coordinate (px, sign * row_spacing/2)
            parts.append(vrml_box(
                px, sign * (row_spacing * 0.5), -tail_len * 0.5 + 0.2,
                0.62, 0.42, tail_len, "MAT_TIN"
            ))
        # Tiny vertical PBT separator ribs between contacts along the inner walls
        if i < pins_per_row - 1:
            rx = px + 0.5 * pitch
            for sign in (-1.0, +1.0):
                parts.append(vrml_box(
                    rx, sign * (slot_w * 0.5 - 0.18), base_h + slot_depth * 0.55,
                    0.45, 0.35, slot_depth * 0.86, "MAT_BODY"
                ))

    parts.append("  ]")
    parts.append("}")

    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with open(out_path, "w") as f:
        f.write("\n".join(parts) + "\n")
    print(f"Generated 3D VRML model: {out_path} ({os.path.getsize(out_path)} bytes)")


if __name__ == "__main__":
    base = os.path.join(os.path.dirname(os.path.abspath(__file__)), "3dmodels")
    generate_card_edge_wrl(
        os.path.join(base, "NES_72Pin_Slot_2.50mm.wrl"),
        pins_per_row=36,
        pitch=2.50,
        row_spacing=5.00,
        body_len=97.0,
        body_w=9.8,
        body_h=15.4,
        slot_len=91.0,
        slot_w=2.4,
        slot_depth=10.5,
    )
    generate_card_edge_wrl(
        os.path.join(base, "SMS_50Pin_Slot_2.54mm.wrl"),
        pins_per_row=25,
        pitch=2.54,
        row_spacing=5.08,
        body_len=71.0,
        body_w=9.4,
        body_h=15.4,
        slot_len=65.0,
        slot_w=2.4,
        slot_depth=10.5,
    )
