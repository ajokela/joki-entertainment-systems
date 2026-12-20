; =============================================================================
; HELLO.COM — Classic Pure Z80 CP/M 2.2 Transient Binary ($0100)
; Calls standard CP/M BDOS Function 9 (C_WRITESTR) at $0005 and returns to A>
; =============================================================================

	.module cpm_hello
	.area	_HEADER (ABS)
	.org	0x0100

	ld	c, #9		; BDOS C_WRITESTR ($-terminated string at DE)
	ld	de, #_msg
	call	0x0005
	ret			; Returns to $0000 (WBOOT) pushed by CCP!

_msg:
	.ascii	"Hello from real Z80 CP/M 2.2 (0005h)!\r\n"
	.ascii	"W65C02S parked | Z84C00 @ 4.00 MHz\r\n$"
