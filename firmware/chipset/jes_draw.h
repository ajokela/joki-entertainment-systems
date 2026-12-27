#ifndef JES_DRAW_H
#define JES_DRAW_H

/*
 * Fast line drawing. Included once, by jes_chipset.c.
 *
 * A line is drawn eight pixels at a time into one byte per pixel, then turned into colours through a table, and the
 * sprites go on top. The old code worked out every pixel from scratch and needed up to four times the length of a line.
 *
 * The code reads the registers only from the job, never from `sys`, so another core can draw while the processors run
 * on. It never writes to `sys`: the sprite flags are the return value.
 *
 * Every function exists twice, for RGB565 (the console) and for ARGB8888 (the simulator). `wide` is a constant in each
 * caller, so the compiler drops the other half.
 */

#define JES_DRAW_INLINE static inline __attribute__((always_inline))

/* Half a bit-plane byte as four pixels, one per byte, the leftmost in the lowest byte. The second table is mirrored. */
static const uint32_t JES_FAST_TABLE(k_px4)[16] = {
    0x00000000u, 0x01000000u, 0x00010000u, 0x01010000u, 0x00000100u, 0x01000100u, 0x00010100u, 0x01010100u,
    0x00000001u, 0x01000001u, 0x00010001u, 0x01010001u, 0x00000101u, 0x01000101u, 0x00010101u, 0x01010101u
};
static const uint32_t JES_FAST_TABLE(k_px4_mirror)[16] = {
    0x00000000u, 0x00000001u, 0x00000100u, 0x00000101u, 0x00010000u, 0x00010001u, 0x00010100u, 0x00010101u,
    0x01000000u, 0x01000001u, 0x01000100u, 0x01000101u, 0x01010000u, 0x01010001u, 0x01010100u, 0x01010101u
};

/* The NES colours as RGB565. A test compares them with k_nes_palette_argb. */
static const uint16_t JES_FAST_TABLE(k_nes_palette_565)[64] = {
#define P(c) (uint16_t)((((c) >> 8) & 0xF800u) | (((c) >> 5) & 0x07E0u) | (((c) >> 3) & 0x001Fu))
    P(0x626262), P(0x001FB2), P(0x2404C8), P(0x5200B2), P(0x730076), P(0x800024), P(0x730B00), P(0x522800),
    P(0x244400), P(0x005700), P(0x005C00), P(0x005324), P(0x003C76), P(0x000000), P(0x000000), P(0x000000),
    P(0xABABAB), P(0x0D57FF), P(0x4B30FF), P(0x8A13FF), P(0xBC08D6), P(0xD21269), P(0xC72E00), P(0x9D5400),
    P(0x607B00), P(0x209800), P(0x00A300), P(0x009942), P(0x007DB4), P(0x000000), P(0x000000), P(0x000000),
    P(0xFFFFFF), P(0x53AEFF), P(0x9085FF), P(0xD365FF), P(0xFF57FF), P(0xFF5DCF), P(0xFF7757), P(0xFA9E00),
    P(0xBDBF00), P(0x7AE700), P(0x43F611), P(0x26EF7E), P(0x2CD5F6), P(0x4E4E4E), P(0x000000), P(0x000000),
    P(0xFFFFFF), P(0xB6E1FF), P(0xCED1FF), P(0xE9C3FF), P(0xFFBCFF), P(0xFFBDF4), P(0xFFC6C3), P(0xFFD59A),
    P(0xE9E681), P(0xCEF481), P(0xB6FB9A), P(0xA9FAC3), P(0xA9F0F4), P(0xB8B8B8), P(0x000000), P(0x000000)
#undef P
};

JES_DRAW_INLINE uint16_t draw_argb_to_565(uint32_t c) {
    return (uint16_t)(((c >> 8) & 0xF800u) | ((c >> 5) & 0x07E0u) | ((c >> 3) & 0x001Fu));
}

JES_DRAW_INLINE uint32_t draw_load32(const void *p) {
    uint32_t w;
    memcpy(&w, p, 4);
    return w;
}

JES_DRAW_INLINE void draw_store32(void *p, uint32_t w) {
    memcpy(p, &w, 4);
}

