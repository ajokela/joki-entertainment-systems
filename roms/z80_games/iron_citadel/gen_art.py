#!/usr/bin/env python3
"""Generate 32 KB 4bpp 9-bit CHR tile atlas + 512-byte $0RGB palette header for Iron Citadel."""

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

PALETTES = [
    # BG Pal 0: Battlefield Dark Earth + HUD Steel Border + Crisp Gold/White Font
    [0x0001, 0x0111, 0x0112, 0x0223, 0x0334, 0x0445, 0x0556, 0x0667,
     0x0711, 0x0751, 0x0157, 0x0263, 0x0741, 0x0761, 0x0762, 0x0776],
    # BG Pal 1: Terracotta Destructible Bricks & Riveted Steel & Cobalt River
    [0x0001, 0x0210, 0x0410, 0x0621, 0x0732, 0x0322, 0x0223, 0x0445,
     0x0667, 0x0777, 0x0025, 0x0147, 0x0367, 0x0577, 0x0762, 0x0776],
    # BG Pal 2: High-Priority Emerald Forest Canopy (BG0, idx 0 transparent!)
    [0x0000, 0x0020, 0x0131, 0x0141, 0x0252, 0x0362, 0x0473, 0x0674,
     0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0762, 0x0777],
    # BG Pal 3: Golden Eagle HQ Emblem & Alert Text
    [0x0001, 0x0210, 0x0420, 0x0640, 0x0751, 0x0762, 0x0775, 0x0777,
     0x0500, 0x0711, 0x0334, 0x0556, 0x0721, 0x0741, 0x0721, 0x0775],
    [0x0000], [0x0000], [0x0000], [0x0000],

    # SPR Pal 0 (8): Player Tank (Amber-Gold Armored Hero)
    [0x0000, 0x0210, 0x0420, 0x0640, 0x0751, 0x0762, 0x0774, 0x0777,
     0x0222, 0x0444, 0x0666, 0x0711, 0x0147, 0x0377, 0x0776, 0x0777],
    # SPR Pal 1 (9): Enemy Scout Tank (Silver-Steel)
    [0x0000, 0x0112, 0x0223, 0x0334, 0x0445, 0x0556, 0x0667, 0x0777,
     0x0222, 0x0333, 0x0555, 0x0711, 0x0751, 0x0774, 0x0666, 0x0777],
    # SPR Pal 2 (10): Enemy Fast Recon Tank (Electric Cyan)
    [0x0000, 0x0023, 0x0034, 0x0146, 0x0157, 0x0367, 0x0577, 0x0777,
     0x0122, 0x0233, 0x0455, 0x0711, 0x0761, 0x0774, 0x0666, 0x0777],
    # SPR Pal 3 (11): Enemy Heavy Armor Tank (Emerald-Olive)
    [0x0000, 0x0020, 0x0131, 0x0141, 0x0252, 0x0362, 0x0574, 0x0776,
     0x0222, 0x0333, 0x0555, 0x0711, 0x0751, 0x0774, 0x0666, 0x0777],
    # SPR Pal 4 (12): Enemy Red Command Tank / Bonus Dropper (Crimson)
    [0x0000, 0x0200, 0x0400, 0x0610, 0x0711, 0x0732, 0x0754, 0x0776,
     0x0211, 0x0422, 0x0644, 0x0761, 0x0774, 0x0777, 0x0666, 0x0777],
    # SPR Pal 5 (13): Fireball Explosions & Shells
    [0x0000, 0x0211, 0x0410, 0x0620, 0x0730, 0x0751, 0x0762, 0x0774,
     0x0777, 0x0322, 0x0532, 0x0741, 0x0776, 0x0111, 0x0666, 0x0777],
    # SPR Pal 6 (14): Power-Up Pickups (Gold/Cyan/Ruby)
    [0x0000, 0x0112, 0x0235, 0x0467, 0x0777, 0x0761, 0x0740, 0x0711,
     0x0162, 0x0374, 0x0774, 0x0614, 0x0747, 0x0334, 0x0556, 0x0777],
    # SPR Pal 7 (15): Bright Hit-Flash White
    [0x0000] + [0x0777] * 15,
]


