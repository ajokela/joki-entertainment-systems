#ifndef JES_CHIPSET_H
#define JES_CHIPSET_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define JES_SCREEN_W      256
#define JES_SCREEN_H      240
#define JES_AUDIO_RATE    48000
#define JES_MAX_ROMS      128
#define JES_MAX_PRG_SIZE  (2 * 1024 * 1024)
#define JES_MAX_CHR_SIZE  (512 * 1024)

/* Gamepad button bitmask ($4108/$4109 PADn_LO / PADn_HI) */
#define JES_BTN_A         (1u << 0)
#define JES_BTN_B         (1u << 1)
#define JES_BTN_SELECT    (1u << 2)
#define JES_BTN_START     (1u << 3)
#define JES_BTN_UP        (1u << 4)
#define JES_BTN_DOWN      (1u << 5)
#define JES_BTN_LEFT      (1u << 6)
#define JES_BTN_RIGHT     (1u << 7)
#define JES_BTN_X         (1u << 8)
#define JES_BTN_Y         (1u << 9)
#define JES_BTN_L1        (1u << 10)
#define JES_BTN_R1        (1u << 11)
#define JES_BTN_L2        (1u << 12)
#define JES_BTN_R2        (1u << 13)
#define JES_BTN_THUMBL    (1u << 14)
#define JES_BTN_CONNECTED (1u << 15)

/* SYS_CTRL ($4101) bits */
#define JES_SYS_TURBO_3M58 (1u << 0)
#define JES_SYS_JPU_EN     (1u << 1)
#define JES_SYS_JAPU_EN    (1u << 2)
#define JES_SYS_WIDE_4_3   (1u << 3)

/* JPU_CTRL ($4110) bits */
#define JES_JPU_BG0_EN      (1u << 0)
#define JES_JPU_BG1_EN      (1u << 1)
#define JES_JPU_SPR_EN      (1u << 2)
#define JES_JPU_SPR_BANK_HI (1u << 3)
#define JES_JPU_BITMAP_MODE (1u << 6)

/* Z80_CTRL ($4134 / Z80 Port $34) bits */
#define JES_Z80_RUN         (1u << 0)
#define JES_Z80_RAMBOOT     (1u << 1)
#define JES_Z80_VBL_INT     (1u << 2)
#define JES_Z80_ACTIVE      (1u << 7)

/* ROM Directory entry flags ($6000 table for Boot Menu BIOS) */
#define JES_DIR_NATIVE      (1u << 0)
#define JES_DIR_HAS_SAV     (1u << 1)
#define JES_DIR_Z80_SOLO    (1u << 2)
#define JES_DIR_DUAL_CPU    (1u << 3)
#define JES_DIR_SMS         (1u << 4)
#define JES_DIR_Z80_SBC     (1u << 5) /* Raw .z80/.sbc RetroShield Z80 Computer ROM */
#define JES_DIR_TI85        (1u << 6) /* Texas Instruments TI-85 128KB Z80 Calculator ROM */
#define JES_DIR_MICRONIX    (1u << 7) /* .mnx: a Micronix disk with the ROMs that start it (jes_micronix.h) */

/* RetroShield Z80 SBC HDMI CRT Terminal Geometry & Keyboard RX FIFO */
#define JES_SBC_TERM_COLS   42u
#define JES_SBC_TERM_ROWS   29u
#define JES_KBD_FIFO_SIZE   128u

#define JES_TERM_THEME_AMBER 0u /* 1985 P3 Amber Phosphor (default) */
#define JES_TERM_THEME_GREEN 1u /* Classic P1 Green Phosphor */
#define JES_TERM_THEME_NAVY  2u /* JES Crisp White-on-Deep-Navy */

