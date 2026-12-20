#!/usr/bin/env python3
"""Generate 32 KB 4bpp 9-bit CHR tile atlas + 512-byte $0RGB palette header for Pacific 1943."""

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

# 16 x 16-entry 9-bit $0RGB hardware palettes
PALETTES = [
    # BG0/1 Pal 0: Deep Pacific Ocean + Bright Gold Arcade HUD Font (14/15)
    [0x0013, 0x0012, 0x0024, 0x0025, 0x0036, 0x0147, 0x0257, 0x0467,
     0x0577, 0x0123, 0x0711, 0x0751, 0x0274, 0x0477, 0x0762, 0x0776],
    # BG1 Pal 1: Tropical Pacific Atolls & Jungle Islands
    [0x0013, 0x0024, 0x0146, 0x0266, 0x0476, 0x0652, 0x0763, 0x0774,
     0x0131, 0x0141, 0x0252, 0x0362, 0x0473, 0x0231, 0x0762, 0x0777],
    # BG1 Pal 2: Aircraft Carrier Deck (USS HORNET steel + yellow runway markings)
    [0x0013, 0x0112, 0x0223, 0x0334, 0x0445, 0x0556, 0x0761, 0x0773,
     0x0711, 0x0666, 0x0777, 0x0122, 0x0322, 0x0531, 0x0762, 0x0777],
    # BG0 Pal 3: Sunlit Volumetric High-Altitude Clouds (transparent idx 0!)
    [0x0000, 0x0235, 0x0346, 0x0456, 0x0567, 0x0677, 0x0777, 0x0777,
     0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0762, 0x0777],
    # BG0 Pal 4: Red/Gold Alert Banner & Title Accents
    [0x0000, 0x0200, 0x0400, 0x0610, 0x0721, 0x0741, 0x0762, 0x0775,
     0x0112, 0x0235, 0x0467, 0x0777, 0x0731, 0x0752, 0x0721, 0x0775],
    [0x0000],
    [0x0000],
    [0x0000],
    # SPR Pal 0 (8): Player P-38 Lightning (Silver/Blue Alloy + Crimson Tail + Canopy + Prop)
    [0x0000, 0x0112, 0x0234, 0x0345, 0x0567, 0x0677, 0x0777, 0x0147,
     0x0377, 0x0711, 0x0500, 0x0751, 0x0773, 0x0444, 0x0665, 0x0777],
    # SPR Pal 1 (9): Green Zero Fighter & Heavy Bomber (Olive Camo + Red Hinomaru)
    [0x0000, 0x0121, 0x0131, 0x0242, 0x0352, 0x0463, 0x0574, 0x0146,
     0x0377, 0x0711, 0x0500, 0x0761, 0x0774, 0x0222, 0x0555, 0x0777],
    # SPR Pal 2 (10): Red Ace Squadron (Crimson + Gold Trim)
    [0x0000, 0x0200, 0x0400, 0x0510, 0x0711, 0x0732, 0x0754, 0x0147,
     0x0477, 0x0761, 0x0774, 0x0751, 0x0776, 0x0311, 0x0666, 0x0777],
    # SPR Pal 3 (11): Giant Boss "AYAKO" (Armored Gunmetal + Glowing Engines + Crimson Accents)
    [0x0000, 0x0112, 0x0223, 0x0334, 0x0445, 0x0556, 0x0667, 0x0142,
     0x0263, 0x0711, 0x0500, 0x0750, 0x0772, 0x0232, 0x0777, 0x0777],
    # SPR Pal 4 (12): Bullets, Plasma Pearls & POW Medal
    [0x0000, 0x0310, 0x0720, 0x0751, 0x0773, 0x0777, 0x0603, 0x0715,
     0x0747, 0x0157, 0x0377, 0x0162, 0x0374, 0x0711, 0x0761, 0x0777],
    # SPR Pal 5 (13): Fireball Explosions (White-Hot -> Yellow -> Orange -> Crimson -> Smoke)
    [0x0000, 0x0211, 0x0410, 0x0620, 0x0730, 0x0751, 0x0762, 0x0774,
     0x0777, 0x0322, 0x0532, 0x0741, 0x0776, 0x0111, 0x0666, 0x0777],
    # SPR Pal 6 (14): Bright Hit-Flash White/Gold
    [0x0000] + [0x0777] * 15,
    # SPR Pal 7 (15): Wingman Escort (Cyan-Gold Elite)
    [0x0000, 0x0123, 0x0146, 0x0267, 0x0477, 0x0677, 0x0777, 0x0751,
     0x0774, 0x0711, 0x0500, 0x0761, 0x0775, 0x0345, 0x0666, 0x0777],
]


