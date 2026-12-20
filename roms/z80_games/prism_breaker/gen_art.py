#!/usr/bin/env python3
"""Generate 32 KB 4bpp 9-bit CHR tile atlas + 512-byte $0RGB palette header for Prism Breaker 512."""

import os
import sys

SDK_DIR = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", "z80_sdk"))
sys.path.insert(0, SDK_DIR)
from pack_jez import (
    install_arcade_font,
    pack_tile_8x8,
    put_tile,
    put_sprite_16x16,
    format_palette_c_array,
)

# 8 BG palettes showcase full 9-bit $0RGB jewel ramps for bricks + deep cosmic backdrop!
PALETTES = [
    # BG Pal 0: Deep Cosmic Grid + Brushed Chrome Wall + Gold/White Font
    [0x0001, 0x0012, 0x0113, 0x0124, 0x0223, 0x0334, 0x0445, 0x0556,
     0x0667, 0x0777, 0x0712, 0x0751, 0x0167, 0x0274, 0x0762, 0x0777],
    # BG Pal 1: Ruby & Crimson Gem Bricks
    [0x0001, 0x0200, 0x0401, 0x0612, 0x0723, 0x0744, 0x0766, 0x0777,
     0x0311, 0x0511, 0x0721, 0x0752, 0x0774, 0x0112, 0x0762, 0x0777],
    # BG Pal 2: Solar Amber & Gold Gem Bricks
    [0x0001, 0x0310, 0x0520, 0x0740, 0x0751, 0x0762, 0x0774, 0x0777,
     0x0420, 0x0630, 0x0750, 0x0761, 0x0773, 0x0112, 0x0762, 0x0777],
    # BG Pal 3: Emerald & Jade Gem Bricks
    [0x0001, 0x0021, 0x0041, 0x0152, 0x0263, 0x0474, 0x0676, 0x0777,
     0x0031, 0x0152, 0x0263, 0x0475, 0x0677, 0x0112, 0x0762, 0x0777],
    # BG Pal 4: Aqua Cyan & Electric Blue Gem Bricks
    [0x0001, 0x0023, 0x0035, 0x0156, 0x0267, 0x0477, 0x0677, 0x0777,
     0x0024, 0x0146, 0x0257, 0x0477, 0x0777, 0x0112, 0x0762, 0x0777],
    # BG Pal 5: Amethyst Violet & Magenta Gem Bricks
    [0x0001, 0x0203, 0x0405, 0x0516, 0x0627, 0x0747, 0x0767, 0x0777,
     0x0304, 0x0516, 0x0637, 0x0757, 0x0777, 0x0112, 0x0762, 0x0777],
    # BG Pal 6: Armored Silver (2-Hit) & Indestructible Titanium Bricks
    [0x0001, 0x0112, 0x0223, 0x0334, 0x0445, 0x0556, 0x0667, 0x0777,
     0x0222, 0x0333, 0x0555, 0x0666, 0x0777, 0x0751, 0x0762, 0x0777],
    # BG Pal 7: Bright Arcade Title Marquee Accent (Crimson/Gold)
    [0x0001, 0x0301, 0x0511, 0x0721, 0x0741, 0x0762, 0x0775, 0x0777,
     0x0124, 0x0246, 0x0467, 0x0777, 0x0721, 0x0751, 0x0721, 0x0775],

    # SPR Pal 0 (8): Curved Vaus Paddle (Chrome + Glowing Cyan Core + Crimson Tips)
    [0x0000, 0x0112, 0x0223, 0x0445, 0x0667, 0x0777, 0x0711, 0x0732,
     0x0035, 0x0157, 0x0377, 0x0577, 0x0761, 0x0775, 0x0666, 0x0777],
    # SPR Pal 1 (9): Glowing Energy Ball & Twin Laser Bolts
    [0x0000, 0x0147, 0x0367, 0x0577, 0x0777, 0x0721, 0x0751, 0x0774,
     0x0714, 0x0747, 0x0777, 0x0263, 0x0575, 0x0761, 0x0775, 0x0777],
    # SPR Pal 2 (10): Capsule Multi-Ball (Cyan/Blue)
    [0x0000, 0x0024, 0x0146, 0x0267, 0x0577, 0x0777, 0x0777, 0x0777,
     0x0012, 0x0135, 0x0257, 0x0477, 0x0761, 0x0775, 0x0666, 0x0777],
    # SPR Pal 3 (11): Capsule Laser (Crimson/Gold)
    [0x0000, 0x0300, 0x0510, 0x0721, 0x0752, 0x0775, 0x0777, 0x0777,
     0x0200, 0x0410, 0x0621, 0x0751, 0x0762, 0x0775, 0x0666, 0x0777],
    # SPR Pal 4 (12): Capsule Expand (Emerald)
    [0x0000, 0x0021, 0x0042, 0x0163, 0x0475, 0x0777, 0x0777, 0x0777,
     0x0010, 0x0031, 0x0152, 0x0374, 0x0761, 0x0775, 0x0666, 0x0777],
    # SPR Pal 5 (13): Capsule Slow / Bonus (Amber/Gold)
    [0x0000, 0x0310, 0x0530, 0x0751, 0x0763, 0x0776, 0x0777, 0x0777,
     0x0210, 0x0420, 0x0641, 0x0762, 0x0774, 0x0776, 0x0666, 0x0777],
    # SPR Pal 6 (14): Alien Drifting Saucer (Violet/Neon)
    [0x0000, 0x0203, 0x0415, 0x0627, 0x0747, 0x0777, 0x0167, 0x0477,
     0x0761, 0x0775, 0x0712, 0x0744, 0x0274, 0x0576, 0x0666, 0x0777],
    # SPR Pal 7 (15): Sparkle / Burst
    [0x0000, 0x0410, 0x0730, 0x0751, 0x0762, 0x0774, 0x0777, 0x0477,
     0x0747, 0x0777, 0x0777, 0x0777, 0x0777, 0x0777, 0x0777, 0x0777],
]