/* 0xFF in every byte of `px` that is not 0. The bytes must be 0..15. */
JES_DRAW_INLINE uint32_t draw_opaque_mask(uint32_t px) {
    uint32_t t = (px + 0x0F0F0F0Fu) & 0x10101010u;
    return (t << 4) - (t >> 4);
}

/* One colour table per line, in the width that the caller draws */
typedef union {
    uint16_t c16[32];
    uint32_t c32[32];
} draw_lut_t;

JES_DRAW_INLINE void draw_put(void *out, uint32_t x, const void *lut, uint32_t i, bool wide) {
    if (wide) ((uint32_t *)out)[x] = ((const uint32_t *)lut)[i];
    else      ((uint16_t *)out)[x] = ((const uint16_t *)lut)[i];
}

/* 256 colour numbers -> 256 colours. Only the low `bits` of every number count. */
JES_DRAW_INLINE void draw_colours(void *out, const uint8_t *px, const void *lut, uint32_t bits, bool wide) {
    const uint32_t m = (1u << bits) - 1u;
    if (wide) {
        for (uint32_t x = 0; x < 256u; x++) ((uint32_t *)out)[x] = ((const uint32_t *)lut)[px[x] & m];
        return;
    }
    const uint16_t *l = (const uint16_t *)lut;
    uint16_t *o = (uint16_t *)out;
    for (uint32_t x = 0; x < 256u; x += 4u) {
        uint32_t w = draw_load32(px + x);
        draw_store32(o + x,      l[w & m]         | ((uint32_t)l[(w >> 8) & m]  << 16));
        draw_store32(o + x + 2u, l[(w >> 16) & m] | ((uint32_t)l[(w >> 24) & m] << 16));
    }
}

JES_DRAW_INLINE void draw_fill(void *out, const void *lut, uint32_t i, bool wide) {
    if (wide) {
        uint32_t c = ((const uint32_t *)lut)[i];
        for (uint32_t x = 0; x < 256u; x++) ((uint32_t *)out)[x] = c;
    } else {
        uint32_t c = ((const uint16_t *)lut)[i] * 0x00010001u;
        for (uint32_t x = 0; x < 256u; x += 2u) draw_store32((uint16_t *)out + x, c);
    }
}

/* ---------------------------------------------------------------------------------------------------------------------
 * NES 2C02. Pixel byte: bits 0-3 = background colour (0 = see-through), bit 6 = a sprite already has this pixel.
 * ------------------------------------------------------------------------------------------------------------------ */
JES_DRAW_INLINE const uint8_t *draw_chr_1k(const jes_system_t *sys, const jes_line_job_t *job, uint32_t slot) {
    uint32_t phys = (uint32_t)job->chr_1k[slot] << 10;
    uint32_t size = sys->chr_mem_size;
    if (phys >= size) phys = ((size & (size - 1u)) == 0u) ? (phys & (size - 1u)) : (phys % size);
    return sys->chr_mem + phys;
}

/* 33 tiles into `w`. The caller skips the first job->fine_x pixels. */
JES_DRAW_INLINE void draw_nes_background(const jes_system_t *sys, const jes_line_job_t *job, uint32_t *w) {
    uint32_t v      = job->v;
    uint32_t fine_y = (v >> 12) & 7u;
    uint32_t half   = (job->ctrl & 0x10u) ? 4u : 0u;
    const uint8_t *chr[4];
    for (uint32_t i = 0; i < 4u; i++) chr[i] = draw_chr_1k(sys, job, half + i) + fine_y;

    const uint8_t *nt[2]; /* this name table and the one to its right */
    nt[0] = sys->nes_ciram + map_ciram_addr(job->mirror, (uint16_t)(v & 0x0C00u));
    nt[1] = sys->nes_ciram + map_ciram_addr(job->mirror, (uint16_t)((v ^ 0x0400u) & 0x0C00u));
    uint32_t row      = v & 0x03E0u;
    uint32_t attr_row = 0x03C0u | ((v >> 4) & 0x38u);
    uint32_t attr_y   = (v >> 4) & 4u;
    uint32_t col      = v & 31u;

    for (uint32_t n = 0; n < 33u; n++, col++) {
        const uint8_t *t = nt[(col >> 5) & 1u];
        uint32_t cx    = col & 31u;
        uint32_t tile  = t[row | cx];
        uint32_t attr  = t[attr_row | (cx >> 2)];
        uint32_t pal   = ((attr >> (attr_y | (cx & 2u))) & 3u) * 0x04040404u;
        const uint8_t *p = chr[tile >> 6] + ((tile & 63u) << 4);
        uint32_t p0 = p[0], p1 = p[8];
        *w++ = pal | k_px4[p0 >> 4]  | (k_px4[p1 >> 4]  << 1);
        *w++ = pal | k_px4[p0 & 15u] | (k_px4[p1 & 15u] << 1);
    }
}