/* Active CPU bus arbitration modes */
typedef enum {
    JES_CPU_MODE_6502_SOLO = 0,
    JES_CPU_MODE_Z80_SOLO  = 1,
    JES_CPU_MODE_DUAL_COOP = 2,
    JES_CPU_MODE_SMS       = 3,  /* Sega Master System (Z84C00 @ 3.58MHz + VDP + SN76489) */
    JES_CPU_MODE_Z80_SBC   = 4,  /* RetroShield Z80 Computer (64KB flat ROM/RAM + 8251/6850 + CRT) */
    JES_CPU_MODE_TI85      = 5,  /* Texas Instruments TI-85 (Z84C00 @ 6MHz, 128KB ROM, 32KB RAM, 128x64 LCD) */
    JES_CPU_MODE_MICRONIX  = 6   /* Morrow Decision 1 (Z84C00 @ 4MHz, 1MB RAM in 4KB pages, hard disk, 80x24 terminal) */
} jes_cpu_mode_t;

/* Nametable mirroring modes */
typedef enum {
    JES_MIRROR_HORIZONTAL = 0,
    JES_MIRROR_VERTICAL   = 1,
    JES_MIRROR_SINGLE0    = 2,
    JES_MIRROR_SINGLE1    = 3,
    JES_MIRROR_FOUR       = 4
} jes_mirror_t;

/* 64-byte ROM directory record exposed in $6000-$7FFF WRAM for the 65C02 Boot BIOS */
typedef struct {
    uint8_t flags;       /* bit0: 1=.jes native, 0=.nes; bit1: has .sav */
    uint8_t mapper_id;   /* iNES mapper ID (0 for native .jes) */
    uint8_t prg_banks8k; /* PRG size in 8KB units */
    uint8_t chr_banks8k; /* CHR size in 8KB units */
    char    title[60];   /* Clean null-terminated display name */
} jes_dir_entry_t;

/* NES 2A03 Pulse channel state */
typedef struct {
    uint8_t  regs[4];
    uint16_t timer_period;
    uint16_t timer_val;
    uint8_t  duty_pos;
    uint8_t  length_cnt;
    uint8_t  env_vol;
    uint8_t  env_div;
    bool     env_start;
    uint8_t  sweep_div;
    bool     sweep_reload;
    bool     enabled;
} jes_apu_pulse_t;

/* NES 2A03 Triangle channel state */
typedef struct {
    uint8_t  regs[4];
    uint16_t timer_period;
    uint16_t timer_val;
    uint8_t  seq_pos;
    uint8_t  length_cnt;
    uint8_t  linear_cnt;
    bool     linear_reload;
    bool     enabled;
} jes_apu_tri_t;

/* NES 2A03 Noise channel state */
typedef struct {
    uint8_t  regs[4];
    uint16_t timer_period;
    uint16_t timer_val;
    uint16_t lfsr;
    uint8_t  length_cnt;
    uint8_t  env_vol;
    uint8_t  env_div;
    bool     env_start;
    bool     enabled;
} jes_apu_noise_t;

/* NES 2A03 DMC channel state */
typedef struct {
    uint8_t  regs[4];
    uint16_t timer_period;
    uint16_t timer_val;
    uint16_t sample_addr;
    uint16_t sample_len;
    uint16_t cur_addr;
    uint16_t bytes_left;
    uint8_t  shift_reg;
    uint8_t  bits_left;
    uint8_t  output_level;
    bool     silence;
    bool     enabled;
} jes_apu_dmc_t;

/* JES Native Wavetable / PCM channel state ($4140 + ch*8) */
typedef struct {
    uint8_t  regs[8];
    uint32_t phase_acc;   /* 16.16 fixed-point phase / sample index */
    bool     playing;
} jes_japu_chan_t;

typedef struct jes_system jes_system_t;

/* Host callback when 65C02 Boot BIOS writes $4130 = $02 to launch a selected ROM */
typedef void (*jes_launch_cb_t)(jes_system_t *sys, uint8_t rom_index, void *user_data);

/* Optional host callback invoked whenever RetroShield Z80 SBC writes a UART TX byte */
typedef void (*jes_uart_tx_cb_t)(uint8_t ch, void *user_data);