def build_chr_32k() -> bytes:
    chr_buf = bytearray(32768)
    install_arcade_font(chr_buf, fg_hi=15, fg_lo=14, shadow=1)

    # --- BG Tiles (64..85) ---
    # 64: Deep Cosmic Hex/Grid Background Tile (Pal 0)
    put_tile(chr_buf, 64, pack_tile_8x8([
        "21111111",
        "10000000",
        "10000000",
        "10000000",
        "10002000",
        "10000000",
        "10000000",
        "10000000",
    ]))
    # 65: Vertical Brushed Chrome Arena Border (Pal 0)
    put_tile(chr_buf, 65, pack_tile_8x8([
        "46899754",
        "46899754",
        "46899754",
        "45788644",
        "46899754",
        "46899754",
        "46899754",
        "45677544",
    ]))
    # 66: Horizontal Brushed Chrome Top Bar (Pal 0)
    put_tile(chr_buf, 66, pack_tile_8x8([
        "44444444",
        "66666666",
        "88888888",
        "99999999",
        "88888888",
        "66666666",
        "55555555",
        "44444444",
    ]))
    # 67: Corner Chrome Rivet Joint (Pal 0)
    put_tile(chr_buf, 67, pack_tile_8x8([
        "45677654",
        "57899875",
        "68988986",
        "79866897",
        "79866897",
        "68988986",
        "57899875",
        "45677654",
    ]))
    # 68..69: Standard Shaded 9-Bit Jewel Brick (16x8 = Left tile 68 + Right tile 69)
    put_tile(chr_buf, 68, pack_tile_8x8([
        "77777777",
        "76666666",
        "65555555",
        "54444444",
        "43333333",
        "32222222",
        "21111111",
        "00000000",
    ]))
    put_tile(chr_buf, 69, pack_tile_8x8([
        "77777761",
        "66666541",
        "55555431",
        "44444321",
        "33333221",
        "22222211",
        "11111111",
        "00000000",
    ]))
    # 70..71: Armored Cracked/Riveted Silver Brick (Left 70, Right 71)
    put_tile(chr_buf, 70, pack_tile_8x8([
        "77777777",
        "76555555",
        "65755555",
        "54444444",
        "43733333",
        "32222222",
        "21111111",
        "00000000",
    ]))
    put_tile(chr_buf, 71, pack_tile_8x8([
        "77777761",
        "55555541",
        "55557531",
        "44444321",
        "33337221",
        "22222211",
        "11111111",
        "00000000",
    ]))
    # 72: Dark HUD bar solid
    put_tile(chr_buf, 72, pack_tile_8x8(["11111111"] * 8))

    # --- SPRITE BANK (Tiles 512..1023, JPU_SPR_BANK_HI = 1) ---
    S = 512

    # 0x00..0x03 (8x8): Curved Vaus Paddle Pieces (Left Cap, Mid Core, Right Cap, Laser Cap)
    put_tile(chr_buf, S + 0x00, pack_tile_8x8([  # Left Cap
        "...67555",
        "..675444",
        ".67439AA",
        "67439ABB",
        "67439ABB",
        ".673289A",
        "..622222",
        "...11111",
    ]))
    put_tile(chr_buf, S + 0x01, pack_tile_8x8([  # Center Glowing Core
        "55555555",
        "44444444",
        "AAAAAAAA",
        "BBBBBBBB",
        "BBBBBBBB",
        "99999999",
        "22222222",
        "11111111",
    ]))
    put_tile(chr_buf, S + 0x02, pack_tile_8x8([  # Right Cap
        "55576...",
        "444576..",
        "AA93476.",
        "BBA93476",
        "BBA93476",
        "A982376.",
        "222226..",
        "11111...",
    ]))
    put_tile(chr_buf, S + 0x03, pack_tile_8x8([  # Laser Left Cap (with red cannon tip!)
        "..CD....",
        "..675555",
        ".67439AA",
        "67439ABB",
        "67439ABB",
        ".673289A",
        "..622222",
        "...11111",
    ]))
    put_tile(chr_buf, S + 0x04, pack_tile_8x8([  # Laser Right Cap
        "....DC..",
        "555576..",
        "AA93476.",
        "BBA93476",
        "BBA93476",
        "A982376.",
        "222226..",
        "11111...",
    ]))

    # 0x05 (8x8): Glowing Energy Ball (6x6 centered)
    put_tile(chr_buf, S + 0x05, pack_tile_8x8([
        "..2332..",
        ".234432.",
        "23444332",
        "23443322",
        ".233322.",
        "..1221..",
        "........",
        "........",
    ]))
    # 0x06 (8x8): Twin Laser Bolt
    put_tile(chr_buf, S + 0x06, pack_tile_8x8([
        "...77...",
        "..6776..",
        "..5665..",
        "..5665..",
        "..5665..",
        "...55...",
        "........",
        "........",
    ]))
    # 0x07 (8x8): Sparkle Pop
    put_tile(chr_buf, S + 0x07, pack_tile_8x8([
        "...66...",
        ".4.55.4.",
        "..5665..",
        "65666656",
        "..5665..",
        ".4.55.4.",
        "...66...",
        "........",
    ]))

    # 0x10..0x17: Falling Power-Up Capsules (16x8 = 2 sprites or 16x16 centered)
    def make_capsule(letter_rows):
        g = ["................"] * 16
        g[4] = "..123455554321.."
        g[5] = ".12345666654321."
        g[6] = "12345" + letter_rows[0] + "54321"
        g[7] = "12345" + letter_rows[1] + "54321"
        g[8] = "12345" + letter_rows[2] + "54321"
        g[9] = "12345" + letter_rows[3] + "54321"
        g[10] = ".12344444444321."
        g[11] = "..112222222211.."
        return g

    put_sprite_16x16(chr_buf, S + 0x20, make_capsule([  # 'M' Multi-ball
        "644446", "664466", "646646", "644446"
    ]))
    put_sprite_16x16(chr_buf, S + 0x22, make_capsule([  # 'L' Laser
        "464444", "464444", "464444", "466664"
    ]))
    put_sprite_16x16(chr_buf, S + 0x24, make_capsule([  # 'E' Expand
        "466664", "464444", "466644", "466664"
    ]))
    put_sprite_16x16(chr_buf, S + 0x26, make_capsule([  # 'S' Slow / Bonus
        "466664", "464444", "446664", "466664"
    ]))

    # 0x28 (16x16): Drifting Arcade Alien Saucer
    put_sprite_16x16(chr_buf, S + 0x28, [
        "................",
        ".....234432.....",
        "...2346776432...",
        "..234675576432..",
        ".12344444444321.",
        "1238934894389321",
        "1233333333333321",
        ".12234444443221.",
        "...1223333221...",
        "....12....21....",
        "................",
        "................",
        "................",
        "................",
        "................",
        "................",
    ])

    return bytes(chr_buf)


def generate_assets():
    here = os.path.dirname(os.path.abspath(__file__))
    hdr_path = os.path.join(here, "art_palettes.h")
    with open(hdr_path, "w", encoding="utf-8") as f:
        f.write("#ifndef PRISM_BREAKER_PALETTES_H\n#define PRISM_BREAKER_PALETTES_H\n")
        f.write("#include <stdint.h>\n\n")
        f.write(format_palette_c_array("PRISM_PALETTES", PALETTES))
        f.write("\n#endif\n")
    return build_chr_32k()


if __name__ == "__main__":
    data = generate_assets()
    print(f"Generated Prism Breaker 512 CHR: {len(data)} bytes + art_palettes.h")
