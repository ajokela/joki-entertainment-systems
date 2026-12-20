; =============================================================================
; JES-01 MIT-Licensed TI-85 Hardware Self-Test & Grapher Demo CRT0 (Z80)
; Memory Map:
;   $0000-$3FFF : Fixed ROM Page 0 (Code + Font)
;   $4000-$7FFF : Switchable ROM Pages 0..7 via Port $05 (Page 3 = Sine LUT)
;   $8000-$FBFF : 31 KB Work RAM (Status @ $8000, BSS @ $8100, Stack @ $FBFF)
;   $FC00-$FFFF : 1 KB 128x64 Monochrome LCD Framebuffer (Port $00 = $3C)
; =============================================================================

	.module crt0_ti85
	.globl	_main
	.globl	_ti85_ticks
	.globl	l__INITIALIZER
	.globl	s__INITIALIZED
	.globl	s__INITIALIZER
	.globl	l__DATA
	.globl	s__DATA

	.area	_HEADER (ABS)
	.org	0x0000
	di
	ld	sp, #0xFBFE
	jp	_ti85_crt_init

	.org	0x0038
	jp	_ti85_isr

	.org	0x0066
	retn

	.org	0x0080
_ti85_crt_init:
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
_halt_loop:
	halt
	jr	_halt_loop

; 240 Hz IM 1 Timer / [ON] Interrupt Service Routine
_ti85_isr:
	push	af
	push	hl
	in	a, (0x03)		; Acknowledge & clear timer/ON IRQ status
	ld	hl, (_ti85_ticks)
	inc	hl
	ld	(_ti85_ticks), hl
	pop	hl
	pop	af
	ei
	reti

; void ti85_out(uint8_t port, uint8_t val)  [__sdcccall(1): A=port, L=val]
_ti85_out::
	ld	c, a
	out	(c), l
	ret

; uint8_t ti85_in(uint8_t port)  [__sdcccall(1): A=port -> returns A]
_ti85_in::
	ld	c, a
	in	a, (c)
	ret

; void ti85_halt(void)
_ti85_halt::
	halt
	ret

	.area	_HOME
	.area	_CODE
	.area	_INITIALIZER
	.area	_GSINIT
gsinit:
	.area	_GSFINAL
	ret

	.area	_DATA
_ti85_ticks::
	.ds	2

	.area	_INITIALIZED
	.area	_BSEG
	.area	_BSS
	.area	_HEAP