JES_DRAW_INLINE uint32_t draw_nes(const jes_system_t *sys, const jes_line_job_t *job, void *out, bool wide) {
    draw_lut_t lut;
    for (uint32_t i = 0; i < 32u; i++) {
        /* Colour 0 of every background palette is the backdrop */
        uint32_t c = job->pal[(i < 16u && (i & 3u) == 0u) ? 0u : i] & 0x3Fu;
        if (wide) lut.c32[i] = k_nes_palette_argb[c];
        else      lut.c16[i] = k_nes_palette_565[c];
    }

    uint32_t line[68];
    uint8_t *px = (uint8_t *)line;
    if (job->mask & 0x08u) {
        draw_nes_background(sys, job, line);
        px += job->fine_x;
        if (!(job->mask & 0x02u)) memset(px, 0, 8);
        draw_colours(out, px, &lut, 4u, wide);
    } else {
        memset(line, 0, sizeof(line));
        draw_fill(out, &lut, 0u, wide);
    }
    if (!(job->mask & 0x10u)) return 0u;

    uint32_t flags = 0u;
    uint32_t spr_h = (job->ctrl & 0x20u) ? 16u : 8u;
    uint32_t count = 0u;
    for (uint32_t i = 0; i < 64u; i++) {
        const uint8_t *s = sys->jpu_oam + i * 4u;
        uint32_t row = (uint32_t)job->y - s[0] - 1u;
        if (row >= spr_h) continue;
        if (count++ >= 8u) {
            flags |= JES_LINE_SPR_OVERFLOW;
            break;
        }
        uint32_t tile = s[1], attr = s[2], x = s[3];
        if (attr & 0x80u) row = spr_h - 1u - row;
        uint32_t half;
        if (spr_h == 8u) {
            half = (job->ctrl & 0x08u) ? 4u : 0u;
        } else {
            half = (tile & 1u) ? 4u : 0u;
            tile = (tile & 0xFEu) + (row >> 3);
            row &= 7u;
        }
        const uint8_t *p = draw_chr_1k(sys, job, half + (tile >> 6)) + ((tile & 63u) << 4) + row;
        uint32_t p0 = p[0], p1 = p[8];
        if ((p0 | p1) == 0u) continue;

        uint32_t pal    = 0x10u | ((attr & 3u) << 2);
        uint32_t behind = (attr & 0x20u) ? 3u : 0u;
        bool     hflip  = (attr & 0x40u) != 0u;
        for (uint32_t n = 0; n < 8u && x < 256u; n++, x++) {
            uint32_t b = hflip ? n : 7u - n;
            uint32_t c = ((p0 >> b) & 1u) | (((p1 >> b) & 1u) << 1);
            if (c == 0u) continue;
            if (x < 8u && !(job->mask & 0x04u)) continue;
            uint32_t bg = px[x];
            if (i == 0u && (bg & 3u) != 0u && x < 255u) flags |= JES_LINE_SPR0_HIT;
            if (bg & 0x40u) continue; /* the first sprite in the list wins, even if it is behind the background */
            px[x] = (uint8_t)(bg | 0x40u);
            if (!(bg & behind)) draw_put(out, x, &lut, pal | c, wide);
        }
    }
    return flags;
}

/* ---------------------------------------------------------------------------------------------------------------------
 * JES JPU, 512 colours. Pixel byte: bits 0-3 = colour (0 = see-through, then the whole byte is 0), bits 4-6 = palette,
 * bit 7 = above the sprites. 0x10 = a sprite already has this pixel.
 * ------------------------------------------------------------------------------------------------------------------ */
#define DRAW_JPU_TAKEN 0x10u

