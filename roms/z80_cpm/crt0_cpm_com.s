; =============================================================================
; JES-01 CP/M 2.2 Transient .COM Runtime (Origin $0100, TPA $0100-$D3FF)
; All console & disk I/O routes strictly through standard CP/M BDOS CALL 0x0005!
; =============================================================================

	.module crt0_cpm_com
	.globl	_main
	.globl	l__INITIALIZER
	.globl	s__INITIALIZED
	.globl	s__INITIALIZER
	.globl	l__DATA
	.globl	s__DATA

	.area	_HEADER (ABS)
	.org	0x0100
_com_entry::
	ld	sp, #0xD3F0

	; Zero _DATA / _BSS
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
	call	_main
_cpm_exit::
	jp	0x0000		; CP/M Warm Boot -> back to A> prompt!

; void sbc_putc(uint8_t c)  [SDCC __sdcccall(1): A = c]
_sbc_putc::
	ld	e, a
	ld	c, #2		; BDOS C_WRITE
	jp	0x0005

; uint8_t sbc_kbhit(void)  [returns non-zero in A if key ready]
_sbc_kbhit::
	ld	c, #11		; BDOS C_STAT
	jp	0x0005

; uint8_t sbc_getc(void)  [blocks via BDOS C_RAWIO(0xFF), returns byte in A without echo]
_sbc_getc::
1$:
	ld	e, #0xFF
	ld	c, #6		; BDOS C_RAWIO (non-blocking raw char, no double echo)
	call	0x0005
	or	a
	jr	z, 1$
	ret

; void sbc_call_addr(uint16_t addr)  [HL = addr]
_sbc_call_addr::
	jp	(hl)

; uint8_t sbc_memtest_56k(void) [Tests free TPA $4800..$D1FF safely under CP/M]
_sbc_memtest_56k::
	ld	hl, #0x4800
	ld	bc, #0x8A00
1$:
	ld	d, (hl)
	ld	(hl), #0x55
	ld	a, (hl)
	cp	#0x55
	jr	nz, _mt_fail
	ld	(hl), #0xAA
	ld	a, (hl)
	cp	#0xAA
	jr	nz, _mt_fail
	ld	(hl), d
	inc	hl
	dec	bc
	ld	a, b
	or	c
	jr	nz, 1$
	xor	a
	ret
_mt_fail:
	ld	(hl), d
	ld	a, #1
	ret

; uint8_t cpm_bdos_open(void *fcb)  [HL = fcb -> DE, returns A]
_cpm_bdos_open::
	ex	de, hl
	ld	c, #15		; BDOS F_OPEN
	jp	0x0005

; uint8_t cpm_bdos_read(void *fcb)  [HL = fcb -> DE, returns A (0=OK, 1=EOF)]
_cpm_bdos_read::
	ex	de, hl
	ld	c, #20		; BDOS F_READ
	jp	0x0005

; void cpm_bdos_setdma(void *dma)  [HL = dma -> DE]
_cpm_bdos_setdma::
	ex	de, hl
	ld	c, #26		; BDOS F_DMAOFF
	jp	0x0005

	.area	_CODE
	.area	_HOME
	.area	_INITIALIZER
	.area	_GSINIT
gsinit:
	.area	_GSFINAL
	ret

	.area	_DATA
	.area	_INITIALIZED
	.area	_BSEG
	.area	_BSS
	.area	_HEAP