/*
 * Where each 2 KB of a processor's address space is in memory. An entry holds the block's address minus the bus address it
 * starts at, so *(entry + bus address) is the byte. jes_system.map_none means that jes_bus_read() and friends have to look:
 * registers, mappers, and blocks that are not one piece. Reading through it is harmless, so the bus loops can read first
 * and check later.
 */
typedef struct {
    uintptr_t rd[32];
    uintptr_t wr[32];
} jes_memory_map_t;

struct jes_system {
    /* For the bus loops of the console. First in the struct, so the code reaches them with one short instruction. */
    jes_memory_map_t map_65c02;
    jes_memory_map_t map_z80;
    uintptr_t        map_none;

    /* Lines that another core may still be drawing. The chipset calls finish_lines() before it changes tiles, maps or
     * sprites, and before it gives out sprite flags, so the picture is the same as if every line was drawn at once.
     * Always 0 in the simulator, which does draw them at once. */
    uint32_t lines_open;
    void   (*finish_lines)(struct jes_system *sys);

    /* Operating Mode & Unlock State */
    bool     native_unlocked;
    uint8_t  unlock_stage;
    uint8_t  sys_ctrl;
    uint8_t  irq_status;
    uint8_t  irq_enable;

    /* CPU Interrupt Lines (driven onto physical W65C02S /NMI and /IRQ pins) */
    bool     nmi_pending;
    uint8_t  nmi_delay;           /* 2-instruction 2C02->2A03 /NMI edge sync pipeline */
    bool     irq_line_low;
    uint16_t dma_stall_cycles;

    /* Memory Subsystems */
    uint8_t  low_ram[8192];       /* 65C02 $0000-$1FFF (2KB mirrored in NES, 8KB linear in JES) */
    uint8_t  z80_ram[8192];       /* Z80 $C000-$DFFF dedicated 8KB local fast RAM */
    uint8_t  wram[65536];         /* 8 x 8KB Shared Dual-CPU WRAM (65C02 $6000 / Z80 $E000) */
    uint8_t *prg_rom;             /* Backing store for PRG-ROM (up to 2MB) */
    uint32_t prg_rom_size;
    uint8_t *chr_mem;             /* Backing store for NES CHR-ROM/CHR-RAM */
    uint32_t chr_mem_size;
    bool     chr_is_ram;

    /* JES Native 9-Bit JPU Video Memory */
    uint8_t  jpu_vram[65536];     /* 64KB dedicated JPU 4bpp tiles + BG0/BG1 tilemaps */
    uint16_t jpu_pal[256];        /* 256 x 16-bit $0RGB 9-bit palette words */
    uint16_t jpu_pal_565[256];    /* The same colours as RGB565, updated with every write */
    uint32_t jpu_pal_writes;      /* Counts them, so the drawing side sees when its copy is old */
    uint8_t  jpu_oam[512];        /* 128 sprites (first 256B shared with NES OAM) */

    /* NES 2C02 Video Memory & Loopy Latches */
    uint8_t      nes_ciram[4096]; /* 4KB Nametable VRAM */
    uint8_t      nes_pal[32];     /* $3F00-$3F1F NES 6-bit color indices */
    jes_mirror_t mirror_mode;
    uint8_t      ppu_ctrl;        /* $2000 */
    uint8_t      ppu_mask;        /* $2001 */
    uint8_t      ppu_status;      /* $2002 */
    uint8_t      oam_addr;        /* $2003 */
    uint16_t     ppu_v;           /* Current VRAM address (15-bit) */
    uint16_t     ppu_t;           /* Temporary VRAM address (15-bit) */
    uint8_t      ppu_x;           /* Fine X scroll (3-bit) */
    bool         ppu_w;           /* Write toggle latch */
    uint8_t      ppu_read_buf;    /* $2007 delayed read buffer */