JES_DRAW_INLINE void draw_jpu_layer(const jes_system_t *sys, uint32_t map_base, uint32_t scroll_x, uint32_t scroll_y,
                                    uint32_t y, uint8_t *px, bool on_top) {
    uint32_t wy = (scroll_y + y) & 0x01FFu;
    const uint8_t *map = sys->jpu_vram + map_base + (wy >> 3) * 128u;
    uint32_t fine_y = (wy & 7u) * 4u;
    uint32_t col    = (scroll_x & 0x01FFu) >> 3;
    px -= scroll_x & 7u;

    for (uint32_t n = 0; n < 33u; n++, col = (col + 1u) & 63u, px += 8) {
        uint32_t entry = map[col * 2u] | ((uint32_t)map[col * 2u + 1u] << 8);
        uint32_t row   = draw_load32(sys->jpu_vram + (entry & 0x03FFu) * 32u + ((entry & 0x8000u) ? 28u - fine_y : fine_y));
        if (row == 0u) {
            if (!on_top) { draw_store32(px, 0u); draw_store32(px + 4, 0u); }
            continue;
        }
        uint32_t a, b;
        if (entry & 0x4000u) { /* mirrored */
            a = (row >> 24) | (row & 0x00FF0000u);
            b = ((row >> 8) & 0xFFu) | ((row & 0xFFu) << 16);
            a = (a & 0x000F000Fu) | ((a & 0x00F000F0u) << 4);
            b = (b & 0x000F000Fu) | ((b & 0x00F000F0u) << 4);
        } else {
            a = (row & 0xFFu) | ((row & 0xFF00u) << 8);
            b = ((row >> 16) & 0xFFu) | ((row >> 8) & 0x00FF0000u);
            a = ((a >> 4) & 0x000F000Fu) | ((a & 0x000F000Fu) << 8);
            b = ((b >> 4) & 0x000F000Fu) | ((b & 0x000F000Fu) << 8);
        }
        uint32_t attr = (((entry >> 6) & 0x70u) | ((entry >> 6) & 0x80u)) * 0x01010101u;
        uint32_t ma = draw_opaque_mask(a), mb = draw_opaque_mask(b);
        a = (a | attr) & ma;
        b = (b | attr) & mb;
        if (on_top) {
            a |= draw_load32(px) & ~ma;
            b |= draw_load32(px + 4) & ~mb;
        }
        draw_store32(px, a);
        draw_store32(px + 4, b);
    }
}

/* Eight sprite pixels. `row` holds them from the top nibble down. */
JES_DRAW_INLINE void draw_jpu_sprite_8(uint32_t row, uint32_t x, uint32_t behind, const void *pal_lut, uint8_t *px,
                                       void *out, bool wide) {
    if (x >= 256u) return;
    if (x > 248u) row &= ~(0xFFFFFFFFu >> ((256u - x) * 4u));
    for (; row != 0u; row <<= 4, x++) {
        uint32_t c = row >> 28;
        if (c == 0u) continue;
        uint32_t bg = px[x];
        if (bg == DRAW_JPU_TAKEN) continue;
        px[x] = DRAW_JPU_TAKEN;
        if (!(bg & behind)) draw_put(out, x, pal_lut, c, wide);
    }
}

