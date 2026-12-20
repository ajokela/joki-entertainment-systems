; =============================================================================
; JES-01 Native Z84C00 (.jez) Startup & VBlank Interrupt Runtime for SDCC
;
; Memory Map (32 KB Linear PRG + 8 KB Z80 Fast RAM):
;   $0000-$7FFF : 32 KB PRG ROM (Banks 0..3)
;   $C000-$C1FF : 512-byte Shadow OAM (128 hardware sprites, DMA'd in VBlank)
;   $C200-$DCFF : C globals, BSS, entity arrays
;   $DD00-$DFF0 : Z80 stack
; =============================================================================

	.module crt0_jez
	.globl	_main
	.globl	_jes_vblank_count
	.globl	_jes_oam_dirty
	.globl	l__INITIALIZER
	.globl	s__INITIALIZED
	.globl	s__INITIALIZER
	.globl	l__DATA
	.globl	s__DATA

	.area	_HEADER (ABS)
	.org	0x0000
	di
	ld	sp, #0xDFF0
	jp	_crt_init

	.org	0x0038
	jp	_vblank_isr

	.org	0x0066
	retn

	.org	0x0080
_crt_init:
	; Clear 512-byte Shadow OAM ($C000-$C1FF) with 0xF8 (off-screen Y)
	ld	hl, #0xC000
	ld	de, #0xC001
	ld	bc, #511
	ld	(hl), #0xF8
	ldir

	; Zero _DATA (BSS)
	ld	bc, #l__DATA
	ld	a, b
	or	c
	jr	z, _skip_bss
	ld	hl, #s__DATA
	ld	(hl), #0
	dec	bc
	ld	a, b
	or	c
	jr	z, _skip_bss
	ld	de, #s__DATA + 1
	ldir
_skip_bss:

	; Copy _INITIALIZER -> _INITIALIZED
	ld	bc, #l__INITIALIZER
	ld	a, b
	or	c
	jr	z, _skip_init
	ld	hl, #s__INITIALIZER
	ld	de, #s__INITIALIZED
	ldir
_skip_init:

	call	gsinit
	im	1
	ei
	call	_main
_halt_forever:
	halt
	jr	_halt_forever

; -----------------------------------------------------------------------------
; 60 Hz VBlank IM 1 ISR ($0038):
;   1. Increment volatile uint8_t jes_vblank_count
;   2. If jes_oam_dirty != 0, DMA 512 bytes from $C000 -> JPU OAM (port $26=1)
; -----------------------------------------------------------------------------
_vblank_isr:
	push	af
	push	hl

	ld	hl, #_jes_vblank_count
	inc	(hl)

	ld	a, (_jes_oam_dirty)
	or	a
	jr	z, _vbl_done
	xor	a
	ld	(_jes_oam_dirty), a
	out	(0x20), a	; DMA_SRC_LO = 0x00
	out	(0x22), a	; DMA_DST_LO = 0x00
	out	(0x23), a	; DMA_DST_HI = 0x00
	out	(0x24), a	; DMA_LEN_LO = 0x00
	ld	a, #0xC0
	out	(0x21), a	; DMA_SRC_HI = 0xC0 ($C000)
	ld	a, #0x02
	out	(0x25), a	; DMA_LEN_HI = 0x02 (512 bytes)
	ld	a, #0x01
	out	(0x26), a	; DMA_CMD = 1 (OAM target)

_vbl_done:
	pop	hl
	pop	af
	ei
	reti

; Ordered linker sections for SDCC Z80 (CODE first so --code-loc 0x0120 anchors everything!)
	.area	_CODE
	.area	_HOME
	.area	_INITIALIZER
	.area	_GSINIT
gsinit:
	.area	_GSFINAL
	ret

	.area	_DATA
_jes_vblank_count:
	.ds	1
_jes_oam_dirty:
	.ds	1

	.area	_INITIALIZED
	.area	_BSEG
	.area	_BSS
	.area	_HEAP