    /* JPU Native Registers */
    uint16_t jpu_vaddr;
    uint8_t  jpu_paddr;
    bool     jpu_pbyte_hi;
    uint8_t  jpu_pload_lo;
    uint8_t  jpu_ctrl;
    uint16_t jpu_scanline;
    uint8_t  jpu_irq_line;
    uint16_t bg0_scroll_x, bg0_scroll_y;
    uint16_t bg1_scroll_x, bg1_scroll_y;
    uint16_t dma_src, dma_dst, dma_len;

    /* JES Native, Dual-CPU & iNES Mapper State */
    jes_cpu_mode_t cpu_mode;
    bool     is_jes_rom;
    uint8_t  z80_ctrl;            /* $4134 / Z80 Port $34 */
    uint8_t  z80_bank;            /* $4135 / Z80 Port $35: 8KB PRG bank at Z80 $0000-$1FFF */
    uint8_t  z80_wt_idx;          /* Z80 Port $88/$89 wavetable stream index */
    bool     z80_bus_active;      /* true while Z84C00 owns the shared bus */
    bool     z80_int_pending;     /* Z80 maskable ~INT pending ($0038 / IM 2) */
    bool     z80_nmi_pending;     /* Z80 non-maskable ~NMI pending ($0066) */
    bool     z80_reset_req;       /* Z80 ~RESET pulse requested */
    uint8_t  mailbox[8];          /* $4138-$413F / Z80 Ports $38-$3F Dual-CPU IPC mailbox */
    uint8_t  mapper_id;
    uint8_t  bank_wram;
    uint8_t  bank_prg[4];         /* 4 x 8KB PRG windows ($8000, $A000, $C000, $E000) */
    uint16_t bank_chr_1k[8];      /* 8 x 1KB NES CHR windows ($0000-$1FFF) */

    /* MMC1 State */
    uint8_t  mmc1_shift;
    uint8_t  mmc1_count;
    uint8_t  mmc1_ctrl;
    uint8_t  mmc1_chr0;
    uint8_t  mmc1_chr1;
    uint8_t  mmc1_prg;

    /* MMC3 State */
    uint8_t  mmc3_bank_sel;
    uint8_t  mmc3_regs[8];
    uint8_t  mmc3_irq_latch;
    uint8_t  mmc3_irq_cnt;
    bool     mmc3_irq_reload;
    bool     mmc3_irq_en;
    bool     mmc3_irq_pending;

    /* Controllers (4 Bluetooth Gamepads) */
    uint16_t pad_buttons[4];
    uint16_t pad_shift[4];
    bool     pad_strobe;

    /* BIOS Launcher Mailbox ($4130-$4132) */
    uint8_t         bios_arg;
    uint8_t         bios_rom_count;
    jes_dir_entry_t rom_dir[JES_MAX_ROMS];
    jes_launch_cb_t launch_cb;
    void           *launch_user_data;

    /* Audio: NES 2A03 + JES 6-Channel Stereo Wavetable/PCM */
    jes_apu_pulse_t pulse[2];
    jes_apu_tri_t   tri;
    jes_apu_noise_t noise;
    jes_apu_dmc_t   dmc;
    uint8_t         apu_frame_mode;
    bool            apu_frame_irq_inhibit;
    bool            apu_frame_irq;
    uint32_t        apu_cycle_acc;

    /* JES Native Wavetable / PCM & TI SN76489 PSG (SMS Audio) */
    jes_japu_chan_t japu_ch[6];
    int8_t          japu_wavetables[4][32]; /* $4180-$41FE (last byte $41FF is unlock) */