def build_chr_32k() -> bytes:
    chr_buf = bytearray(32768)
    install_arcade_font(chr_buf, fg_hi=15, fg_lo=14, shadow=1)

    # --- BG Tiles (64..95) ---
    # 64: Battlefield dark textured floor (Pal 0)
    put_tile(chr_buf, 64, pack_tile_8x8([
        "11111111",
        "11211111",
        "11111111",
        "11111211",
        "11111111",
        "12111111",
        "11111121",
        "11111111",
    ]))
    # 65: Solid Steel Sidebar Frame Tile (Pal 0)
    put_tile(chr_buf, 65, pack_tile_8x8([
        "55555554",
        "54444443",
        "54333333",
        "54333333",
        "54333333",
        "54333333",
        "54333333",
        "43333332",
    ]))
    # 66: Destructible Brick Wall (Pal 1)
    put_tile(chr_buf, 66, pack_tile_8x8([
        "44454445",
        "33353335",
        "22252225",
        "55555555",
        "45444544",
        "35333533",
        "25222522",
        "55555555",
    ]))
    # 67: Armored Riveted Steel Wall (Pal 1)
    put_tile(chr_buf, 67, pack_tile_8x8([
        "98888887",
        "87777776",
        "87977976",
        "87777776",
        "87777776",
        "87977976",
        "87777776",
        "76666666",
    ]))
    # 68: Shimmering Cobalt River Water (Pal 1)
    put_tile(chr_buf, 68, pack_tile_8x8([
        "AAABBBAA",
        "ABCCDBAA",
        "AABBBAAA",
        "AAAAAABB",
        "AAAABBCD",
        "AAAAAABB",
        "BBAAAAAA",
        "CCBBAAAA",
    ]))
    # 69: High-Priority Emerald Forest Canopy (Pal 2 on BG0, transparent edges!)
    put_tile(chr_buf, 69, pack_tile_8x8([
        ".234432.",
        "23566532",
        "35677643",
        "46765654",
        "45654563",
        "34565432",
        "2344332.",
        ".12221..",
    ]))
    # 70..73: Golden Eagle HQ Crest (2x2 tiles, Pal 3)
    put_tile(chr_buf, 70, pack_tile_8x8([
        "11111123",
        "12344345",
        "13566567",
        "14677656",
        "13566545",
        "12455434",
        "11234323",
        "11123212",
    ]))
    put_tile(chr_buf, 71, pack_tile_8x8([
        "32111111",
        "54344321",
        "76566531",
        "65677641",
        "54566531",
        "43455421",
        "32343211",
        "21232111",
    ]))
    put_tile(chr_buf, 72, pack_tile_8x8([
        "11234567",
        "11134566",
        "11234556",
        "12345665",
        "12344543",
        "11233322",
        "11122211",
        "11111111",
    ]))
    put_tile(chr_buf, 73, pack_tile_8x8([
        "76543211",
        "66543111",
        "65543211",
        "56654321",
        "34544321",
        "22333211",
        "11222111",
        "11111111",
    ]))
    # 74: Destroyed HQ Rubble tile (Pal 3)
    put_tile(chr_buf, 74, pack_tile_8x8([
        "11181111",
        "189A8181",
        "11A99891",
        "189AAA81",
        "11A89A91",
        "1981A811",
        "11181181",
        "11111111",
    ]))
    # 75: Tiny Sidebar Enemy Tank Icon (Pal 0)
    put_tile(chr_buf, 75, pack_tile_8x8([
        "...88...",
        ".888888.",
        ".899998.",
        ".898898.",
        ".899998.",
        ".888888.",
        ".8.88.8.",
        "........",
    ]))

    # --- SPRITE BANK (Tiles 512..1023, JPU_SPR_BANK_HI = 1) ---
    S = 512

    # 0x00 (16x16): Tank Facing UP (frame A)
    put_sprite_16x16(chr_buf, S + 0x00, [
        ".......67.......",
        ".......56.......",
        ".89A...56...A98.",
        ".8AA22256222AA8.",
        ".89A34567543A98.",
        ".8AA34566543AA8.",
        ".89A34466443A98.",
        ".8AA34577543AA8.",
        ".89A34576543A98.",
        ".8AA34566543AA8.",
        ".89A34455443A98.",
        ".8AA23444432AA8.",
        ".89A22333322A98.",
        ".8AA12222221AA8.",
        ".89A........A98.",
        "................",
    ])
    # 0x02 (16x16): Tank Facing UP (frame B — shifted treads!)
    put_sprite_16x16(chr_buf, S + 0x02, [
        ".......67.......",
        ".......56.......",
        ".8AA...56...AA8.",
        ".89A22256222A98.",
        ".8AA34567543AA8.",
        ".89A34566543A98.",
        ".8AA34466443AA8.",
        ".89A34577543A98.",
        ".8AA34576543AA8.",
        ".89A34566543A98.",
        ".8AA34455443AA8.",
        ".89A23444432A98.",
        ".8AA22333322AA8.",
        ".89A12222221A98.",
        ".8AA........AA8.",
        "................",
    ])
    # 0x04 (16x16): Tank Facing RIGHT (frame A — HFLIP for LEFT!)
    put_sprite_16x16(chr_buf, S + 0x04, [
        "................",
        ".89A89A89A89A8..",
        ".8AA8AA8AA8AA8..",
        ".122333333221...",
        "..23444554432...",
        "..23455665432...",
        "..2345677654567.",
        "..2345677654567.",
        "..23455665432...",
        "..23444554432...",
        ".122333333221...",
        ".8AA8AA8AA8AA8..",
        ".89A89A89A89A8..",
        "................",
        "................",
        "................",
    ])
    # 0x06 (16x16): Tank Facing RIGHT (frame B — shifted treads!)
    put_sprite_16x16(chr_buf, S + 0x06, [
        "................",
        ".8AA8AA8AA8AA8..",
        ".89A89A89A89A8..",
        ".122333333221...",
        "..23444554432...",
        "..23455665432...",
        "..2345677654567.",
        "..2345677654567.",
        "..23455665432...",
        "..23444554432...",
        ".122333333221...",
        ".89A89A89A89A8..",
        ".8AA8AA8AA8AA8..",
        "................",
        "................",
        "................",
    ])

    # 0x20..0x24: 3-Frame Fireball Explosions (16x16)
    put_sprite_16x16(chr_buf, S + 0x20, [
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
    put_sprite_16x16(chr_buf, S + 0x22, [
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
    put_sprite_16x16(chr_buf, S + 0x24, [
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

    # 0x26 (16x16): Power-Up Crate (Star / Shield / Bomb / Freeze)
    put_sprite_16x16(chr_buf, S + 0x26, [
        "..444444444444..",
        ".43333333333334.",
        "4322222222222234",
        "4322222552222234",
        "4322225AA5222234",
        "432255AAAA552234",
        "4325AAAAAAAA5234",
        "432255AAAA552234",
        "432225A55A522234",
        "43225A5225A52234",
        "4322552222552234",
        "4322222222222234",
        "4322222222222234",
        ".43333333333334.",
        "..444444444444..",
        "................",
    ])

    # 0x40 (8x8): Bright Tank Shell
    put_tile(chr_buf, S + 0x40, pack_tile_8x8([
        "..5665..",
        ".578875.",
        "57888875",
        "57888875",
        ".578875.",
        "..5665..",
        "........",
        "........",
    ]))

    return bytes(chr_buf)


def generate_assets():
    here = os.path.dirname(os.path.abspath(__file__))
    hdr_path = os.path.join(here, "art_palettes.h")
    with open(hdr_path, "w", encoding="utf-8") as f:
        f.write("#ifndef IRON_CITADEL_PALETTES_H\n#define IRON_CITADEL_PALETTES_H\n")
        f.write("#include <stdint.h>\n\n")
        f.write(format_palette_c_array("CITADEL_PALETTES", PALETTES))
        f.write("\n#endif\n")
    return build_chr_32k()


if __name__ == "__main__":
    data = generate_assets()
    print(f"Generated Iron Citadel CHR: {len(data)} bytes + art_palettes.h")