def build_chr_32k() -> bytes:
    chr_buf = bytearray(32768)

    # Tiles 0..63: Arcade 8x8 Shaded Font (ASCII 32..95)
    install_arcade_font(chr_buf, fg_hi=15, fg_lo=14, shadow=1)

    # --- BG Tiles (64..127) ---
    # 64..67: Deep Pacific Ocean wave variants (4 tiles for rich non-repeating texture)
    put_tile(chr_buf, 64, pack_tile_8x8([
        "22223222",
        "22334322",
        "22222222",
        "22222232",
        "22222343",
        "22222222",
        "23222222",
        "34322222",
    ]))
    put_tile(chr_buf, 65, pack_tile_8x8([
        "22222222",
        "23453222",
        "22232222",
        "22222222",
        "22223432",
        "22222222",
        "22222234",
        "22222222",
    ]))
    put_tile(chr_buf, 66, pack_tile_8x8([
        "22222222",
        "22222343",
        "22222222",
        "23464222",
        "22232222",
        "22222222",
        "22234322",
        "22222222",
    ]))
    put_tile(chr_buf, 67, pack_tile_8x8([
        "22232222",
        "22343222",
        "22222222",
        "22222222",
        "22222232",
        "23454222",
        "22222222",
        "22222222",
    ]))

    # 68..75: Tropical Atoll Island tiles (Pal 1 — continuous lush textures!)
    put_tile(chr_buf, 68, pack_tile_8x8([  # Continuous shallow turquoise reef
        "22333222",
        "23443322",
        "22333332",
        "22234432",
        "22333322",
        "23432223",
        "22332234",
        "22222223",
    ]))
    put_tile(chr_buf, 69, pack_tile_8x8([  # Continuous warm sandy beach
        "66656666",
        "67666656",
        "66667666",
        "56666665",
        "66766566",
        "66666676",
        "65667666",
        "66666656",
    ]))
    put_tile(chr_buf, 70, pack_tile_8x8([  # Lush palm jungle canopy
        "89AAB988",
        "9ABCCBA9",
        "ABCBCBBA",
        "ABBBCCBA",
        "9AABBB98",
        "89ABCCBA",
        "89AABBA9",
        "889AA988",
    ]))
    put_tile(chr_buf, 71, pack_tile_8x8([  # Jungle highlight palm center
        "9ABCCBA9",
        "ABCCDCBA",
        "BCDDDCBA",
        "ABCDDCBA",
        "ABCCCB98",
        "9ABCCBA9",
        "9ABBBA98",
        "89AAA988",
    ]))

    # 76..83: Aircraft Carrier Flight Deck tiles (Pal 2)
    put_tile(chr_buf, 76, pack_tile_8x8([  # Carrier deck steel left edge
        "01233333",
        "01833333",
        "01833333",
        "01933333",
        "01933333",
        "01833333",
        "01833333",
        "01233333",
    ]))
    put_tile(chr_buf, 77, pack_tile_8x8([  # Carrier deck steel plank
        "33333333",
        "34333343",
        "33333333",
        "22222222",
        "33333333",
        "33433333",
        "33333333",
        "22222222",
    ]))
    put_tile(chr_buf, 78, pack_tile_8x8([  # Carrier deck center yellow runway stripe
        "33367333",
        "33367333",
        "33367333",
        "22267222",
        "33367333",
        "33367333",
        "33333333",
        "22222222",
    ]))
    put_tile(chr_buf, 79, pack_tile_8x8([  # Carrier deck right edge + island tower trim
        "33333210",
        "33333810",
        "33333810",
        "33333910",
        "33333910",
        "33333810",
        "33333810",
        "33333210",
    ]))
    put_tile(chr_buf, 80, pack_tile_8x8([  # Carrier bow tip left
        "00001233",
        "00012333",
        "00123333",
        "01233333",
        "01833333",
        "01833333",
        "01933333",
        "01233333",
    ]))
    put_tile(chr_buf, 81, pack_tile_8x8([  # Carrier bow tip right
        "33210000",
        "33321000",
        "33332100",
        "33333210",
        "33333810",
        "33333810",
        "33333910",
        "33333210",
    ]))

    # 84..89: Volumetric High-Altitude Clouds on BG0 (Pal 3, transparent idx 0)
    put_tile(chr_buf, 84, pack_tile_8x8([  # Cloud TL
        "........",
        "....3455",
        "..345666",
        ".3456677",
        "23566777",
        "23456677",
        "12345666",
        "12234556",
    ]))
    put_tile(chr_buf, 85, pack_tile_8x8([  # Cloud TM
        "..456654",
        ".4567765",
        "45677776",
        "56777777",
        "56777777",
        "45677776",
        "34566776",
        "23456665",
    ]))
    put_tile(chr_buf, 86, pack_tile_8x8([  # Cloud TR
        "543.....",
        "6543....",
        "76543...",
        "776543..",
        "7765432.",
        "6654321.",
        "6543211.",
        "543211..",
    ]))
    put_tile(chr_buf, 87, pack_tile_8x8([  # Cloud BL
        "12345666",
        ".1234556",
        "..123445",
        "...12334",
        ".....122",
        "........",
        "........",
        "........",
    ]))
    put_tile(chr_buf, 88, pack_tile_8x8([  # Cloud BM
        "34566654",
        "23455543",
        "12344432",
        ".1233321",
        "..12221.",
        "........",
        "........",
        "........",
    ]))
    put_tile(chr_buf, 89, pack_tile_8x8([  # Cloud BR
        "654321..",
        "54321...",
        "4321....",
        "321.....",
        "21......",
        "........",
        "........",
        "........",
    ]))

    # 90: Solid dark HUD backdrop tile
    put_tile(chr_buf, 90, pack_tile_8x8(["11111111"] * 8))

    # =========================================================================
    # SPRITE BANK (Tiles 512..1023 -> JPU_SPR_BANK_HI = 1, tile index 0..255!)
    # 16-tile-wide atlas so 16x16 sprites use base + {0, 1, 16, 17}
    # =========================================================================
    S = 512

    # Sprite 0x00 (16x16): Player P-38 Lightning (Twin-Boom Fighter — Level)
    put_sprite_16x16(chr_buf, S + 0x00, [
        ".......66.......",
        "......5665......",
        "...EE.4564.EE...",
        "...44.3783.44...",
        "...45.3883.54...",
        "..345437834543..",
        ".23455445455432.",
        "1234566666654321",
        "1239955665599321",
        ".12344455444321.",
        "...34..34..43...",
        "...34..23..43...",
        "...99......99...",
        "..299333333992..",
        "..123444444321..",
        "...B........B...",
    ])

    # Sprite 0x02 (16x16): Player P-38 Banking Left
    put_sprite_16x16(chr_buf, S + 0x02, [
        "......66........",
        ".....5665.......",
        "...EE4564.EE....",
        "...443783.44....",
        "...453883.44....",
        "..3453783443....",
        ".123454454432...",
        "12345665554321..",
        ".1299555599321..",
        "..23444444432...",
        "...34..34..33...",
        "...34..23..33...",
        "...99.....99....",
        "..29933333992...",
        "..12344444321...",
        "...B.......B....",
    ])

    # Sprite 0x04 (16x16): Player P-38 Barrel-Roll Flip (Mid-Loop Enlarged!)
    put_sprite_16x16(chr_buf, S + 0x04, [
        "....56666665....",
        "...4567777654...",
        "..345996699543..",
        ".23455666655432.",
        "1234567887654321",
        "1234567887654321",
        ".23455666655432.",
        "..345544445543..",
        "...3443333443...",
        "....344..443....",
        "....994..499....",
        "...3995555993...",
        "..234566665432..",
        "...2344444432...",
        "....B......B....",
        "................",
    ])

    # Sprite 0x06 (16x16): Green Zero / Red Ace Enemy Fighter (Facing Down)
    put_sprite_16x16(chr_buf, S + 0x06, [
        "......3443......",
        ".....234432.....",
        "......2332......",
        "......3443......",
        ".....234432.....",
        ".12233455433221.",
        "1299345785439921",
        "1299456886549921",
        "1233455775543321",
        ".12234455443221.",
        ".....234432.....",
        "......3553......",
        "......4554......",
        "......3443......",
        ".....EE44EE.....",
        ".......66.......",
    ])

    # Sprite 0x08 (16x16): Heavy Twin-Engine Bomber LEFT HALF
    put_sprite_16x16(chr_buf, S + 0x08, [
        "..........234455",
        ".........2345566",
        "..........234556",
        "..........123455",
        "..12233444334556",
        ".123993455445566",
        "1234994566556677",
        "1234445666556678",
        "1233445555445578",
        ".122334444334566",
        "......3443..2345",
        "......4554..2345",
        ".....EE55EE.3456",
        ".......66...3456",
        "............2345",
        ".............345",
    ])

    # Sprite 0x0A (16x16): Heavy Twin-Engine Bomber RIGHT HALF
    put_sprite_16x16(chr_buf, S + 0x0A, [
        "554432..........",
        "6655432.........",
        "655432..........",
        "554321..........",
        "65543344433221..",
        "665544554399321.",
        "7766556654994321",
        "8766556665444321",
        "8755445555443321",
        "665433444433221.",
        "5432..3443......",
        "5432..4554......",
        "6543.EE55EE.....",
        "6543...66.......",
        "5432............",
        "543.............",
    ])

    # Sprite 0x0C (16x16): Giant Boss "AYAKO" Outer Wing Module
    put_sprite_16x16(chr_buf, S + 0x0C, [
        ".......122334455",
        ".....12344556666",
        "...1234599665544",
        ".123456699665544",
        "1234567866554433",
        "1234567855443322",
        "1234555544332211",
        ".1234444332211..",
        "...23443..23443.",
        "...34554..34554.",
        "...B566B..B566B.",
        "....CC......CC..",
        "................",
        "................",
        "................",
        "................",
    ])

    # Sprite 0x0E (16x16): Giant Boss "AYAKO" Center Armored Core & Turret
    put_sprite_16x16(chr_buf, S + 0x0E, [
        "2345566776655432",
        "3456677887766543",
        "4566554444556654",
        "5665449999445665",
        "565449ACCC944565",
        "565449CEEC944565",
        "5665449999445665",
        "4566554444556654",
        "3455443333445543",
        ".23443322334432.",
        "..123445544321..",
        "...1234554321...",
        "....12344321....",
        ".....B3443B.....",
        "......C44C......",
        "................",
    ])

    # Row 2 (0x20..0x2F): Explosions (4 frames 16x16) + POW Medal + Wingman Escort
    put_sprite_16x16(chr_buf, S + 0x20, [  # Explosion Frame 0 (bright flash)
        "................",
        "................",
        "......4554......",
        ".....467764.....",
        "....46788764....",
        "...4678888764...",
        "..467888888764..",
        "..578888888875..",
        "..578888888875..",
        "..467888888764..",
        "...4678888764...",
        "....46788764....",
        ".....467764.....",
        "......4554......",
        "................",
        "................",
    ])
    put_sprite_16x16(chr_buf, S + 0x22, [  # Explosion Frame 1 (expanding fireball)
        ".....234432.....",
        "...2345665432...",
        "..245678876542..",
        ".24567888876542.",
        ".35678877887653.",
        "2467887667887642",
        "3578876556788753",
        "3578876886788753",
        "3578876886788753",
        "3578876556788753",
        "2467887667887642",
        ".35678877887653.",
        ".24567888876542.",
        "..245678876542..",
        "...2345665432...",
        ".....234432.....",
    ])
    put_sprite_16x16(chr_buf, S + 0x24, [  # Explosion Frame 2 (smoke ring + embers)
        "...123....321...",
        "..12343..34321..",
        ".12456422465421.",
        "1235643..3465321",
        "234653....356432",
        "24543..11..34542",
        ".343..1221..343.",
        "..2...1221...2..",
        "..2...1221...2..",
        ".343..1221..343.",
        "24543..11..34542",
        "234653....356432",
        "1235643..3465321",
        ".12456422465421.",
        "..12343..34321..",
        "...123....321...",
    ])
    put_sprite_16x16(chr_buf, S + 0x26, [  # POW Golden Upgrade Emblem
        "....EEEEEEEE....",
        "..EE44444444EE..",
        ".E44DDDDDDDD44E.",
        ".E4D55555555D4E.",
        "E4D5D55D55555D4E",
        "E4D5DD5D5D5D5D4E",
        "E4D5555D5D5D5D4E",
        "E4D555555D5D5D4E",
        "E4D5D55D5D5D5D4E",
        "E4D5D55D55D55D4E",
        "E4D5555555555D4E",
        ".E4D55555555D4E.",
        ".E44DDDDDDDD44E.",
        "..EE44444444EE..",
        "....EEEEEEEE....",
        "................",
    ])
    put_sprite_16x16(chr_buf, S + 0x28, [  # Side Wingman Escort Mini-Fighter (16x16 centered)
        "................",
        ".......66.......",
        "......4554......",
        "......3783......",
        "....23455432....",
        "..123456654321..",
        "..129945549921..",
        "....23455432....",
        "......3443......",
        ".....234432.....",
        "....12944921....",
        "......B..B......",
        "................",
        "................",
        "................",
        "................",
    ])

    # Row 4 (0x40..0x4F): 8x8 Bullets & Projectiles
    put_tile(chr_buf, S + 0x40, pack_tile_8x8([  # Player Twin Cannon Burst
        ".45..54.",
        ".45..54.",
        ".35..53.",
        ".34..43.",
        ".24..42.",
        ".23..32.",
        ".12..21.",
        "........",
    ]))
    put_tile(chr_buf, S + 0x41, pack_tile_8x8([  # Player Spread Bolt
        "...55...",
        "..4554..",
        "..3553..",
        "..2442..",
        "...33...",
        "...22...",
        "........",
        "........",
    ]))
    put_tile(chr_buf, S + 0x42, pack_tile_8x8([  # Glowing Enemy Plasma Pearl
        "..6776..",
        ".678876.",
        "67855876",
        "67855876",
        "67888876",
        ".678876.",
        "..6776..",
        "........",
    ]))
    put_tile(chr_buf, S + 0x43, pack_tile_8x8([  # Small Mini-Life Icon (P-38 silhouette)
        "...66...",
        "...44...",
        ".345543.",
        "29455492",
        "...33...",
        "..2332..",
        "........",
        "........",
    ]))

    return bytes(chr_buf)


def generate_assets():
    here = os.path.dirname(os.path.abspath(__file__))
    hdr_path = os.path.join(here, "art_palettes.h")
    with open(hdr_path, "w", encoding="utf-8") as f:
        f.write("#ifndef PACIFIC_1943_PALETTES_H\n#define PACIFIC_1943_PALETTES_H\n")
        f.write("#include <stdint.h>\n\n")
        f.write(format_palette_c_array("PACIFIC_PALETTES", PALETTES))
        f.write("\n#endif\n")
    return build_chr_32k()


if __name__ == "__main__":
    data = generate_assets()
    print(f"Generated Pacific 1943 CHR: {len(data)} bytes + art_palettes.h")