    /* Sega Master System (315-5124 VDP + Sega Mapper + SN76489 PSG) */
    /* Note: 16KB SMS VRAM aliases jpu_vram[0..16383] & 8KB SMS RAM aliases z80_ram[0..8191]! */
    uint8_t  sms_cram[32];        /* 32 x 6-bit 00BBGGRR CRAM palette (16 BG + 16 SPR) */
    uint8_t  sms_vdp_reg[16];     /* VDP Registers R0..R10 */
    uint16_t sms_vdp_addr;        /* 14-bit VRAM/CRAM address pointer */
    uint8_t  sms_vdp_code;        /* Command code bits [7:6] */
    uint8_t  sms_vdp_latch_lo;    /* First byte of 2-byte $BF control write */
    bool     sms_vdp_latch;       /* Control write toggle */
    uint8_t  sms_vdp_read_buf;    /* Delayed VRAM read buffer ($BE) */
    uint8_t  sms_vdp_status;      /* [7] Frame IRQ, [6] Overflow, [5] Collision */
    uint8_t  sms_vscroll_latch;   /* R9 vertical scroll latched at start of frame */
    uint8_t  sms_line_cnt;        /* R10 scanline IRQ down-counter */
    bool     sms_line_irq;        /* Line IRQ pending flag */
    uint8_t  sms_slot[3];         /* Sega Mapper 16KB ROM banks ($0000, $4000, $8000) */
    uint8_t  sms_ram_ctrl;        /* $FFFC cart SRAM enable/bank control */
    uint8_t  sms_io_ctrl;         /* $3F nationalization / TH pin direction & level */
    bool     sms_prev_pause;      /* Rising-edge detector for SMS Pause -> Z80 /NMI */

    /* TI SN76489 PSG (3 Square Tone + 1 LFSR Noise) */
    uint16_t psg_tone[4];         /* 10-bit period registers (ch 3 = noise ctrl) */
    uint16_t psg_cnt[4];          /* Down-counters */
    uint8_t  psg_vol[4];          /* 4-bit attenuation (0=max, 15=silent) */
    int8_t   psg_out[4];          /* Current square/noise polarity (-1/+1) */
    uint16_t psg_lfsr;            /* 16-bit SMS noise LFSR (taps 0 & 3) */
    uint8_t  psg_latched_ch;      /* 0..3 */
    bool     psg_latched_vol;     /* true=volume, false=tone/noise */

    /* Master Audio Output DC-Blocker & Warm Anti-Aliasing Filter State */
    int32_t  aud_hp_x_l, aud_hp_y_l;
    int32_t  aud_hp_x_r, aud_hp_y_r;
    int32_t  aud_lp_l,   aud_lp_r;

    /* Bluetooth/USB Keyboard RX FIFO & RetroShield Z80 SBC Terminal/UART State */
    /* Note: 42x29 CRT screen buffer (1218 B) aliases jpu_vram[0..1217] (zero extra SRAM!) */
    uint8_t  kbd_rx_buf[JES_KBD_FIFO_SIZE];
    uint8_t  kbd_rx_head;
    uint8_t  kbd_rx_tail;
    uint8_t  kbd_mods;
    bool     kbd_connected;

    uint32_t sbc_rom_end;         /* Write-protected ROM ceiling ($0000..sbc_rom_end-1); 0=RAM */
    uint8_t  sbc_8251_cmd;        /* Intel 8251 USART mode/command latch (Port $01) */
    uint8_t  sbc_6850_ctrl;       /* Motorola MC6850 ACIA control latch (Port $80) */
    uint16_t sbc_fdc_sec;         /* Virtual CP/M 128-byte sector index (Ports $10/$11) */
    uint16_t sbc_fdc_dma;         /* Virtual CP/M Z80 RAM DMA address (Ports $12/$13) */
    uint8_t  sbc_fdc_stat;        /* Virtual CP/M FDC status (Port $14: 0=OK, 1=ERR) */
    uint8_t  sbc_int_cooldown;    /* Scanline pacing for multi-byte paste into IM 1 ISR */
    uint8_t  sbc_term_col;        /* 0..JES_SBC_TERM_COLS-1 */
    uint8_t  sbc_term_row;        /* 0..JES_SBC_TERM_ROWS-1 */
    uint8_t  sbc_term_theme;      /* JES_TERM_THEME_AMBER / GREEN / NAVY, for the 80-column terminal too */
    uint8_t  sbc_ansi_state;      /* 0=normal, 1=ESC, 2=CSI */
    uint8_t  sbc_ansi_param;      /* Numeric CSI parameter accumulator */
    uint16_t sbc_bel_samples;     /* Remaining 48 kHz samples for 880 Hz terminal BEL beep */
    uint32_t psg_frac, apu_frac;  /* Sound clock ticks left over from the last sample */

