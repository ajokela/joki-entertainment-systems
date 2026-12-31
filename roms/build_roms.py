#!/usr/bin/env python3
"""
Builds genuine W65C02S ROM binaries using ca65 + ld65:
  1. roms/bios/jes_bios.bin                              (32 KB 9-Bit RGB333 Boot Menu Launcher BIOS)
  2. sdcard/roms/01_Neon_Horizon_512.jes                 (Playable 9-Bit RGB333 Dual-Parallax + 6-Ch Stereo Synth Game)
  3. sdcard/roms/02_RGB333_512_Color_Palette_Lab.jes     (Interactive 512-Color Hardware Spectrum & Synth Explorer)
  4. Symlinks local .nes games (Kickle Cubicle, nestest) into sdcard/roms/ if present.
"""

import os
import subprocess
from z80_roms import (
    build_z80_star_swarm_jez,
    build_dual_cpu_synth_coop_jes,
    build_sms_emerald_runner_sms,
)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROMS_DIR = os.path.join(ROOT, "roms")
SD_ROMS_DIR = os.path.join(ROOT, "sdcard", "roms")

# Clean 8x8 bitmap font for ASCII 32..95 (uppercase, digits, punctuation, brackets) + custom glyphs 96..103
FONT_8X8 = {
    ' ': [0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00],
    '!': [0x18,0x3C,0x3C,0x18,0x18,0x00,0x18,0x00],
    '"': [0x66,0x66,0x24,0x00,0x00,0x00,0x00,0x00],
    '#': [0x6C,0x6C,0xFE,0x6C,0xFE,0x6C,0x6C,0x00],
    '$': [0x18,0x3E,0x60,0x3C,0x06,0x7C,0x18,0x00],
    '%': [0x00,0xC6,0xCC,0x18,0x30,0x66,0xC6,0x00],
    '&': [0x38,0x6C,0x38,0x76,0xDC,0xCC,0x76,0x00],
    "'": [0x18,0x18,0x30,0x00,0x00,0x00,0x00,0x00],
    '(': [0x0C,0x18,0x30,0x30,0x30,0x18,0x0C,0x00],
    ')': [0x30,0x18,0x0C,0x0C,0x0C,0x18,0x30,0x00],
    '*': [0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00],
    '+': [0x00,0x18,0x18,0x7E,0x18,0x18,0x00,0x00],
    ',': [0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x30],
    '-': [0x00,0x00,0x00,0x7E,0x00,0x00,0x00,0x00],
    '.': [0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x00],
    '/': [0x06,0x0C,0x18,0x30,0x60,0xC0,0x80,0x00],
    '0': [0x3C,0x66,0x6E,0x76,0x66,0x66,0x3C,0x00],
    '1': [0x18,0x38,0x18,0x18,0x18,0x18,0x7E,0x00],
    '2': [0x3C,0x66,0x06,0x1C,0x30,0x66,0x7E,0x00],
    '3': [0x3C,0x66,0x06,0x1C,0x06,0x66,0x3C,0x00],
    '4': [0x0E,0x1E,0x36,0x66,0x7F,0x06,0x0F,0x00],
    '5': [0x7E,0x60,0x7C,0x06,0x06,0x66,0x3C,0x00],
    '6': [0x1C,0x30,0x60,0x7C,0x66,0x66,0x3C,0x00],
    '7': [0x7E,0x66,0x06,0x0C,0x18,0x18,0x18,0x00],
    '8': [0x3C,0x66,0x66,0x3C,0x66,0x66,0x3C,0x00],
    '9': [0x3C,0x66,0x66,0x3E,0x06,0x0C,0x38,0x00],
    ':': [0x00,0x18,0x18,0x00,0x18,0x18,0x00,0x00],
    ';': [0x00,0x18,0x18,0x00,0x18,0x18,0x30,0x00],
    '<': [0x0C,0x18,0x30,0x60,0x30,0x18,0x0C,0x00],
    '=': [0x00,0x00,0x7E,0x00,0x7E,0x00,0x00,0x00],
    '>': [0x30,0x18,0x0C,0x06,0x0C,0x18,0x30,0x00],
    '?': [0x3C,0x66,0x06,0x0C,0x18,0x00,0x18,0x00],
    '@': [0x3C,0x66,0x6E,0x6A,0x6E,0x60,0x3C,0x00],
    'A': [0x18,0x3C,0x66,0x66,0x7E,0x66,0x66,0x00],
    'B': [0x7C,0x66,0x66,0x7C,0x66,0x66,0x7C,0x00],
    'C': [0x3C,0x66,0x60,0x60,0x60,0x66,0x3C,0x00],
    'D': [0x78,0x6C,0x66,0x66,0x66,0x6C,0x78,0x00],
    'E': [0x7E,0x60,0x60,0x78,0x60,0x60,0x7E,0x00],
    'F': [0x7E,0x60,0x60,0x78,0x60,0x60,0x60,0x00],
    'G': [0x3C,0x66,0x60,0x6E,0x66,0x66,0x3E,0x00],
    'H': [0x66,0x66,0x66,0x7E,0x66,0x66,0x66,0x00],
    'I': [0x3C,0x18,0x18,0x18,0x18,0x18,0x3C,0x00],
    'J': [0x1E,0x0C,0x0C,0x0C,0xCC,0xCC,0x78,0x00],
    'K': [0x66,0x6C,0x78,0x70,0x78,0x6C,0x66,0x00],
    'L': [0x60,0x60,0x60,0x60,0x60,0x60,0x7E,0x00],
    'M': [0xC6,0xEE,0xFE,0xD6,0xC6,0xC6,0xC6,0x00],
    'N': [0x66,0x76,0x7E,0x7E,0x6E,0x66,0x66,0x00],
    'O': [0x3C,0x66,0x66,0x66,0x66,0x66,0x3C,0x00],
    'P': [0x7C,0x66,0x66,0x7C,0x60,0x60,0x60,0x00],
    'Q': [0x3C,0x66,0x66,0x66,0x6A,0x6C,0x36,0x00],
    'R': [0x7C,0x66,0x66,0x7C,0x6C,0x66,0x66,0x00],
    'S': [0x3C,0x66,0x60,0x3C,0x06,0x66,0x3C,0x00],
    'T': [0x7E,0x18,0x18,0x18,0x18,0x18,0x18,0x00],
    'U': [0x66,0x66,0x66,0x66,0x66,0x66,0x3C,0x00],
    'V': [0x66,0x66,0x66,0x66,0x66,0x3C,0x18,0x00],
    'W': [0xC6,0xC6,0xC6,0xD6,0xFE,0xEE,0xC6,0x00],
    'X': [0x66,0x66,0x3C,0x18,0x3C,0x66,0x66,0x00],
    'Y': [0x66,0x66,0x66,0x3C,0x18,0x18,0x18,0x00],
    'Z': [0x7E,0x06,0x0C,0x18,0x30,0x60,0x7E,0x00],
    '[': [0x3C,0x30,0x30,0x30,0x30,0x30,0x3C,0x00],
    '\\':[0xC0,0x60,0x30,0x18,0x0C,0x06,0x02,0x00],
    ']': [0x3C,0x0C,0x0C,0x0C,0x0C,0x0C,0x3C,0x00],
    '^': [0x10,0x38,0x6C,0xC6,0x00,0x00,0x00,0x00],
    '_': [0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF],
}


def mono_to_4bpp_shaded(rows, fg_hi=3, fg_lo=2, shadow=1):
    """Convert 1bpp 8x8 glyph to 32-byte 4bpp chunky tile with subtle drop-shadow & gradient."""
    out = bytearray(32)
    for y in range(8):
        r = rows[y]
        r_prev = rows[y - 1] if y > 0 else 0
        fg = fg_hi if y < 4 else fg_lo
        for x in range(8):
            bit = (r >> (7 - x)) & 1
            sh = 0
            if not bit and x > 0 and y > 0:
                sh = (r_prev >> (7 - (x - 1))) & 1
            c = fg if bit else (shadow if sh else 0)
            bidx = y * 4 + (x >> 1)
            if (x & 1) == 0:
                out[bidx] |= (c << 4)
            else:
                out[bidx] |= c
    return bytes(out)


def pack_tile_rows(grid_strings):
    """Convert 8 strings of 8 hex digits ('0'..'F') into a 32-byte packed 4bpp JPU tile."""
    out = bytearray(32)
    for y, row in enumerate(grid_strings):
        for x, ch in enumerate(row):
            c = int(ch, 16)
            bidx = y * 4 + (x >> 1)
            if (x & 1) == 0:
                out[bidx] |= (c << 4)
            else:
                out[bidx] |= c
    return bytes(out)