JES_DRAW_INLINE uint32_t draw_jpu(const jes_system_t *sys, const jes_line_job_t *job, void *out, bool wide) {
    uint32_t line[70];
    uint8_t *px  = (uint8_t *)line + 8;
    uint32_t y   = job->y;
    uint32_t wide_lut[256];
    const void *lut = job->jpu_565;
    if (wide) {
        for (uint32_t i = 0; i < 256u; i++) wide_lut[i] = jes_rgb333_to_argb(sys->jpu_pal[i]);
        lut = wide_lut;
    }

    if (job->ctrl & JES_JPU_BITMAP_MODE) {
        draw_colours(out, sys->jpu_vram + y * 256u, lut, 8u, wide);
        memset(line, 0, sizeof(line));
    } else {
        bool bg1 = (job->ctrl & JES_JPU_BG1_EN) != 0u;
        if (bg1) draw_jpu_layer(sys, 0xA000u, job->scroll[2], job->scroll[3], y, px, false);
        if (job->ctrl & JES_JPU_BG0_EN) {
            if (bg1) draw_jpu_layer(sys, 0x8000u, job->scroll[0], job->scroll[1], y, px, true);
            else     draw_jpu_layer(sys, 0x8000u, job->scroll[0], job->scroll[1], y, px, false);
        } else if (!bg1) {
            memset(line, 0, sizeof(line));
        }
        draw_colours(out, px, lut, 7u, wide);
    }
    if (!(job->ctrl & JES_JPU_SPR_EN)) return 0u;

    uint32_t bank  = (job->ctrl & JES_JPU_SPR_BANK_HI) ? 512u : 0u;
    uint32_t count = 0u;
    for (const uint8_t *s = sys->jpu_oam, *end = s + 512; s != end; s += 4) {
        uint32_t row = y - s[0];
        if (row >= 16u) continue;
        uint32_t attr = s[2];
        uint32_t size = (attr & 0x10u) ? 16u : 8u;
        if (row >= size) continue;
        if (count++ >= 32u) break;

        if (attr & 0x80u) row = size - 1u - row;
        uint32_t tile   = (bank | ((attr & 0x08u) << 5) | s[1]) + ((row & 8u) << 1);
        uint32_t flip   = attr & 0x40u;
        uint32_t behind = (attr & 0x20u) ? 0xFFu : 0x80u;
        uint32_t pal    = 0x80u + (attr & 7u) * 16u;
        const void *pal_lut = wide ? (const void *)((const uint32_t *)lut + pal) : (const void *)((const uint16_t *)lut + pal);
        for (uint32_t half = 0; half < size; half += 8u) {
            uint32_t t = (tile + (((half != 0u) != (flip != 0u && size == 16u)) ? 1u : 0u)) & 0x07FFu;
            uint32_t w = draw_load32(sys->jpu_vram + t * 32u + (row & 7u) * 4u);
            if (flip) w = ((w >> 4) & 0x0F0F0F0Fu) | ((w & 0x0F0F0F0Fu) << 4);
            else      w = __builtin_bswap32(w);
            draw_jpu_sprite_8(w, s[3] + half, behind, pal_lut, px, out, wide);
        }
    }
    return 0u;
}

/* ---------------------------------------------------------------------------------------------------------------------
 * Master System VDP, mode 4. Pixel byte: bits 0-3 = colour, bit 4 = second palette, bit 6 = a sprite already has this
 * pixel, bit 7 = above the sprites (unless the colour is 0).
 * ------------------------------------------------------------------------------------------------------------------ */
JES_DRAW_INLINE void draw_sms_tiles(const jes_system_t *sys, uint32_t nt_base, uint32_t sy, uint32_t col, uint32_t n,
                                    uint8_t *px) {
    const uint8_t *map = sys->jpu_vram + ((nt_base + (sy >> 3) * 64u) & 0x3FFFu);
    uint32_t fine_y = (sy & 7u) * 4u;
    for (; n != 0u; n--, col = (col + 1u) & 31u, px += 8) {
        uint32_t entry = map[col * 2u] | ((uint32_t)map[col * 2u + 1u] << 8);
        uint32_t row   = draw_load32(sys->jpu_vram + (entry & 0x01FFu) * 32u + ((entry & 0x0400u) ? 28u - fine_y : fine_y));
        uint32_t a = 0u, b = 0u;
        if (row != 0u) {
            const uint32_t *hi = k_px4;
            uint32_t r = row;
            if (entry & 0x0200u) { /* mirrored: swap the halves of every byte and use the other table */
                hi = k_px4_mirror;
                r  = ((r >> 4) & 0x0F0F0F0Fu) | ((r & 0x0F0F0F0Fu) << 4);
            }
            a = hi[(r >> 4) & 15u] | (hi[(r >> 12) & 15u] << 1) | (hi[(r >> 20) & 15u] << 2) | (hi[r >> 28] << 3);
            b = hi[r & 15u] | (hi[(r >> 8) & 15u] << 1) | (hi[(r >> 16) & 15u] << 2) | (hi[(r >> 24) & 15u] << 3);
        }
        uint32_t attr = (((entry >> 7) & 0x10u) | ((entry >> 5) & 0x80u)) * 0x01010101u;
        draw_store32(px, a | attr);
        draw_store32(px + 4, b | attr);
    }
}