    uint32_t sbc_frame_cnt;       /* Blinking block cursor timer */
    jes_uart_tx_cb_t uart_tx_cb;
    void            *uart_tx_user_data;

    /* Texas Instruments TI-85 ASIC State (Ports $00-$07, 128KB Banked ROM, 32KB RAM in wram[0..32767]) */
    uint8_t  ti85_lcd_base;       /* Port $00: LCD VRAM base = $C000 + (val & 0x3F) * $100 */
    uint8_t  ti85_kbd_mask;       /* Port $01: 7-bit active-low keypad scan row mask */
    uint8_t  ti85_contrast;       /* Port $02: 0..31 LCD contrast level */
    uint8_t  ti85_on_irq_mask;    /* Port $03 bit 0: [ON] key interrupt enable */
    uint8_t  ti85_lcd_mask;       /* Port $03 bit 1: LCD status/interrupt mask bit */
    uint8_t  ti85_timer_mask;     /* Internal 240 Hz timer IRQ enable gate */
    bool     ti85_lcd_on;         /* Port $03 bit 3: 1 = LCD powered ON, 0 = LCD OFF */
    bool     ti85_on_irq_stat;    /* Port $03 read bit 0: latched [ON] IRQ flag */
    bool     ti85_timer_irq_stat; /* Port $03 read bit 2: latched timer IRQ flag */
    uint8_t  ti85_port4;          /* Port $04: LCD width (bits 4:3) & IRQ speed (bits 2:1) */
    uint8_t  ti85_rom_page;       /* Port $05: 16 KB ROM page (0..7) at $4000-$7FFF */
    uint8_t  ti85_power_mode;     /* Port $06: power mode register */
    uint8_t  ti85_link_pcr;       /* Port $07: link port PCR ($C0 idle) */
    uint8_t  ti85_keys[8];        /* 8 return-bit columns (BIT0..BIT7) x 7 scan rows (1 = pressed) */
    bool     ti85_on_pressed;     /* Live [ON] key state (Port $03 bit 3 is active-low) */
    bool     ti85_on_prev;        /* Previous timer tick [ON] state for rising-edge IRQ */

    /* Micronix. Both are 0 until jes_attach_micronix(). */
    struct jes_micronix *mnx;
    struct jes_term80   *term80;
};

/*
 * One picture line. jes_line_prepare() copies the registers and colours that the line needs, so it can be drawn later or
 * on another core. Tiles, maps and sprites are read live while drawing.
 */
enum { JES_LINE_NES = 0, JES_LINE_JPU, JES_LINE_SMS, JES_LINE_TERMINAL, JES_LINE_TI85, JES_LINE_BLANK };
#define JES_LINE_SPR0_HIT      0x40u /* NES: as in $2002 */
#define JES_LINE_SPR_OVERFLOW  0x20u /* NES: as in $2002. Master System: more than 8 sprites */
#define JES_LINE_SPR_COLLISION 0x80u /* Master System */

typedef struct {
    uint16_t y;
    uint8_t  kind;
    uint8_t  ctrl;             /* NES $2000 or JPU $4110 */
    uint8_t  mask;             /* NES $2001 */
    uint8_t  fine_x;
    uint8_t  mirror;           /* NES name table arrangement */
    uint16_t v;                /* NES scroll and name table address */
    uint8_t  vscroll;          /* Master System */
    uint16_t scroll[4];        /* JPU: BG0 x, y, BG1 x, y */
    const uint16_t *jpu_565;   /* JPU colours */
    uint16_t chr_1k[8];        /* NES CHR banks */
    uint8_t  reg[16];          /* Master System VDP registers */
    uint8_t  pal[32];          /* NES or Master System colours */
} jes_line_job_t;