def build_shared_chr_bank():
    """
    Build an 8 KB (256 tiles x 32 bytes) 4bpp JPU CHR image:
      Tiles 0..63:   ASCII 32..95 (' ' .. '_') with 3-shade bevel
      Tile 64:       Selection Arrow '>' cursor
      Tile 65:       Panel solid fill (color 1)
      Tile 66:       Panel header bar gradient
      Tile 67:       Starfield twinkle tile A
      Tile 68:       Starfield twinkle tile B
      Tile 69:       Horizon neon grid tile
      Tile 70:       Mountain peak tile
      Tile 71:       Mountain body tile
      Tile 72:       Player Starfighter 8x8 sprite
      Tile 73:       Laser bolt sprite
      Tile 74:       Alien Orb sprite (multi-shaded 9-bit sphere!)
      Tile 75:       Gamepad icon tile
      Tiles 80..95:  Solid color swatch tiles (colors 1..15 for 512-color showcase!)
    """
    tiles = [bytes(32) for _ in range(256)]
    for code in range(32, 96):
        ch = chr(code)
        tiles[code - 32] = mono_to_4bpp_shaded(FONT_8X8.get(ch, FONT_8X8['?']))

    # Tile 64: Glowing Arrow Cursor
    tiles[64] = pack_tile_rows([
        "00200000",
        "00230000",
        "22234000",
        "33345500",
        "33345500",
        "22234000",
        "00230000",
        "00200000",
    ])
    # Tile 65: Translucent Dark Panel Fill
    tiles[65] = pack_tile_rows(["11111111"] * 8)
    # Tile 66: Top/Bottom Bevel Bar
    tiles[66] = pack_tile_rows([
        "44444444",
        "33333333",
        "22222222",
        "22222222",
        "22222222",
        "11111111",
        "11111111",
        "44444444",
    ])
    # Tile 67 & 68: Parallax Starfield Tiles
    tiles[67] = pack_tile_rows([
        "00000000",
        "00400000",
        "00000000",
        "00000000",
        "00000200",
        "00000000",
        "00000000",
        "00000000",
    ])
    tiles[68] = pack_tile_rows([
        "00000000",
        "00000030",
        "00000353",
        "00000030",
        "00000000",
        "02000000",
        "00000000",
        "00000000",
    ])
    # Tile 69: Synthwave Grid Tile
    tiles[69] = pack_tile_rows([
        "55555555",
        "20000001",
        "20000001",
        "20000001",
        "33333333",
        "20000001",
        "20000001",
        "20000001",
    ])
    # Tile 70: Mountain Peak
    tiles[70] = pack_tile_rows([
        "00045000",
        "00445300",
        "04433320",
        "44332222",
        "33322211",
        "33222111",
        "22221111",
        "22111111",
    ])
    # Tile 71: Mountain Base
    tiles[71] = pack_tile_rows([
        "22211111",
        "22111111",
        "21111111",
        "11111111",
        "11111111",
        "11111111",
        "11111111",
        "11111111",
    ])
    # Tile 72: Player 9-Bit Starfighter Sprite (10 colors in one 8x8 sprite!)
    tiles[72] = pack_tile_rows([
        "00060000",
        "00577600",
        "08479990",
        "A845577F",
        "A845577F",
        "08479990",
        "00577600",
        "00060000",
    ])
    # Tile 73: Plasma Laser Bolt
    tiles[73] = pack_tile_rows([
        "00000000",
        "00000000",
        "00BBBBCC",
        "BBFFFFFE",
        "BBFFFFFE",
        "00BBBBCC",
        "00000000",
        "00000000",
    ])
    # Tile 74: Shaded 9-Bit Enemy Sphere (smooth 3D highlight impossible in 2bpp NES!)
    tiles[74] = pack_tile_rows([
        "00344300",
        "03577530",
        "357FF642",
        "477F7542",
        "46665432",
        "34554321",
        "03333210",
        "00222100",
    ])
    # Tile 75: Connected Wireless Gamepad Icon
    tiles[75] = pack_tile_rows([
        "00000000",
        "03333330",
        "34333533",
        "34435353",
        "34333533",
        "33300333",
        "33000033",
        "00000000",
    ])

    for c in range(1, 16):
        hx = f"{c:X}" * 8
        tiles[80 + c] = pack_tile_rows([hx] * 8)

    # Tiles 100..126 (27 tiles): Stylized 3D Beveled Italic "J E S" Hero Emblem (3 letters x 24x24 px)
    letter_Bitmaps_18x18 = {
        # Bold chamfered geometric retro-console 'J', 'E', 'S' masks (18w x 18h core, italicized + 3D extruded in 24x24!)
        0: [  # 'J'
            "......############",
            "......############",
            "......############",
            "...........#####..",
            "...........#####..",
            "...........#####..",
            "...........#####..",
            "...........#####..",
            "...........#####..",
            "...........#####..",
            ".####......#####..",
            ".#####.....#####..",
            ".#####.....#####..",
            ".######...######..",
            "..##############..",
            "...############...",
            "....##########....",
            ".................."],
        1: [  # 'E'
            "..################",
            ".#################",
            ".#################",
            ".#####............",
            ".#####............",
            ".#####............",
            ".#####............",
            ".##############...",
            ".##############...",
            ".##############...",
            ".#####............",
            ".#####............",
            ".#####............",
            ".#####............",
            ".#################",
            ".#################",
            "..################",
            ".................."],
        2: [  # 'S'
            "...##############.",
            "..################",
            ".#################",
            ".######...........",
            ".######...........",
            ".#######..........",
            "..#############...",
            "...##############.",
            ".....#############",
            "............######",
            "............######",
            "............######",
            ".#####.....#######",
            ".#################",
            ".################.",
            "..##############..",
            "..................",
            ".................."],
    }

    for l_idx in range(3):
        mask18 = letter_Bitmaps_18x18[l_idx]
        # Render onto 24x24 canvas with subtle italic slant, 2px 3D drop extrusion, chrome bevel rim, and 8 diagonal sheen bands
        fg = [[0] * 24 for _ in range(24)]
        for y in range(18):
            slant = (17 - y) // 5  # Subtle forward-leaning console italic slant (0..3 px)
            for x in range(18):
                if mask18[y][x] == '#':
                    cx = x + slant + 1
                    cy = y + 2
                    if 0 <= cx < 24 and 0 <= cy < 24:
                        fg[cy][cx] = 1

        canvas = [[0] * 24 for _ in range(24)]
        # Pass 1: 3D Drop Extrusion (+2,+2 deep shadow=1, +1,+1 dark bevel=2)
        for y in range(24):
            for x in range(24):
                if fg[y][x]:
                    if y + 2 < 24 and x + 2 < 24:
                        canvas[y + 2][x + 2] = 1
        for y in range(24):
            for x in range(24):
                if fg[y][x]:
                    if y + 1 < 24 and x + 1 < 24:
                        canvas[y + 1][x + 1] = 2

        # Pass 2: Main letter face with chrome rim highlight & 8 diagonal color-cycle bands (colors 4..11)
        for y in range(24):
            for x in range(24):
                if fg[y][x]:
                    top_edge = (y == 0 or not fg[y - 1][x])
                    left_edge = (x == 0 or not fg[y][x - 1])
                    bot_edge = (y == 23 or not fg[y + 1][x])
                    right_edge = (x == 23 or not fg[y][x + 1])
                    if top_edge and left_edge:
                        canvas[y][x] = 14  # Specular white corner spark
                    elif top_edge or left_edge:
                        canvas[y][x] = 13  # Bright chrome upper-left bevel
                    elif bot_edge or right_edge:
                        canvas[y][x] = 3   # Deep metallic lower-right bevel
                    else:
                        # Diagonal 8-band plasma/metallic gradient index (4..11)
                        band = ((x + y + l_idx * 3) // 2) & 7
                        canvas[y][x] = 4 + band

        # Slice 24x24 letter into 3x3 (9) 8x8 4bpp tiles at 100 + l_idx*9
        for ty in range(3):
            for tx in range(3):
                rows_hex = []
                for py in range(8):
                    r_str = "".join(f"{canvas[ty * 8 + py][tx * 8 + px]:X}" for px in range(8))
                    rows_hex.append(r_str)
                tiles[100 + l_idx * 9 + ty * 3 + tx] = pack_tile_rows(rows_hex)

    return b"".join(tiles)


LD_CFG_32K = """
MEMORY {
    ZP:  start = $0000, size = $0100, type = rw, define = yes;
    RAM: start = $0200, size = $1E00, type = rw, define = yes;
    ROM: start = $8000, size = $8000, type = ro, file = %O, fill = yes, fillval = $FF;
}
SEGMENTS {
    ZEROPAGE: load = ZP,  type = zp;
    BSS:      load = RAM, type = bss;
    CODE:     load = ROM, type = ro,  start = $8000;
    RODATA:   load = ROM, type = ro;
    CHRBANK:  load = ROM, type = ro,  start = $C000, optional = yes;
    VECTORS:  load = ROM, type = ro,  start = $FFFA;
}
"""

BIOS_ASM = r"""
.setcpu "65C02"

JPU_VADDR_LO = $2008
JPU_VADDR_HI = $2009
JPU_VDATA    = $200A
JPU_PADDR    = $200B
JPU_PDATA    = $200C

SYS_CTRL     = $4101
IRQ_STATUS   = $4102
IRQ_ENABLE   = $4103
PAD0_LO      = $4108
PAD0_HI      = $4109
JPU_CTRL     = $4110
BG1_SCROLL_X = $4118
BG1_SCROLL_Y = $411A
DMA_SRC_LO   = $4120
DMA_SRC_HI   = $4121
DMA_DST_LO   = $4122
DMA_DST_HI   = $4123
DMA_LEN_LO   = $4124
DMA_LEN_HI   = $4125
DMA_EXEC     = $4126
BIOS_CMD     = $4130
BIOS_ARG     = $4131
BIOS_COUNT   = $4132
JAPU_CH0     = $4140
JES_UNLOCK   = $41FF

.segment "ZEROPAGE"
ptr_lo:      .res 1
ptr_hi:      .res 1
vram_lo:     .res 1
vram_hi:     .res 1
pal_bits:    .res 1
cursor_idx:  .res 1
prev_pad:    .res 1
cur_pad:     .res 1
new_pad:     .res 1
frame_cnt:   .res 1
scroll_x:    .res 2
beep_timer:  .res 1
row_idx:     .res 1
rom_total:   .res 1
scroll_top:  .res 1
disp_idx:    .res 1

.segment "CODE"
reset:
    sei
    cld
    ldx #$FF
    txs

    ; Unlock JES Native 9-Bit Mode ('J', 'S')
    lda #$4A
    sta JES_UNLOCK
    lda #$53
    sta JES_UNLOCK

    ; Enable 3.58 MHz Turbo + 9-Bit JPU + 6-Ch JAPU
    lda #$07
    sta SYS_CTRL
    stz cursor_idx
    stz scroll_top
    stz prev_pad
    stz frame_cnt
    stz scroll_x
    stz scroll_x+1
    stz beep_timer

    ; DMA 8KB 4bpp Font & UI Tiles from $C000 -> JPU VRAM $0000
    stz DMA_SRC_LO
    lda #$C0
    sta DMA_SRC_HI
    stz DMA_DST_LO
    stz DMA_DST_HI
    stz DMA_LEN_LO
    lda #$20
    sta DMA_LEN_HI
    stz DMA_EXEC          ; Target 0 = JPU VRAM

    ; Load 9-Bit RGB333 ($0RGB) UI & Sprite Palettes via DMA
    lda #<bios_palettes
    sta DMA_SRC_LO
    lda #>bios_palettes
    sta DMA_SRC_HI
    stz DMA_DST_LO
    stz DMA_DST_HI
    lda #<(16 * 16 * 2)
    sta DMA_LEN_LO
    lda #>(16 * 16 * 2)
    sta DMA_LEN_HI
    lda #$02              ; Target 2 = Palette RAM
    sta DMA_EXEC

    ; Clear BG0 ($8000, 8KB) & Populate BG1 Parallax Starfield ($A000)
    jsr init_starfield_and_frame

    ; Request fresh directory table from SD card into $6000 WRAM
    stz BIOS_ARG
    lda #$01
    sta BIOS_CMD
    lda BIOS_COUNT
    sta rom_total

    jsr draw_rom_list
    jsr play_boot_chime

    ; Enable BG0 + BG1 + Sprites (VADDR auto-inc = 1)
    lda #$07
    sta JPU_CTRL
    lda #$80              ; Enable VBlank NMI
    sta IRQ_ENABLE

main_loop:
    wai                   ; Static CMOS W65C02S low-power wait until VBlank NMI!
    bra main_loop

nmi:
    pha
    phx
    phy

    inc frame_cnt

    ; Slow, silky horizontal-only drift (0.25 px/frame, ZERO vertical scroll!) on bottom skyline band
    lda frame_cnt
    and #$03
    bne @skip_drift
    inc scroll_x
    bne @s_ok
    lda scroll_x+1
    eor #$01
    sta scroll_x+1
@s_ok:
    lda scroll_x
    sta BG1_SCROLL_X
    lda scroll_x+1
    sta BG1_SCROLL_X+1
@skip_drift:
    stz BG1_SCROLL_Y
    stz BG1_SCROLL_Y+1

    ; Smooth 9-bit RGB333 palette shimmer on header accent & cursor arrow (no text movement!)
    lda frame_cnt
    lsr
    lsr
    lsr
    and #$07
    tax
    ; Shimmer Sprite Palette 8 entry 4 (cursor core glow)
    lda #((8 * 16) + 4)
    sta JPU_PADDR
    lda cursor_glow_lo,x
    sta JPU_PDATA
    lda cursor_glow_hi,x
    sta JPU_PDATA
    ; Shimmer BG Palette 1 entry 3 (title bar cyan sheen)
    lda #((1 * 16) + 3)
    sta JPU_PADDR
    lda title_glow_lo,x
    sta JPU_PDATA
    lda title_glow_hi,x
    sta JPU_PDATA

    ; Animate the stylized 3D "J E S" Hero Emblem (9-bit diagonal chrome/rainbow wave + sine float!)
    jsr update_jes_hero_logo

    ; Silence UI beep when timer expires
    lda beep_timer
    beq @no_beep_stop
    dec beep_timer
    bne @no_beep_stop
    stz JAPU_CH0+3
@no_beep_stop:

    ; Poll memory-mapped Bluetooth/Keyboard Controller 1 ($4108)
    lda PAD0_LO
    sta cur_pad
    eor prev_pad
    and cur_pad
    sta new_pad
    lda cur_pad
    sta prev_pad

    lda rom_total
    beq @update_cursor_spr
    cmp #$FF
    beq @update_cursor_spr

    ; UP button ($10)
    lda new_pad
    and #$10
    beq @chk_down
    lda cursor_idx
    beq @wrap_bottom
    dec cursor_idx
    bra @moved
@wrap_bottom:
    lda rom_total
    dec
    sta cursor_idx
    bra @moved

@chk_down:
    ; DOWN button ($20)
    lda new_pad
    and #$20
    beq @chk_launch
    lda cursor_idx
    inc
    cmp rom_total
    bcc @store_down
    lda #0
@store_down:
    sta cursor_idx

@moved:
    ; Keep scroll_top window [scroll_top .. scroll_top+7] framed around cursor_idx
    lda cursor_idx
    cmp scroll_top
    bcs @chk_scroll_dn
    sta scroll_top
    bra @scroll_ok
@chk_scroll_dn:
    lda scroll_top
    clc
    adc #8
    cmp cursor_idx
    beq @scroll_dn
    bcs @scroll_ok
@scroll_dn:
    lda cursor_idx
    sec
    sbc #7
    sta scroll_top
@scroll_ok:
    jsr play_move_blip
    jsr draw_rom_list

@chk_launch:
    ; A ($01) or START ($08) launches highlighted ROM!
    lda new_pad
    and #$09
    beq @update_cursor_spr
    lda cursor_idx
    sta BIOS_ARG
    lda #$02
    sta BIOS_CMD

@update_cursor_spr:
    ; Gentle 1px cursor arrow breathe + 9-bit color pulse
    stz $2003
    lda cursor_idx
    sec
    sbc scroll_top
    asl
    asl
    asl
    asl                   ; 16px per visible row (0..7)
    clc
    adc #64               ; First ROM row Y = 64 (Row 8)
    sta $2004             ; Y
    lda #64               ; Arrow glyph tile 64
    sta $2004
    lda #$00              ; Sprite Palette 8
    sta $2004
    lda frame_cnt
    lsr
    lsr
    lsr
    lsr
    and #$01
    clc
    adc #14
    sta $2004             ; Gentle 1px breath at X = 14..15

    ply
    plx
    pla
    rti

irq:
    rti

; --- UI Sound Helpers (JAPU 6-Ch Stereo Wavetable Synth) ---
play_move_blip:
    lda #<$0780
    sta JAPU_CH0+0
    lda #>$0780
    sta JAPU_CH0+1
    lda #$CC              ; Stereo Vol L=12, R=12
    sta JAPU_CH0+2
    lda #$C1              ; Enable + Loop + Sawtooth Preset 1
    sta JAPU_CH0+3
    lda #4
    sta beep_timer
    rts

play_boot_chime:
    lda #<$05A0
    sta JAPU_CH0+0
    lda #>$05A0
    sta JAPU_CH0+1
    lda #$BB
    sta JAPU_CH0+2
    lda #$C5              ; FM Brass Preset 5
    sta JAPU_CH0+3
    lda #12
    sta beep_timer
    rts

; --- Tilemap Helpers ---
set_bg0_xy:
    ; X=col (0..31), Y=row (0..29) -> sets JPU_VADDR to $8000 + (row*64 + col)*2
    tya
    lsr                   ; A = row >> 1, Carry = (row & 1)
    ora #$80
    sta JPU_VADDR_HI
    lda #0
    ror                   ; bit 7 = (row & 1)
    sta vram_lo
    txa
    asl
    ora vram_lo
    sta JPU_VADDR_LO
    rts

print_str:
    ; ptr_lo/hi = ASCIIZ string, pal_bits = (palette << 2)
    ldy #0
@lp:
    lda (ptr_lo),y
    beq @done
    cmp #$60
    bcc @upper
    sec
    sbc #$20              ; Fold lowercase a..z -> uppercase A..Z
@upper:
    sec
    sbc #$20
    and #$3F
    sta JPU_VDATA
    lda pal_bits
    sta JPU_VDATA
    iny
    cpy #28
    bcc @lp
@done:
    rts

init_starfield_and_frame:
    ; Clear BG0 ($8000..$9FFF) to transparent tile 0
    stz JPU_VADDR_LO
    lda #$80
    sta JPU_VADDR_HI
    ldy #$20
    ldx #0
@clr0:
    stz JPU_VDATA
    dex
    bne @clr0
    dey
    bne @clr0

    ; Populate BG1 ($A000..$BFFF): Keep rows 0..21 completely dark behind text;
    ; place a gentle horizontal-only distant dusk mountain silhouette on rows 22..24!
    stz JPU_VADDR_LO
    lda #$A0
    sta JPU_VADDR_HI
    ldy #0
@bg1_row:
    ldx #0
@bg1_col:
    cpy #22
    beq @mtn_ridge
    cpy #23
    beq @mtn_base
    cpy #24
    beq @mtn_base
    stz JPU_VDATA
    stz JPU_VDATA
    bra @bg1_nx
@mtn_ridge:
    ; Varied ridge profile using column bit pattern
    txa
    and #$03
    beq @low_peak
    lda #70               ; Mountain peak tile
    bra @emit_mtn
@low_peak:
    lda #71
@emit_mtn:
    sta JPU_VDATA
    lda #(4 << 2)         ; Dusk Violet Mountain Palette 4
    sta JPU_VDATA
    bra @bg1_nx
@mtn_base:
    lda #71
    sta JPU_VDATA
    lda #(4 << 2)
    sta JPU_VDATA
@bg1_nx:
    inx
    cpx #64
    bcc @bg1_col
    iny
    cpy #32
    bcc @bg1_row

    ; Top stationary accent bar on BG0 row 5
    ldx #2
    ldy #5
    jsr set_bg0_xy
    ldx #28
@bar_top:
    lda #('-' - 32)
    sta JPU_VDATA
    lda #(3 << 2)
    sta JPU_VDATA
    dex
    bne @bar_top

    ; Bottom stationary accent bar on BG0 row 25
    ldx #2
    ldy #25
    jsr set_bg0_xy
    ldx #28
@bar_bot:
    lda #('-' - 32)
    sta JPU_VDATA
    lda #(3 << 2)
    sta JPU_VDATA
    dex
    bne @bar_bot

    ; Draw Subtitle Header Banner & Footer Instructions on BG0 (below the animated 3D "JES" hero logo!)
    ldx #3
    ldy #4
    jsr set_bg0_xy
    lda #<str_title
    sta ptr_lo
    lda #>str_title
    sta ptr_hi
    lda #(1 << 2)         ; Palette 1 (Neon Cyan)
    sta pal_bits
    jsr print_str

    ldx #2
    ldy #6
    jsr set_bg0_xy
    lda #<str_hdr
    sta ptr_lo
    lda #>str_hdr
    sta ptr_hi
    lda #(0 << 2)
    sta pal_bits
    jsr print_str

    ldx #2
    ldy #26
    jsr set_bg0_xy
    lda #<str_foot1
    sta ptr_lo
    lda #>str_foot1
    sta ptr_hi
    lda #(1 << 2)
    sta pal_bits
    jsr print_str

    ldx #2
    ldy #27
    jsr set_bg0_xy
    lda #<str_foot2
    sta ptr_lo
    lda #>str_foot2
    sta ptr_hi
    lda #(0 << 2)
    sta pal_bits
    jsr print_str
    rts

draw_rom_list:
    lda rom_total
    bne @has_roms
    ldx #4
    ldy #11
    jsr set_bg0_xy
    lda #<str_empty
    sta ptr_lo
    lda #>str_empty
    sta ptr_hi
    lda #(2 << 2)
    sta pal_bits
    jsr print_str
    rts

@has_roms:
    stz row_idx
@item_lp:
    lda row_idx
    cmp #8                ; Up to 8 visible rows per viewport
    bcc :+
    jmp @done_list
:   clc
    adc scroll_top
    sta disp_idx
    cmp rom_total
    bcc :+
    jmp @done_list
:

    ; Compute $6000 + disp_idx * 64
    lda disp_idx
    asl
    asl
    asl
    asl
    asl
    asl
    sta ptr_lo
    lda disp_idx
    lsr
    lsr
    ora #$60
    sta ptr_hi

    ; Position on BG0: Y = 8 + row_idx * 2, X = 3
    lda row_idx
    asl
    clc
    adc #8
    tay
    ldx #3
    jsr set_bg0_xy

    ; Print [JES], [Z80], [DUO], [SMS], [SBC], [T85], [MNX], or [NES] badge based on entry flags byte (offset 0)
    ldy #0
    lda (ptr_lo),y
    tax
    bmi @mnx_badge       ; JES_DIR_MICRONIX is bit 7
    and #$40             ; JES_DIR_TI85
    bne @ti85_badge
    txa
    and #$20
    bne @sbc_badge
    txa
    and #$10
    bne @sms_badge
    txa
    and #$01
    beq @nes_badge
    txa
    and #$08
    bne @duo_badge
    txa
    and #$04
    bne @z80_badge

    ; [JES] in Warm Gold (Palette 2)
    lda #(2 << 2)
    ldx #0
    bra @emit_badge5

@mnx_badge:
    lda #(2 << 2)
    ldx #35
    bra @emit_badge5

@ti85_badge:
    lda #(1 << 2)
    ldx #30
    bra @emit_badge5

@sbc_badge:
    ; [SBC] in P3 Amber Gold (Palette 2)
    lda #(2 << 2)
    ldx #25
    bra @emit_badge5

@z80_badge:
    ; [Z80] in Electric Cyan (Palette 1)
    lda #(1 << 2)
    ldx #5
    bra @emit_badge5

@duo_badge:
    ; [DUO] in Neon Magenta-Violet (Palette 7)
    lda #(7 << 2)
    ldx #10
    bra @emit_badge5

@sms_badge:
    ; [SMS] in Classic Sega Blue (Palette 3)
    lda #(3 << 2)
    ldx #20
    bra @emit_badge5

@nes_badge:
    ; [NES] in Emerald Green (Palette 5)
    lda #(5 << 2)
    ldx #15

@emit_badge5:
    sta pal_bits
    ldy #5
@b5_lp:
    lda badge_chars,x
    sta JPU_VDATA
    lda pal_bits
    sta JPU_VDATA
    inx
    dey
    bne @b5_lp

@after_badge:
    stz JPU_VDATA
    stz JPU_VDATA

    ; Highlight selected title in Bright White/Magenta, unselected in Crisp Silver
    lda disp_idx
    cmp cursor_idx
    beq @sel_pal
    lda #(0 << 2)
    bra @print_title
@sel_pal:
    lda #(6 << 2)
@print_title:
    sta pal_bits

    ; Advance ptr by 4 to title[60]
    lda ptr_lo
    clc
    adc #4
    sta ptr_lo
    bcc @no_inc
    inc ptr_hi
@no_inc:
    ldy #0
@title_lp:
    lda (ptr_lo),y
    beq @pad_rest
    cmp #$60
    bcc @up2
    sec
    sbc #$20
@up2:
    sec
    sbc #$20
    and #$3F
    sta JPU_VDATA
    lda pal_bits
    sta JPU_VDATA
    iny
    cpy #23
    bcc @title_lp
    bra @next_row
@pad_rest:
    cpy #23
    bcs @next_row
    stz JPU_VDATA
    stz JPU_VDATA
    iny
    bra @pad_rest

@next_row:
    inc row_idx
    jmp @item_lp
@done_list:
    rts

; --- Stylized 3D "J E S" Animated Emblem Updater (27 4bpp Sprites + 9-Bit Metallic Wave) ---
update_jes_hero_logo:
    ; 1. Rotate 8-band 9-bit RGB333 metallic sheen across Sprite Palettes 9 ('J'), 10 ('E'), 11 ('S')
    lda frame_cnt
    lsr
    lsr
    and #$0F
    tay                   ; Base wave phase (0..15)

    ; Palette 9 ('J'): entries 148..155 (9*16 + 4)
    lda #((9 * 16) + 4)
    sta JPU_PADDR
    ldx #0
@pal_j:
    tya
    and #$0F
    phx
    tax
    lda jes_wave_lo,x
    sta JPU_PDATA
    lda jes_wave_hi,x
    sta JPU_PDATA
    plx
    iny
    inx
    cpx #8
    bcc @pal_j

    ; Palette 10 ('E'): phase-offset so gleam sweeps J -> E -> S!
    lda frame_cnt
    lsr
    lsr
    clc
    adc #13
    and #$0F
    tay
    lda #((10 * 16) + 4)
    sta JPU_PADDR
    ldx #0
@pal_e:
    tya
    and #$0F
    phx
    tax
    lda jes_wave_lo,x
    sta JPU_PDATA
    lda jes_wave_hi,x
    sta JPU_PDATA
    plx
    iny
    inx
    cpx #8
    bcc @pal_e

    ; Palette 11 ('S')
    lda frame_cnt
    lsr
    lsr
    clc
    adc #10
    and #$0F
    tay
    lda #((11 * 16) + 4)
    sta JPU_PADDR
    ldx #0
@pal_s:
    tya
    and #$0F
    phx
    tax
    lda jes_wave_lo,x
    sta JPU_PDATA
    lda jes_wave_hi,x
    sta JPU_PDATA
    plx
    iny
    inx
    cpx #8
    bcc @pal_s

    ; 2. Emit 27 sprites (OAM[1..27], offset $04..$70) with gentle per-letter sine levitation
    lda #$04
    sta $2003

    ; Letter 0 ('J' at X=88, tiles 100..108, Sprite Pal 9 -> attr=1)
    lda frame_cnt
    lsr
    and #$1F
    tax
    lda logo_sine,x
    sta pal_bits          ; base Y for 'J'
    ldx #0
@emit_j:
    lda pal_bits
    clc
    adc tile3x3_dy,x
    sta $2004             ; Y
    txa
    clc
    adc #100
    sta $2004             ; Tile 100..108
    lda #$01              ; Sprite Palette 9
    sta $2004
    lda #88
    clc
    adc tile3x3_dx,x
    sta $2004             ; X
    inx
    cpx #9
    bcc @emit_j

    ; Letter 1 ('E' at X=116, tiles 109..117, Sprite Pal 10 -> attr=2)
    lda frame_cnt
    lsr
    clc
    adc #6
    and #$1F
    tax
    lda logo_sine,x
    sta pal_bits
    ldx #0
@emit_e:
    lda pal_bits
    clc
    adc tile3x3_dy,x
    sta $2004
    txa
    clc
    adc #109
    sta $2004
    lda #$02              ; Sprite Palette 10
    sta $2004
    lda #116
    clc
    adc tile3x3_dx,x
    sta $2004
    inx
    cpx #9
    bcc @emit_e

    ; Letter 2 ('S' at X=144, tiles 118..126, Sprite Pal 11 -> attr=3)
    lda frame_cnt
    lsr
    clc
    adc #12
    and #$1F
    tax
    lda logo_sine,x
    sta pal_bits
    ldx #0
@emit_s:
    lda pal_bits
    clc
    adc tile3x3_dy,x
    sta $2004
    txa
    clc
    adc #118
    sta $2004
    lda #$03              ; Sprite Palette 11
    sta $2004
    lda #144
    clc
    adc tile3x3_dx,x
    sta $2004
    inx
    cpx #9
    bcc @emit_s
    rts

.segment "RODATA"
str_title: .asciiz "JOKI ENTERTAINMENT SYSTEM"
str_sub:   .asciiz "65C02 + Z80  9-BIT BIOS"
str_hdr:   .asciiz "65C02+Z80 CARTRIDGE SELECT:"
str_foot1: .asciiz "UP/DN:SELECT  ENTER/Z:PLAY"
str_foot2: .asciiz "SEL+START:RESET  TAB:MENU"
str_empty: .asciiz "NO ROMS IN SDCARD/ROMS/"

badge_chars:
    .byte '['-32, 'J'-32, 'E'-32, 'S'-32, ']'-32
    .byte '['-32, 'Z'-32, '8'-32, '0'-32, ']'-32
    .byte '['-32, 'D'-32, 'U'-32, 'O'-32, ']'-32
    .byte '['-32, 'N'-32, 'E'-32, 'S'-32, ']'-32
    .byte '['-32, 'S'-32, 'M'-32, 'S'-32, ']'-32
    .byte '['-32, 'S'-32, 'B'-32, 'C'-32, ']'-32
    .byte '['-32, 'T'-32, '8'-32, '5'-32, ']'-32
    .byte '['-32, 'M'-32, 'N'-32, 'X'-32, ']'-32

; 8-step 9-Bit RGB333 ($0RGB) breathing tables for cursor & title sheen
cursor_glow_lo: .byte $20, $30, $40, $51, $62, $51, $40, $30
cursor_glow_hi: .byte $07, $07, $07, $07, $07, $07, $07, $07

title_glow_lo:  .byte $57, $67, $77, $77, $77, $77, $67, $57
title_glow_hi:  .byte $02, $02, $03, $05, $06, $04, $02, $02

; 3x3 sub-tile offsets for 24x24 letter sprites
tile3x3_dx: .byte 0, 8, 16,  0, 8, 16,  0, 8, 16
tile3x3_dy: .byte 0, 0,  0,  8, 8,  8, 16,16, 16

; Smooth 32-step gentle sine levitation for the "JES" hero letters (Y = 5..8 px)
logo_sine:
    .byte 6,6,7,7,7,8,8,8, 8,8,8,7,7,7,6,6
    .byte 6,6,5,5,5,4,4,4, 4,4,4,5,5,5,6,6

; 16-step 9-bit RGB333 ($0RGB) liquid chrome-gold-cyan-magenta gleam wave!
jes_wave_lo:
    .byte $47,$67,$77,$77, $75,$62,$40,$31, $24,$26,$37,$57, $77,$67,$47,$37
jes_wave_hi:
    .byte $01,$02,$05,$07, $07,$07,$07,$06, $05,$04,$02,$01, $04,$02,$01,$01

; 9-Bit RGB333 ($0RGB) Palettes (16 palettes x 16 words)
bios_palettes:
    ; Pal 0: Crisp Silver-White Text on Deep Midnight Navy ($0002)
    .word $0002, $0001, $0456, $0677, $0777, 0,0,0,0,0,0,0,0,0,0,0
    ; Pal 1: Neon Cyan Header
    .word $0002, $0012, $0157, $0377, $0677, 0,0,0,0,0,0,0,0,0,0,0
    ; Pal 2: Warm Arcade Gold [JES]
    .word $0002, $0210, $0640, $0761, $0774, 0,0,0,0,0,0,0,0,0,0,0
    ; Pal 3: Classic Sega Cobalt Blue ([SMS] Badge & Divider Rules)
    .word $0002, $0013, $0137, $0257, $0577, 0,0,0,0,0,0,0,0,0,0,0
    ; Pal 4: Soft Dusk Indigo Mountain Silhouette (BG1 rows 22..24)
    .word $0002, $0013, $0124, $0235, $0346, $0457, 0,0,0,0,0,0,0,0,0,0
    ; Pal 5: Emerald Green [NES]
    .word $0002, $0021, $0163, $0375, $0676, 0,0,0,0,0,0,0,0,0,0,0
    ; Pal 6: Active Selection Highlight (Hot White-Gold)
    .word $0002, $0302, $0752, $0775, $0777, 0,0,0,0,0,0,0,0,0,0,0
    ; Pal 7: Neon Magenta-Violet [DUO] Dual-CPU Badge
    .word $0002, $0202, $0516, $0737, $0767, 0,0,0,0,0,0,0,0,0,0,0
    ; Pal 8 (Sprite 0): Glowing Flame-Orange Arrow Cursor
    .word $0000, $0300, $0510, $0730, $0750, $0773, 0,0,0,0,0,0,0,0,0,0
    ; Pal 9, 10, 11 (Sprites 'J', 'E', 'S'): 3D Extrusion + Chrome Bevel + 8 Dynamic Sheen Bands!
    .repeat 3
        .word $0000, $0001, $0113, $0235, $0147, $0267, $0577, $0777
        .word $0775, $0752, $0731, $0525, $0000, $0677, $0777, $0000
    .endrepeat
    ; Fill remaining sprite palettes 12..15
    .repeat 4 * 16
        .word $0000
    .endrepeat

; Embed 8KB 4bpp CHR tile bank at $C000 inside the 32KB BIOS ROM
.segment "CHRBANK"
.incbin "shared_chr.bin"

.segment "VECTORS"
    .word nmi
    .word reset
    .word irq
"""


NEON_GAME_ASM = r"""
; ============================================================================
; NEON HORIZON 512 — Native JES 9-Bit RGB333 (512-Color) Playable Showcase
;   - 3.58 MHz W65C02S Native Mode
;   - Dual-Layer Hardware Parallax Scrolling + Hardware Scanline IRQ Split
;   - 20 Simultaneous 4bpp Shaded Sprites (Zero NES 8-sprite flicker!)
;   - 6-Channel Stereo Wavetable Chiptune Music + Laser SFX
; ============================================================================
.setcpu "65C02"

JPU_VADDR_LO = $2008
JPU_VADDR_HI = $2009
JPU_VDATA    = $200A
SYS_CTRL     = $4101
IRQ_STATUS   = $4102
IRQ_ENABLE   = $4103
PAD0_LO      = $4108
JPU_CTRL     = $4110
JPU_IRQ_LINE = $4112
BG0_SCROLL_X = $4114
BG1_SCROLL_X = $4118
DMA_SRC_LO   = $4120
DMA_SRC_HI   = $4121
DMA_DST_LO   = $4122
DMA_DST_HI   = $4123
DMA_LEN_LO   = $4124
DMA_LEN_HI   = $4125
DMA_EXEC     = $4126
JAPU_BASE    = $4140
JES_UNLOCK   = $41FF

OAM_BUF      = $0300      ; 512-byte shadow OAM in linear 8KB Low RAM!

.segment "ZEROPAGE"
frame_lo:    .res 1
frame_hi:    .res 1
ship_x:      .res 1
ship_y:      .res 1
laser_x:     .res 4
laser_y:     .res 4
fire_cd:     .res 1
score_lo:    .res 1
score_hi:    .res 1
bg0_x:       .res 2
bg1_x:       .res 2
music_tick:  .res 1
music_step:  .res 1
sfx_timer:   .res 1
ptr_lo:      .res 1
ptr_hi:      .res 1
orb_x:       .res 16
orb_y:       .res 16

.segment "CODE"
reset:
    sei
    cld
    ldx #$FF
    txs

    lda #$4A
    sta JES_UNLOCK
    lda #$53
    sta JES_UNLOCK

    lda #$07
    sta SYS_CTRL          ; 3.58 MHz + 9-Bit JPU + 6-Ch JAPU

    ; Load 256-color 9-Bit ($0RGB) Palette RAM
    lda #<game_palettes
    sta DMA_SRC_LO
    lda #>game_palettes
    sta DMA_SRC_HI
    stz DMA_DST_LO
    stz DMA_DST_HI
    stz DMA_LEN_LO
    lda #$02              ; 512 bytes
    sta DMA_LEN_HI
    lda #$02              ; Palette target
    sta DMA_EXEC

    ; Initialize player & 16 multi-shaded 9-bit enemy orbs
    lda #36
    sta ship_x
    lda #120
    sta ship_y
    stz fire_cd
    stz score_lo
    stz score_hi
    stz music_tick
    stz music_step
    stz sfx_timer

    ldx #0
@init_l:
    lda #$FF
    sta laser_y,x
    inx
    cpx #4
    bcc @init_l

    ldx #0
@init_orbs:
    txa
    asl
    asl
    asl
    asl
    clc
    adc #90
    sta orb_x,x
    txa
    and #$07
    asl
    asl
    asl
    asl
    clc
    adc #52
    sta orb_y,x
    inx
    cpx #16
    bcc @init_orbs

    jsr build_parallax_world

    ; Arm Hardware Scanline IRQ at line 24 (locks top HUD bar while scrolling world below!)
    lda #24
    sta JPU_IRQ_LINE
    lda #$C0              ; VBlank NMI + Scanline IRQ enabled
    sta IRQ_ENABLE
    lda #$07              ; BG0 + BG1 + Sprites
    sta JPU_CTRL
    cli

loop:
    wai
    bra loop

; --- Hardware Scanline 24 Raster Split IRQ ---
irq:
    pha
    lda #$40
    sta IRQ_STATUS        ; Acknowledge scanline IRQ
    lda bg0_x
    sta BG0_SCROLL_X
    lda bg0_x+1
    sta BG0_SCROLL_X+1
    lda bg1_x
    sta BG1_SCROLL_X
    lda bg1_x+1
    sta BG1_SCROLL_X+1
    pla
    rti

; --- VBlank NMI ---
nmi:
    pha
    phx
    phy

    ; Lock HUD scroll = 0 during lines 0..23 until Scanline 24 IRQ fires!
    stz BG0_SCROLL_X
    stz BG0_SCROLL_X+1
    stz BG1_SCROLL_X
    stz BG1_SCROLL_X+1

    ; Instant 512-byte JPU Hardware OAM DMA from $0300
    stz DMA_SRC_LO
    lda #>OAM_BUF
    sta DMA_SRC_HI
    stz DMA_DST_LO
    stz DMA_DST_HI
    stz DMA_LEN_LO
    lda #$02
    sta DMA_LEN_HI
    lda #$01              ; OAM target
    sta DMA_EXEC

    inc frame_lo
    bne @f_ok
    inc frame_hi
@f_ok:

    ; Advance dual-layer parallax scroll speeds (BG0 = 2px/f, BG1 = 1px/f)
    lda bg0_x
    clc
    adc #2
    sta bg0_x
    bcc @b0_ok
    lda bg0_x+1
    eor #1
    sta bg0_x+1
@b0_ok:
    inc bg1_x
    bne @b1_ok
    lda bg1_x+1
    eor #1
    sta bg1_x+1
@b1_ok:

    jsr update_gameplay
    jsr build_oam_frame
    jsr update_stereo_music

    ; Update Score digits on HUD (row 1, col 26)
    lda #$B4
    sta JPU_VADDR_LO
    lda #$80
    sta JPU_VADDR_HI
    lda score_hi
    lsr
    lsr
    lsr
    lsr
    clc
    adc #16               ; '0' = tile 16
    sta JPU_VDATA
    lda #(2 << 2)
    sta JPU_VDATA
    lda score_hi
    and #$0F
    clc
    adc #16
    sta JPU_VDATA
    lda #(2 << 2)
    sta JPU_VDATA
    lda score_lo
    lsr
    lsr
    lsr
    lsr
    clc
    adc #16
    sta JPU_VDATA
    lda #(2 << 2)
    sta JPU_VDATA
    lda score_lo
    and #$0F
    clc
    adc #16
    sta JPU_VDATA
    lda #(2 << 2)
    sta JPU_VDATA

    ply
    plx
    pla
    rti

update_gameplay:
    lda PAD0_LO
    tax
    ; Up ($10)
    and #$10
    beq @chk_dn
    lda ship_y
    cmp #32
    bcc @chk_dn
    dec ship_y
    dec ship_y
@chk_dn:
    txa
    and #$20
    beq @chk_lt
    lda ship_y
    cmp #212
    bcs @chk_lt
    inc ship_y
    inc ship_y
@chk_lt:
    txa
    and #$40
    beq @chk_rt
    lda ship_x
    cmp #10
    bcc @chk_rt
    dec ship_x
    dec ship_x
@chk_rt:
    txa
    and #$80
    beq @chk_fire
    lda ship_x
    cmp #220
    bcs @chk_fire
    inc ship_x
    inc ship_x

@chk_fire:
    lda fire_cd
    beq @can_fire
    dec fire_cd
    bra @move_lasers
@can_fire:
    txa
    and #$03              ; A or B fires plasma bolt!
    beq @move_lasers
    ldy #0
@find_slot:
    lda laser_y,y
    cmp #240
    bcs @spawn_laser
    iny
    cpy #4
    bcc @find_slot
    bra @move_lasers
@spawn_laser:
    lda ship_x
    clc
    adc #8
    sta laser_x,y
    lda ship_y
    sta laser_y,y
    lda #8
    sta fire_cd
    ; Trigger stereo laser synth sweep on JAPU CH3
    lda #<$0D00
    sta JAPU_BASE+24+0
    lda #>$0D00
    sta JAPU_BASE+24+1
    lda #$EE
    sta JAPU_BASE+24+2
    lda #$C1
    sta JAPU_BASE+24+3
    lda #6
    sta sfx_timer

@move_lasers:
    ldx #0
@l_lp:
    lda laser_y,x
    cmp #240
    bcs @l_next
    lda laser_x,x
    clc
    adc #6
    sta laser_x,x
    bcc @l_next
    lda #$FF
    sta laser_y,x
@l_next:
    inx
    cpx #4
    bcc @l_lp

    ; Move 16 orbs & check laser collisions
    ldx #0
@orb_lp:
    dec orb_x,x
    dec orb_x,x
    lda orb_x,x
    cmp #250
    bcc @chk_hit
    ; Respawn on right edge
    lda #248
    sta orb_x,x
@chk_hit:
    ldy #0
@hit_lp:
    lda laser_y,y
    cmp #240
    bcs @hit_nxt
    sec
    sbc orb_y,x
    clc
    adc #8
    cmp #16
    bcs @hit_nxt
    lda laser_x,y
    sec
    sbc orb_x,x
    clc
    adc #8
    cmp #16
    bcs @hit_nxt

    ; Hit! Respawn orb, clear laser, increment BCD-like hex score
    lda #$FF
    sta laser_y,y
    lda #248
    sta orb_x,x
    lda orb_y,x
    adc #37
    and #$7F
    clc
    adc #44
    sta orb_y,x
    inc score_lo
    bne @hit_sfx
    inc score_hi
@hit_sfx:
    lda #<$0980
    sta JAPU_BASE+24+0
    lda #>$0980
    sta JAPU_BASE+24+1
    lda #$FF
    sta JAPU_BASE+24+2
    lda #$C5
    sta JAPU_BASE+24+3
    lda #8
    sta sfx_timer
@hit_nxt:
    iny
    cpy #4
    bcc @hit_lp
    inx
    cpx #16
    bcc @orb_lp
    rts

build_oam_frame:
    ; Clear OAM shadow
    ldx #0
    lda #$F8
@clr:
    sta OAM_BUF,x
    sta OAM_BUF+256,x
    inx
    bne @clr

    ; Sprite 0: Player 9-Bit Starfighter
    lda ship_y
    sta OAM_BUF+0
    lda #72
    sta OAM_BUF+1
    lda #$00              ; Sprite Palette 8
    sta OAM_BUF+2
    lda ship_x
    sta OAM_BUF+3

    ; Sprites 1..4: Lasers
    ldx #0
    ldy #4
@l_oam:
    lda laser_y,x
    sta OAM_BUF+0,y
    lda #73
    sta OAM_BUF+1,y
    lda #$01              ; Sprite Palette 9
    sta OAM_BUF+2,y
    lda laser_x,x
    sta OAM_BUF+3,y
    iny
    iny
    iny
    iny
    inx
    cpx #4
    bcc @l_oam

    ; Sprites 5..20: 16 Shaded 9-Bit Enemy Spheres cycling across Palettes 10..13!
    ldx #0
@o_oam:
    lda orb_y,x
    sta OAM_BUF+0,y
    lda #74
    sta OAM_BUF+1,y
    txa
    and #$03
    clc
    adc #2                ; Palettes 10..13
    sta OAM_BUF+2,y
    lda orb_x,x
    sta OAM_BUF+3,y
    iny
    iny
    iny
    iny
    inx
    cpx #16
    bcc @o_oam
    rts

update_stereo_music:
    ; Decay laser SFX pitch
    lda sfx_timer
    beq @seq
    dec sfx_timer
    bne @seq
    stz JAPU_BASE+24+3

@seq:
    inc music_tick
    lda music_tick
    cmp #9
    bcc @rts
    stz music_tick

    ldx music_step
    ; CH0: Driving Synth Bass (Left-center pan $D9, Sawtooth)
    lda bass_lo,x
    sta JAPU_BASE+0
    lda bass_hi,x
    sta JAPU_BASE+1
    lda #$B8
    sta JAPU_BASE+2
    lda #$C7              ; Preset 7 Crispy Bass
    sta JAPU_BASE+3

    ; CH1: Stereo Arpeggio (Panned Left $E3, Pulse 25%)
    lda arp_lo,x
    sta JAPU_BASE+8+0
    lda arp_hi,x
    sta JAPU_BASE+8+1
    lda #$C3
    sta JAPU_BASE+8+2
    lda #$C3
    sta JAPU_BASE+8+3

    ; CH2: Stereo Lead Melody (Panned Right $3E, FM Brass)
    lda lead_lo,x
    beq @rest_lead
    sta JAPU_BASE+16+0
    lda lead_hi,x
    sta JAPU_BASE+16+1
    lda #$3C
    sta JAPU_BASE+16+2
    lda #$C5
    sta JAPU_BASE+16+3
    bra @adv
@rest_lead:
    stz JAPU_BASE+16+3

@adv:
    inx
    txa
    and #$0F
    sta music_step
@rts:
    rts

build_parallax_world:
    ; Clear BG0 ($8000) & BG1 ($A000)
    stz JPU_VADDR_LO
    lda #$80
    sta JPU_VADDR_HI
    ldy #$40              ; 16KB ($8000..$BFFF)
    ldx #0
@c_all:
    stz JPU_VDATA
    dex
    bne @c_all
    dey
    bne @c_all

    ; Draw Top HUD text on BG0 Row 1: "NEON HORIZON 512  HITS:0000"
    lda #$84
    sta JPU_VADDR_LO
    lda #$80
    sta JPU_VADDR_HI
    ldx #0
@hud_lp:
    lda str_hud,x
    beq @hud_done
    sec
    sbc #32
    sta JPU_VDATA
    lda #(1 << 2)
    sta JPU_VDATA
    inx
    bra @hud_lp
@hud_done:

    ; Draw 512-Color RGB333 Spectrum Ribbon along Row 2 (16 rainbow tiles!)
    stz JPU_VADDR_LO
    lda #$81
    sta JPU_VADDR_HI
    ldx #0
@rib_lp:
    txa
    and #$0E
    lsr
    clc
    adc #81               ; Swatch tiles 81..88
    sta JPU_VDATA
    lda #(6 << 2)         ; Rainbow palette 6
    sta JPU_VDATA
    inx
    cpx #64
    bcc @rib_lp

    ; Populate BG1 ($A000) with sunset sky gradient bands, distant mountains & synthwave floor
    stz JPU_VADDR_LO
    lda #$A0
    sta JPU_VADDR_HI
    ldy #0
@bg1_r:
    ldx #0
@bg1_c:
    cpy #3
    bcc @sky_dark
    cpy #17
    bcc @sky_stars
    cpy #17
    beq @mtn_top
    cpy #22
    bcc @mtn_body
    ; Neon perspective grid floor (rows 22..29)
    lda #69
    sta JPU_VDATA
    lda #(4 << 2)
    sta JPU_VDATA
    bra @nx1
@mtn_top:
    lda #70
    sta JPU_VDATA
    lda #(3 << 2)
    sta JPU_VDATA
    bra @nx1
@mtn_body:
    lda #71
    sta JPU_VDATA
    lda #(3 << 2)
    sta JPU_VDATA
    bra @nx1
@sky_stars:
    txa
    eor ptr_lo
    adc #13
    sta ptr_lo
    and #$1F
    cmp #1
    beq @s_a
    cmp #9
    beq @s_b
@sky_dark:
    stz JPU_VDATA
    stz JPU_VDATA
    bra @nx1
@s_a:
    lda #67
    sta JPU_VDATA
    lda #(1 << 2)
    sta JPU_VDATA
    bra @nx1
@s_b:
    lda #68
    sta JPU_VDATA
    lda #(2 << 2)
    sta JPU_VDATA
@nx1:
    inx
    cpx #64
    bcc @bg1_c
    iny
    cpy #30
    bcc @bg1_r

    ; Foreground fast-scrolling neon clouds/pillars on BG0 Row 27..28
    stz JPU_VADDR_LO
    lda #$8D
    sta JPU_VADDR_HI
    ldx #0
@fg_c:
    lda #66
    sta JPU_VDATA
    lda #(5 << 2)
    sta JPU_VDATA
    inx
    cpx #64
    bcc @fg_c
    rts

.segment "RODATA"
str_hud: .asciiz "NEON HORIZON 512   HITS:"

; 16-step synthwave note tables (phase_inc = freq * 65536 / 48000)
bass_lo: .byte $98,$98,$98,$98, $B6,$B6,$B6,$B6, $CC,$CC,$CC,$CC, $B6,$B6,$E5,$E5
bass_hi: .byte $00,$00,$00,$00, $00,$00,$00,$00, $00,$00,$00,$00, $00,$00,$00,$00

arp_lo:  .byte $30,$6C,$CC,$6C, $6C,$B6,$30,$B6, $98,$30,$6C,$30, $6C,$E5,$30,$E5
arp_hi:  .byte $01,$01,$01,$01, $01,$01,$02,$01, $01,$02,$02,$02, $01,$01,$02,$01

lead_lo: .byte $60,$00,$D8,$30, $98,$00,$60,$00, $30,$98,$D8,$00, $60,$00,$00,$00
lead_hi: .byte $02,$00,$02,$03, $03,$00,$03,$00, $03,$03,$03,$00, $02,$00,$00,$00

game_palettes:
    ; BG Pal 0: Deep Space Sunset Backdrop ($0103)
    .word $0103, $0102, $0456, $0677, $0777, 0,0,0,0,0,0,0,0,0,0,0
    ; BG Pal 1: Cyan HUD & Stars
    .word $0103, $0024, $0157, $0377, $0777, 0,0,0,0,0,0,0,0,0,0,0
    ; BG Pal 2: Solar Gold Score & Stars
    .word $0103, $0310, $0640, $0761, $0775, 0,0,0,0,0,0,0,0,0,0,0
    ; BG Pal 3: 9-Bit Sunset Mountains (Violet -> Crimson -> Gold!)
    .word $0103, $0203, $0314, $0515, $0734, $0763, 0,0,0,0,0,0,0,0,0,0
    ; BG Pal 4: Outrun Neon Grid
    .word $0103, $0103, $0305, $0516, $0716, $0267, 0,0,0,0,0,0,0,0,0,0
    ; BG Pal 5: Foreground Cyber Rail
    .word $0103, $0023, $0045, $0167, $0577, 0,0,0,0,0,0,0,0,0,0,0
    ; BG Pal 6: 15-Stop Smooth RGB333 Spectrum Ribbon
    .word $0103, $0700, $0730, $0760, $0470, $0072, $0076, $0047
    .word $0217, $0507, $0705, $0735, $0766, $0777, $0577, $0275
    ; BG Pal 7
    .word $0103, $0222, $0444, $0666, $0777, 0,0,0,0,0,0,0,0,0,0,0

    ; Sprite Pal 8: 10-Color Shaded Starfighter (Metallic Blue + Cyan Canopy + Afterburner!)
    .word $0000, $0000, $0000, $0000, $0124, $0246, $0367, $0677
    .word $0730, $0277, $0772, $0750, $0777, $0000, $0000, $0722
    ; Sprite Pal 9: Plasma Laser Bolt
    .word $0000,0,0,0,0,0,0,0, 0,0,0,$0267,$0577,0,$0774,$0777
    ; Sprite Pal 10: Ruby 3D Shaded Sphere (7 smooth RGB333 stops!)
    .word $0000, $0200, $0301, $0501, $0612, $0723, $0745, $0766, 0,0,0,0,0,0,0,$0777
    ; Sprite Pal 11: Emerald 3D Shaded Sphere
    .word $0000, $0020, $0031, $0052, $0163, $0274, $0475, $0676, 0,0,0,0,0,0,0,$0777
    ; Sprite Pal 12: Sapphire 3D Shaded Sphere
    .word $0000, $0002, $0014, $0126, $0147, $0257, $0467, $0677, 0,0,0,0,0,0,0,$0777
    ; Sprite Pal 13: Solar Amber 3D Shaded Sphere
    .word $0000, $0210, $0420, $0530, $0640, $0751, $0763, $0775, 0,0,0,0,0,0,0,$0777
    ; Sprite Pal 14 & 15
    .repeat 32
        .word $0000
    .endrepeat

.segment "VECTORS"
    .word nmi
    .word reset
    .word irq
"""


PALETTE_LAB_ASM = r"""
; ============================================================================
; 512-COLOR RGB333 SPECTRUM LAB (.jes)
;   Uses JPU 256x240 8bpp Linear Chunky Bitmap Mode (JPU_CTRL bit 6) +
;   Hardware Mid-Screen Scanline Palette Split at Line 128 to display ALL 512
;   simultaneous hardware RGB333 ($000..$777) colors on screen at once!
; ============================================================================
.setcpu "65C02"

JPU_VADDR_LO = $2008
JPU_VADDR_HI = $2009
JPU_VDATA    = $200A
JPU_PADDR    = $200B
JPU_PDATA    = $200C
SYS_CTRL     = $4101
IRQ_STATUS   = $4102
IRQ_ENABLE   = $4103
PAD0_LO      = $4108
JPU_CTRL     = $4110
JPU_IRQ_LINE = $4112
JAPU_CH0     = $4140
JES_UNLOCK   = $41FF

.segment "ZEROPAGE"
px: .res 1
py: .res 1
c_idx: .res 1
prev_p: .res 1
wave_id: .res 1

.segment "CODE"
reset:
    sei
    cld
    ldx #$FF
    txs

    lda #$4A
    sta JES_UNLOCK
    lda #$53
    sta JES_UNLOCK
    lda #$07
    sta SYS_CTRL

    stz wave_id
    stz prev_p

    ; Fill 256x240 bitmap in JPU VRAM:
    ;   Lines 16..111 (top half):    Colors 0..255 (16x8 grid of 16x12 swatches)
    ;   Lines 128..223 (bottom half): Colors 256..511 (via Scanline 124 IRQ palette swap!)
    stz JPU_VADDR_LO
    stz JPU_VADDR_HI
    ldy #0
@ylp:
    ldx #0
@xlp:
    cpy #16
    bcc @border
    cpy #112
    bcc @top_grid
    cpy #128
    bcc @border
    cpy #224
    bcc @bot_grid
@border:
    stz JPU_VDATA
    bra @nx
@top_grid:
    tya
    sec
    sbc #16
    lsr
    lsr
    lsr                   ; (y-16)/8 -> 0..11; clamp/map 16x16 across 96px:
    ; Map 96 lines -> 16 rows of 6px each!
    tya
    sec
    sbc #16
    ldx #0
    ; Fast /6 lookup via table
    tay
    lda div6_tbl,y
    asl
    asl
    asl
    asl
    sta c_idx
    ; Restore Y & loop X properly
    bra @fill_row_6
@bot_grid:
    tya
    sec
    sbc #128
    tay
    lda div6_tbl,y
    asl
    asl
    asl
    asl
    sta c_idx
@fill_row_6:
    ; Write 16 swatches x 16 pixels = 256 bytes for this scanline!
    ldx #0
@sw_lp:
    txa
    lsr
    lsr
    lsr
    lsr
    ora c_idx
    sta JPU_VDATA
    inx
    bne @sw_lp
    ; Recover outer scanline Y from JPU_VADDR_HI
    ldy JPU_VADDR_HI
    bra @next_y
@nx:
    inx
    bne @xlp
    iny
@next_y:
    cpy #240
    bcc @ylp

    jsr load_pal_half_0

    lda #124
    sta JPU_IRQ_LINE
    lda #$C0              ; VBlank NMI + Scanline 124 IRQ
    sta IRQ_ENABLE
    lda #$40              ; BITMAP_MODE = 1 (256x240x8bpp)
    sta JPU_CTRL
    cli

@idle:
    wai
    bra @idle

; Mid-screen Scanline 124 IRQ swaps in colors 256..511 ($400..$777)!
irq:
    pha
    phx
    phy
    lda #$40
    sta IRQ_STATUS
    jsr load_pal_half_1
    ply
    plx
    pla
    rti

nmi:
    pha
    phx
    phy
    jsr load_pal_half_0

    ; Press A/B/Left/Right to audition the 8 built-in stereo wavetable presets!
    lda PAD0_LO
    tax
    eor prev_p
    and PAD0_LO
    stx prev_p
    and #$83
    beq @done
    inc wave_id
    lda wave_id
    and #$07
    ora #$C0
    pha
    lda #<$04EC
    sta JAPU_CH0+0
    lda #>$04EC
    sta JAPU_CH0+1
    lda #$DD
    sta JAPU_CH0+2
    pla
    sta JAPU_CH0+3
@done:
    ply
    plx
    pla
    rti

; Colors 0..255 (R = 0..3, G = 0..7, B = 0..7)
load_pal_half_0:
    stz JPU_PADDR
    ldx #0
@lp0:
    txa
    and #$07              ; B (0..7)
    sta px
    txa
    lsr
    lsr
    lsr
    and #$07              ; G (0..7)
    asl
    asl
    asl
    asl
    ora px
    sta JPU_PDATA         ; Low byte $GB
    txa
    lsr
    lsr
    lsr
    lsr
    lsr
    lsr
    and #$03              ; R (0..3)
    sta JPU_PDATA         ; High byte $0R
    inx
    bne @lp0
    ; Backdrop index 0 = dark charcoal $0112
    stz JPU_PADDR
    lda #$12
    sta JPU_PDATA
    lda #$01
    sta JPU_PDATA
    rts

; Colors 256..511 (R = 4..7, G = 0..7, B = 0..7)
load_pal_half_1:
    stz JPU_PADDR
    ldx #0
@lp1:
    txa
    and #$07
    sta px
    txa
    lsr
    lsr
    lsr
    and #$07
    asl
    asl
    asl
    asl
    ora px
    sta JPU_PDATA
    txa
    lsr
    lsr
    lsr
    lsr
    lsr
    lsr
    and #$03
    ora #$04              ; R (4..7)
    sta JPU_PDATA
    inx
    bne @lp1
    stz JPU_PADDR
    lda #$12
    sta JPU_PDATA
    lda #$01
    sta JPU_PDATA
    rts

.segment "RODATA"
div6_tbl:
    .repeat 96, I
        .byte I / 6
    .endrepeat

.segment "VECTORS"
    .word nmi
    .word reset
    .word irq
"""


def assemble_32k(work_dir, name, asm_src):
    os.makedirs(work_dir, exist_ok=True)
    cfg_path = os.path.join(work_dir, "rom32k.cfg")
    asm_path = os.path.join(work_dir, f"{name}.s")
    obj_path = os.path.join(work_dir, f"{name}.o")
    bin_path = os.path.join(work_dir, f"{name}.bin")

    with open(cfg_path, "w") as f:
        f.write(LD_CFG_32K)
    with open(asm_path, "w") as f:
        f.write(asm_src)

    subprocess.run(["/opt/homebrew/bin/ca65", "--cpu", "65C02", asm_path, "-o", obj_path], cwd=work_dir, check=True)
    subprocess.run(["/opt/homebrew/bin/ld65", "-C", cfg_path, obj_path, "-o", bin_path], cwd=work_dir, check=True)
    return open(bin_path, "rb").read()


def make_jes_rom(prg_bytes, chr_bytes=b"", turbo=True):
    assert len(prg_bytes) % 8192 == 0
    assert len(chr_bytes) % 8192 == 0
    hdr = bytearray(16)
    hdr[0:4] = b"JES\x1A"
    hdr[4] = 0x01
    hdr[5] = len(prg_bytes) // 8192
    hdr[6] = len(chr_bytes) // 8192
    hdr[7] = 1
    hdr[8] = (0x02 if turbo else 0x00) | 0x04
    return bytes(hdr) + prg_bytes + chr_bytes


def main():
    os.makedirs(SD_ROMS_DIR, exist_ok=True)
    bios_dir = os.path.join(ROMS_DIR, "bios")
    os.makedirs(bios_dir, exist_ok=True)

    chr_8k = build_shared_chr_bank()
    with open(os.path.join(bios_dir, "shared_chr.bin"), "wb") as f:
        f.write(chr_8k)

    # 1. Assemble 32 KB JES Boot Menu BIOS
    bios_bin = assemble_32k(bios_dir, "jes_bios", BIOS_ASM)
    bios_out = os.path.join(bios_dir, "jes_bios.bin")
    with open(bios_out, "wb") as f:
        f.write(bios_bin)
    print(f"Built 65C02 Boot BIOS ({len(bios_bin)} bytes): {bios_out}")

    # Also emit C header so BIOS is compiled straight into RP2350B / Simulator Flash!
    c_hdr = os.path.join(ROOT, "firmware", "chipset", "jes_bios_rom.h")
    with open(c_hdr, "w") as f:
        f.write("#ifndef JES_BIOS_ROM_H\n#define JES_BIOS_ROM_H\n#include <stdint.h>\n")
        f.write(f"static const uint8_t k_jes_bios_rom[{len(bios_bin)}] = {{\n")
        for i in range(0, len(bios_bin), 16):
            chunk = ", ".join(f"0x{b:02X}" for b in bios_bin[i:i+16])
            f.write(f"    {chunk},\n")
        f.write("};\n#endif\n")

    # 2. Assemble Playable 9-Bit Showcase Game: Neon Horizon 512 (.jes)
    nh_prg = assemble_32k(os.path.join(ROMS_DIR, "neon_horizon"), "neon_horizon", NEON_GAME_ASM)
    nh_path = os.path.join(SD_ROMS_DIR, "Neon Horizon 512.jes")
    with open(nh_path, "wb") as f:
        f.write(make_jes_rom(nh_prg, chr_8k, turbo=True))
    print(f"Built 9-Bit Native Game: {nh_path}")

    # 3. Assemble 512-Color RGB333 Spectrum & Synth Lab (.jes)
    pl_prg = assemble_32k(os.path.join(ROMS_DIR, "palette_lab"), "palette_lab", PALETTE_LAB_ASM)
    pl_path = os.path.join(SD_ROMS_DIR, "512-Color Spectrum Lab.jes")
    with open(pl_path, "wb") as f:
        f.write(make_jes_rom(pl_prg, b"", turbo=True))
    print(f"Built 512-Color Lab ROM: {pl_path}")

    # 4. Assemble Pure Z80 9-Bit Showcase Game: Z80 Star Swarm 9-Bit (.jez)
    z80_rom = build_z80_star_swarm_jez(chr_8k)
    z80_path = os.path.join(SD_ROMS_DIR, "Z80 Star Swarm 9-Bit.jez")
    with open(z80_path, "wb") as f:
        f.write(z80_rom)
    print(f"Built Pure Z80 9-Bit Game ({len(z80_rom)} bytes): {z80_path}")

    # 5. Assemble Asymmetric Dual-CPU (W65C02S + Z84C00 Z80) Showcase (.jes)
    dual_rom = build_dual_cpu_synth_coop_jes(os.path.join(ROMS_DIR, "dual_coop"), chr_8k)
    dual_path = os.path.join(SD_ROMS_DIR, "Dual-CPU 6502+Z80 Co-Op.jes")
    with open(dual_path, "wb") as f:
        f.write(dual_rom)
    print(f"Built Asymmetric Dual-CPU (65C02 + Z80) ROM ({len(dual_rom)} bytes): {dual_path}")

    # 6. Assemble Genuine Sega Master System (.sms) Cartridge (TMR SEGA + Mode 4 VDP + SN76489 PSG)
    sms_rom = build_sms_emerald_runner_sms(FONT_8X8)
    sms_path = os.path.join(SD_ROMS_DIR, "SMS Emerald Hill Runner.sms")
    with open(sms_path, "wb") as f:
        f.write(sms_rom)
    print(f"Built Sega Master System ROM ({len(sms_rom)} bytes, TMR SEGA): {sms_path}")

    # 7. Compile SDCC Native Z84C00 9-Bit Arcade Games (Pacific 1943, Iron Citadel, Prism Breaker 512)
    import sys as _sys
    _z80_sdk = os.path.join(ROMS_DIR, "z80_sdk")
    if _z80_sdk not in _sys.path:
        _sys.path.insert(0, _z80_sdk)
    from build_z80_games import build_all_z80_games
    build_all_z80_games(SD_ROMS_DIR)

    # 8. Build Original MIT RetroShield Z80 SBC Computer ROMs (Monitor + Tiny BASIC)
    _z80_sbc = os.path.join(ROMS_DIR, "z80_sbc")
    if _z80_sbc not in _sys.path:
        _sys.path.insert(0, _z80_sbc)
    from build_z80_sbc_roms import build_all_z80_sbc_roms
    build_all_z80_sbc_roms(SD_ROMS_DIR)

    # 8b. Build Original MIT TI-85 Hardware Self-Test & Grapher Demo ROM (.85r)
    _z80_ti85 = os.path.join(ROMS_DIR, "z80_ti85")
    if _z80_ti85 not in _sys.path:
        _sys.path.insert(0, _z80_ti85)
    from build_ti85_demo import build_ti85_demo
    build_ti85_demo()

    # 9. Optionally link your own local .nes or RetroShield .z80/.sbc ROMs into sdcard/roms/.
    #    Third-party copyrighted binaries are never included in this repository.
    for env_var, exts in [("JES_EXTRA_NES_DIR", (".nes",)), ("JES_EXTRA_Z80_DIR", (".z80", ".sbc"))]:
        extra_dir = os.environ.get(env_var)
        if extra_dir and os.path.isdir(extra_dir):
            for fn in sorted(os.listdir(extra_dir)):
                if fn.lower().endswith(exts):
                    src = os.path.join(extra_dir, fn)
                    dst = os.path.join(SD_ROMS_DIR, fn)
                    if os.path.exists(src) and not os.path.exists(dst):
                        os.symlink(src, dst)
                        print(f"Linked extra ROM: {dst} -> {src}")


if __name__ == "__main__":
    main()
