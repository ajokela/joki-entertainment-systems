; =============================================================================
; JES-01 CP/M 2.2 Cold Boot Loader (Track 0, Sectors 0..3 -> RAM $0000)
; Loads resident JES-CP/M 2.2 OS from Disk Sectors 4..67 (8 KB) into $D400,
; then jumps to _cpm_cold_boot at $D400.
; Virtual FDC Ports (JES_CPU_MODE_Z80_SBC):
;   $10/$11 = Sector # (16-bit LE)
;   $12/$13 = Z80 RAM DMA Addr (16-bit LE)
;   $14     = Command (1 = Read 128 B sector Disk -> RAM)
; =============================================================================

	.module cpm_boot
	.area	_HEADER (ABS)
	.org	0x0000

	di
	ld	sp, #0xFFF0

	ld	bc, #4		; Starting disk sector = 4
	ld	hl, #0xD400	; Destination RAM = $D400
	ld	d, #64		; 64 sectors x 128 B = 8,192 bytes ($D400..$F3FF)

_boot_loop:
	ld	a, c
	out	(0x10), a	; FDC_SEC_LO
	ld	a, b
	out	(0x11), a	; FDC_SEC_HI
	ld	a, l
	out	(0x12), a	; FDC_DMA_LO
	ld	a, h
	out	(0x13), a	; FDC_DMA_HI
	ld	a, #1		; CMD = Read Sector
	out	(0x14), a

	inc	bc
	push	de
	ld	de, #128
	add	hl, de
	pop	de
	dec	d
	jr	nz, _boot_loop

	jp	0xD400		; Enter resident JES-CP/M 2.2 Cold Boot