/* Lifecycle & ROM Loading */
void jes_init(jes_system_t *sys, uint8_t *prg_arena, uint8_t *chr_arena);
void jes_reset(jes_system_t *sys, bool cold_boot);
bool jes_load_rom_image(jes_system_t *sys, const uint8_t *data, size_t size);
bool jes_load_sms_rom(jes_system_t *sys, const uint8_t *data, size_t size);
void jes_sms_set_mapper(jes_system_t *sys, uint8_t mapper_id); /* 0 = Sega ($FFFC-$FFFF), 1 = Codemasters ($0000/$4000/$8000) */
bool jes_load_z80_sbc_rom(jes_system_t *sys, const uint8_t *data, size_t size);
bool jes_load_ti85_rom(jes_system_t *sys, const uint8_t *data, size_t size);
void jes_load_bios(jes_system_t *sys, const uint8_t *bios_32k, size_t size);

/* Micronix needs memory that the other modes do not have: the machine, its terminal, JES_MNX_MEM_SIZE bytes of RAM (can be
 * PSRAM), and somebody who reads and writes the disk in blocks of 512 bytes. `header` is the first 8 KB of the .mnx file.
 * The picture comes from jes_term80_draw(), not from the lines below. */
void jes_attach_micronix(jes_system_t *sys, struct jes_micronix *mnx, struct jes_term80 *term, uint8_t *ram,
                         bool (*disk)(void *user, bool write, uint32_t sector, uint8_t *buf));
bool jes_load_micronix(jes_system_t *sys, const uint8_t *header, size_t size, uint64_t file_size);
void jes_populate_rom_dir_wram(jes_system_t *sys, uint8_t page64);

/* TI-85 7x8 Matrix Keypad & [ON] Key Control */
void jes_ti85_set_key(jes_system_t *sys, uint8_t bit_col, uint8_t group_row, bool pressed);
void jes_ti85_set_on(jes_system_t *sys, bool pressed);
void jes_ti85_clear_keys(jes_system_t *sys);

/* Keyboard RX FIFO & RetroShield Z80 SBC Terminal Helpers */
bool    jes_keyboard_push_ascii(jes_system_t *sys, uint8_t ch);
bool    jes_keyboard_has_room(const jes_system_t *sys);
uint8_t jes_keyboard_avail(const jes_system_t *sys);
uint8_t jes_keyboard_pop_ascii(jes_system_t *sys);
void    jes_sbc_term_clear(jes_system_t *sys);
void    jes_sbc_term_cycle_theme(jes_system_t *sys);

/* 6502 Bus Interface (called by Core 0 PIO/SIO loop on RP2350B, or software 65C02 in sim) */
uint8_t jes_bus_read(jes_system_t *sys, uint16_t addr, bool is_opcode_fetch);
void    jes_bus_write(jes_system_t *sys, uint16_t addr, uint8_t val);

/* Z80 Shared-Bus Memory & ~IORQ Port Interface */
uint8_t jes_z80_mem_read(jes_system_t *sys, uint16_t addr);
uint8_t jes_z80_mem_fetch(jes_system_t *sys, uint16_t addr); /* The same for the first byte of an instruction (~M1 is low) */
void    jes_z80_mem_write(jes_system_t *sys, uint16_t addr, uint8_t val);
uint8_t jes_z80_io_read(jes_system_t *sys, uint16_t port);
void    jes_z80_io_write(jes_system_t *sys, uint16_t port, uint8_t val);

/* Bring the memory maps up to date. Call them before a processor runs and after a write that can move a bank. */
void jes_map_65c02(jes_system_t *sys);
void jes_map_z80(jes_system_t *sys);

/* The same as the four functions above, but one table look-up for ROM and RAM. `*slow` becomes true when a register was
 * read or written, which can change interrupts, banks or the processor mode. */
