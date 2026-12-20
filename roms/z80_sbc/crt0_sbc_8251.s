; =============================================================================
; JES-01 RetroShield Z80 SBC Runtime — Intel 8251 USART ($00/$01) + IM 1 ISR
; Memory Map (8 KB ROM + 56 KB Flat RAM):
;   $0000-$1FFF : 8 KB Z80 SBC Monitor ROM
;   $2000-$FEFF : 56 KB Flat RAM (_DATA / BSS / user RAM)
;   $FFF0       : Z80 Stack Pointer
; =============================================================================

	.module crt0_sbc_8251
	.globl	_main
	.globl	l__INITIALIZER
	.globl	s__INITIALIZED
	.globl	s__INITIALIZER
	.globl	l__DATA
	.globl	s__DATA

	.area	_HEADER (ABS)
	.org	0x0000
	di
	ld	sp, #0xFFF0
	jp	_sbc_crt_init

	.org	0x0038
	jp	_uart_isr

	.org	0x0066
	retn

	.org	0x0080
_sbc_crt_init:
	; Zero _DATA (BSS + RX FIFO)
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

	; Initialize Intel 8251 USART ($01): Mode 8N1 ($4E) + TX/RX Enable ($37)
	ld	a, #0x4E
	out	(0x01), a
	ld	a, #0x37
	out	(0x01), a

	call	gsinit
	im	1
	ei
	call	_main
_halt_loop:
	halt
	jr	_halt_loop

; IM 1 UART RX Interrupt Service Routine (reads Intel 8251 Data Port $00)
_uart_isr:
	push	af
	push	hl
	push	de
	in	a, (0x00)
	ld	e, a
	ld	a, (_rx_head)
	ld	d, a
	inc	a
	and	#0x3F
	ld	hl, #_rx_tail
	cp	(hl)
	jr	z, _isr_full
	ld	(_rx_head), a
	ld	a, e
	ld	e, d
	ld	d, #0
	ld	hl, #_rx_buf
	add	hl, de
	ld	(hl), a
_isr_full:
	pop	de
	pop	hl
	pop	af
	ei
	reti

; void sbc_putc(uint8_t c)  [SDCC __sdcccall(1): A = c]
_sbc_putc::
	push	af
1$:
	in	a, (0x01)
	and	#0x01
	jr	z, 1$
	pop	af
	out	(0x00), a
	ret

; uint8_t sbc_kbhit(void)  [returns count 0..63 in A]
_sbc_kbhit::
	ld	a, (_rx_head)
	ld	hl, #_rx_tail
	sub	(hl)
	and	#0x3F
	ret

; uint8_t sbc_getc(void)  [blocks until key available, returns byte in A]
_sbc_getc::
1$:
	ld	a, (_rx_head)
	ld	hl, #_rx_tail
	cp	(hl)
	jr	z, 1$
	di
	ld	e, (hl)
	ld	a, e
	inc	a
	and	#0x3F
	ld	(hl), a
	ld	d, #0
	ld	hl, #_rx_buf
	add	hl, de
	ld	a, (hl)
	ei
	ret

; void sbc_call_addr(uint16_t addr)  [SDCC __sdcccall(1): HL = addr]
_sbc_call_addr::
	jp	(hl)

; uint8_t sbc_memtest_56k(void) [byte-for-byte $2400..$FEFF 0x55/0xAA test; A=0 PASS]
_sbc_memtest_56k::
	ld	hl, #0x2400
	ld	bc, #0xDB00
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

	.area	_CODE
	.area	_HOME
	.area	_INITIALIZER
	.area	_GSINIT
gsinit:
	.area	_GSFINAL
	ret

	.area	_DATA
_rx_buf:
	.ds	64
_rx_head:
	.ds	1
_rx_tail:
	.ds	1

	.area	_INITIALIZED
	.area	_BSEG
	.area	_BSS
	.area	_HEAP