JES_DRAW_INLINE uint32_t draw_sms(const jes_system_t *sys, const jes_line_job_t *job, void *out, bool wide) {
    draw_lut_t lut;
    for (uint32_t i = 0; i < 32u; i++) {
        uint32_t c = sms_rgb222_to_argb(job->pal[i]);
        if (wide) lut.c32[i] = c;
        else      lut.c16[i] = draw_argb_to_565(c);
    }
    uint32_t r0 = job->reg[0], r1 = job->reg[1];
    uint32_t backdrop = 16u + (job->reg[7] & 0x0Fu);
    if (job->y < 24u || job->y >= 216u || !(r1 & 0x40u)) {
        draw_fill(out, &lut, backdrop, wide);
        return 0u;
    }

    uint32_t line[70];
    uint8_t *px     = (uint8_t *)line + 8;
    uint32_t y      = job->y - 24u;
    uint32_t nt     = (job->reg[2] & 0x0Eu) << 10;
    uint32_t left   = ((r0 & 0x40u) && y < 16u) ? 0u : (0u - job->reg[8]) & 0xFFu; /* map column of the first pixel */
    uint32_t sy     = y + job->vscroll;
    if (sy >= 224u) sy -= 224u;
    draw_sms_tiles(sys, nt, sy, left >> 3, 33u, px - (left & 7u));
    if (r0 & 0x80u) { /* the right 64 pixels do not scroll up and down */
        uint32_t x0 = 192u - ((left + 192u) & 7u);
        uint32_t keep0 = draw_load32(px + 184), keep1 = draw_load32(px + 188);
        draw_sms_tiles(sys, nt, y, ((left + 192u) & 0xFFu) >> 3, 9u, px + x0);
        draw_store32(px + 184, keep0);
        draw_store32(px + 188, keep1);
    }
    draw_colours(out, px, &lut, 5u, wide);

    uint32_t flags = 0u;
    const uint8_t *sat = sys->jpu_vram + ((job->reg[5] & 0x7Eu) << 7);
    uint32_t pat_hi = (job->reg[6] & 0x04u) ? 256u : 0u;
    uint32_t zoom   = r1 & 1u;
    uint32_t tall   = (r1 & 2u) ? 1u : 0u;
    uint32_t h      = (8u << tall) << zoom;
    uint32_t count  = 0u;
    for (uint32_t i = 0; i < 64u; i++) {
        uint32_t raw_y = sat[i];
        if (raw_y == 0xD0u) break;
        uint32_t row = (y - 1u - raw_y) & 0xFFu; /* start lines above 0xD0 are above the picture */
        if (row >= h) continue;
        if (count++ >= 8u) {
            flags |= JES_LINE_SPR_OVERFLOW;
            break;
        }
        int32_t  x   = (int32_t)sat[128u + i * 2u] - ((r0 & 0x08u) ? 8 : 0);
        uint32_t pat = sat[129u + i * 2u];
        if (tall) pat &= 0xFEu;
        row >>= zoom;
        uint32_t w = draw_load32(sys->jpu_vram + (((pat | pat_hi) + (row >> 3)) & 0x01FFu) * 32u + (row & 7u) * 4u);
        if (w == 0u) continue;
        for (uint32_t n = 0; n < (8u << zoom); n++, x++) {
            uint32_t p = (w >> (7u - (n >> zoom))) & 0x01010101u;
            if (p == 0u) continue;
            if ((uint32_t)x >= 256u) continue;
            uint32_t c  = (p | (p >> 7) | (p >> 14) | (p >> 21)) & 15u;
            uint32_t bg = px[x];
            if (bg & 0x40u) {
                flags |= JES_LINE_SPR_COLLISION;
                continue;
            }
            px[x] = (uint8_t)(bg | 0x40u);
            if (!((bg & 0x80u) && (bg & 0x0Fu))) draw_put(out, (uint32_t)x, &lut, 16u + c, wide);
        }
    }
    if (r0 & 0x20u) {
        for (uint32_t x = 0; x < 8u; x++) draw_put(out, x, &lut, backdrop, wide);
    }
    return flags;
}

#endif /* JES_DRAW_H */
