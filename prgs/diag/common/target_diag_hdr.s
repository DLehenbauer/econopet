; SPDX-License-Identifier: CC0-1.0
; https://github.com/dlehenbauer/econopet

; Standard diagnostic PRG header: BASIC stub (`SYS 1038`) plus initialized zero
; host-flags byte at $040D patched by firmware before releasing the 6502.
.segment "EXEHDR"

.export __EXEHDR__: absolute = 1
.word @end
.word 800
.byte $9e, "1038", $00
@end:
.word $0000

.segment "HOSTFLAGS"

; Ordinary PRG loading selects standalone mode. Firmware patches this byte.
.byte $00