static inline uint8_t jes_65c02_read(jes_system_t *sys, uint16_t addr, bool is_opcode_fetch, bool *slow) {
    uintptr_t m = sys->map_65c02.rd[addr >> 11];
    if (m == sys->map_none) {
        *slow = true;
        return jes_bus_read(sys, addr, is_opcode_fetch);
    }
    uint8_t val = *(const uint8_t *)(m + addr);
    /* No decimal mode on the NES: SED becomes NOP */
    return (val == 0xF8u && is_opcode_fetch && !sys->native_unlocked) ? 0xEAu : val;
}

static inline void jes_65c02_write(jes_system_t *sys, uint16_t addr, uint8_t val, bool *slow) {
    uintptr_t m = sys->map_65c02.wr[addr >> 11];
    if (m != sys->map_none) {
        *(uint8_t *)(m + addr) = val;
        return;
    }
    *slow = true;
    jes_bus_write(sys, addr, val);
    if (addr >= 0x4020u) jes_map_65c02(sys);
}

static inline uint8_t jes_z80_read(jes_system_t *sys, uint16_t addr) {
    uintptr_t m = sys->map_z80.rd[addr >> 11];
    return (m != sys->map_none) ? *(const uint8_t *)(m + addr) : jes_z80_mem_read(sys, addr);
}

static inline void jes_z80_write(jes_system_t *sys, uint16_t addr, uint8_t val) {
    uintptr_t m = sys->map_z80.wr[addr >> 11];
    if (m != sys->map_none) {
        *(uint8_t *)(m + addr) = val;
        return;
    }
    jes_z80_mem_write(sys, addr, val);
    jes_map_z80(sys);
}

/* Video Scanline Pipeline (called by Core 1 on RP2350B, or SDL2 frame loop in sim) */
void jes_begin_frame(jes_system_t *sys);
void jes_render_scanline(jes_system_t *sys, uint16_t y, uint32_t *argb_out_256); /* prepare + draw + finish */
void jes_line_prepare(jes_system_t *sys, uint16_t y, jes_line_job_t *job);
uint32_t jes_line_draw_565(const jes_system_t *sys, const jes_line_job_t *job, uint16_t *out_256); /* returns JES_LINE_SPR* */
void jes_line_finish(jes_system_t *sys, uint8_t kind, uint32_t flags);           /* sprite flags -> status register */
void jes_end_scanline(jes_system_t *sys, uint16_t y);

/* Audio Pipeline (48 kHz 16-bit Stereo Interleaved L, R) */
void jes_audio_tick_cpu_cycles(jes_system_t *sys, uint32_t cpu_cycles, bool turbo_3m58);
void jes_audio_render_samples(jes_system_t *sys, int16_t *stereo_lr_out, size_t frames, bool turbo_3m58);

/* Color utility: 9-bit $0RGB -> 32-bit ARGB8888 */
static inline uint32_t jes_rgb333_to_argb(uint16_t rgb333) {
    uint32_t r3 = (rgb333 >> 8) & 0x7u;
    uint32_t g3 = (rgb333 >> 4) & 0x7u;
    uint32_t b3 = (rgb333 >> 0) & 0x7u;
    uint32_t r8 = (r3 << 5) | (r3 << 2) | (r3 >> 1);
    uint32_t g8 = (g3 << 5) | (g3 << 2) | (g3 >> 1);
    uint32_t b8 = (b3 << 5) | (b3 << 2) | (b3 >> 1);
    return 0xFF000000u | (r8 << 16) | (g8 << 8) | b8;
}

/* 9-bit $0RGB -> RGB565, the same colour that jes_rgb333_to_argb() gives */
static inline uint16_t jes_rgb333_to_565(uint16_t rgb333) {
    uint32_t r3 = (rgb333 >> 8) & 0x7u;
    uint32_t g3 = (rgb333 >> 4) & 0x7u;
    uint32_t b3 = (rgb333 >> 0) & 0x7u;
    return (uint16_t)((((r3 << 2) | (r3 >> 1)) << 11) | (((g3 << 3) | g3) << 5) | ((b3 << 2) | (b3 >> 1)));
}

#ifdef __cplusplus
}
#endif

#endif /* JES_CHIPSET_H */
