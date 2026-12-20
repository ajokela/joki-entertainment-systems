; =============================================================================
; JES-01 CP/M 2.2 Resident OS Runtime (Origin $D400, Data $F000, Stack $FFF0)
;   - Installs Page Zero vectors ($0000 JP WBOOT, $0005 JP BDOS, $0038 JP ISR)
;   - Drives Intel 8251 ($00/$01) UART + IM 1 RX Ringbuffer
;   - Dispatches CP/M 2.2 BDOS calls (CALL 5) safely on OS stack
;   - Launches transient .COM binaries at $0100 (53 KB TPA: $0100-$D3FF)
; =============================================================================

	.module crt0_cpm_os
	.globl	_cpm_os_main
	.globl	_cpm_bdos_dispatch
	.globl	_g_bdos_fn
	.globl	_g_bdos_de
	.globl	_g_bdos_ret
	.globl	_g_fdc_sec
	.globl	_g_fdc_dma
	.globl	_g_fdc_cmd
	.globl	l__INITIALIZER
	.globl	s__INITIALIZED
	.globl	s__INITIALIZER
	.globl	l__DATA
	.globl	s__DATA

	.area	_HEADER (ABS)
	.org	0xD400
_cpm_cold_boot::
	di
	ld	sp, #0xFFF0

	; Zero OS _DATA / _BSS ($F000+)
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
	call	_install_page_zero
	im	1
	ei
	xor	a		; A = 0 -> Cold Boot banner
	ld	(_g_warm_flag), a
	jp	_cpm_os_main

; Warm Boot entry point ($0000 -> JP _cpm_warm_boot)
_cpm_warm_boot::
	di
	ld	sp, #0xFFF0
	call	_install_page_zero
	im	1
	ei
	ld	a, #1		; A = 1 -> Warm Boot (skip splash, return to A>)
	ld	(_g_warm_flag), a
	jp	_cpm_os_main

; Install CP/M 2.2 Page Zero vectors ($0000, $0005, $0038, $0066)
_install_page_zero:
	ld	a, #0xC3	; JP opcode
	ld	(0x0000), a
	ld	hl, #_cpm_warm_boot
	ld	(0x0001), hl

	xor	a
	ld	(0x0003), a	; IOBYTE = 0
	ld	(0x0004), a	; Current Disk = Drive A (0)

	ld	a, #0xC3
	ld	(0x0005), a
	ld	hl, #_cpm_bdos_entry
	ld	(0x0006), hl

	ld	a, #0xC3
	ld	(0x0038), a
	ld	hl, #_cpm_uart_isr
	ld	(0x0039), hl

	ld	a, #0xED	; RETN at $0066
	ld	(0x0066), a
	ld	a, #0x45
	ld	(0x0067), a
	ret

; CP/M 2.2 BDOS Entry Point ($0005 -> JP _cpm_bdos_entry)
; Input: C = BDOS function #, DE = parameter
; Output: HL = return word, A = L (B = H)
_cpm_bdos_entry::
	ld	a, c
	or	a
	jp	z, _cpm_warm_boot	; Function 0 = Warm Boot!

	; Save caller's registers & switch to OS BDOS stack ($FE80)
	ld	(_saved_sp), sp
	ld	sp, #0xFE80
	push	ix
	push	iy
	push	bc
	push	de

	ld	a, c
	ld	(_g_bdos_fn), a
	ld	(_g_bdos_de), de
	call	_cpm_bdos_dispatch

	pop	de
	pop	bc
	pop	iy
	pop	ix
	ld	sp, (_saved_sp)

	ld	hl, (_g_bdos_ret)
	ld	a, l
	ld	b, h
	ret

; IM 1 UART RX Interrupt Service Routine (reads Intel 8251 Data Port $00)
_cpm_uart_isr::
	push	af
	push	hl
	push	de
	in	a, (0x00)
	ld	e, a
	ld	a, (_rx_head)
	ld	d, a
	inc	a
	and	#0x7F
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

; void os_putc(uint8_t c)  [A = c]
_os_putc::
	push	af
1$:
	in	a, (0x01)
	and	#0x01
	jr	z, 1$
	pop	af
	out	(0x00), a
	ret

; uint8_t os_kbhit(void)  [returns count 0..127 in A]
_os_kbhit::
	ld	a, (_rx_head)
	ld	hl, #_rx_tail
	sub	(hl)
	and	#0x7F
	ret

; uint8_t os_getc(void)  [blocks until key available, returns in A]
_os_getc::
1$:
	ld	a, (_rx_head)
	ld	hl, #_rx_tail
	cp	(hl)
	jr	z, 1$
	di
	ld	e, (hl)
	ld	a, e
	inc	a
	and	#0x7F
	ld	(hl), a
	ld	d, #0
	ld	hl, #_rx_buf
	add	hl, de
	ld	a, (hl)
	ei
	ret

; uint8_t os_fdc_xfer(void)  [uses _g_fdc_sec, _g_fdc_dma, _g_fdc_cmd; returns status in A]
_os_fdc_xfer::
	ld	hl, (_g_fdc_sec)
	ld	a, l
	out	(0x10), a
	ld	a, h
	out	(0x11), a
	ld	hl, (_g_fdc_dma)
	ld	a, l
	out	(0x12), a
	ld	a, h
	out	(0x13), a
	ld	a, (_g_fdc_cmd)
	out	(0x14), a
	in	a, (0x14)
	ret

; void os_exec_tpa(void)  [sets TPA SP = $D3FE, pushes $0000 return addr, jumps to $0100]
_os_exec_tpa::
	ld	sp, #0xD3FE
	ld	hl, #0x0000
	push	hl
	ei
	jp	0x0100

; uint8_t os_is_warm(void)  [returns _g_warm_flag in A]
_os_is_warm::
	ld	a, (_g_warm_flag)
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
	.ds	128
_rx_head:
	.ds	1
_rx_tail:
	.ds	1
_saved_sp:
	.ds	2
_g_warm_flag:
	.ds	1

	.area	_INITIALIZED
	.area	_BSEG
	.area	_BSS
	.area	_HEAP
