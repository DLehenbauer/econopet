// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#pragma once

// EconoPET hardware contract. Names match common_pkg.sv after removing the
// ECONOPET_ prefix. *_BIT is an index, *_MASK a mask, and *_ADDR a byte
// address.
//
// IMPORTANT: Keep contract definitions in sync with common_pkg.sv. The
//            generated 'system.HardwareContract.MatchesCommonPackage'
//            suite checks every exported constant against the RTL.
//
//            Use unsigned decimal or hexadecimal literals with a u suffix here.
//            Literals keep C macro expansion simple and hardware values easy
//            to inspect. Keep derivations in common_pkg.sv, where the consistency
//            test checks these compiled values against elaborated RTL without
//            duplicating construction logic.

// Data and address widths (See common_pkg.sv for more details)
#define ECONOPET_DATA_WIDTH 8u
#define ECONOPET_CPU_ADDR_WIDTH 16u
#define ECONOPET_RAM_ADDR_WIDTH 17u
#define ECONOPET_BRAM_ADDR_WIDTH 12u
#define ECONOPET_WB_ADDR_WIDTH 20u

// Wishbone window addresses (See common_pkg.sv for more details)
#define ECONOPET_WB_RAM_BASE_ADDR 0x00000u
#define ECONOPET_WB_CRTC_BASE_ADDR 0x50000u
#define ECONOPET_WB_KBD_BASE_ADDR 0x60000u
#define ECONOPET_WB_BRAM_BASE_ADDR 0x68000u
#define ECONOPET_WB_IEEE_BASE_ADDR 0x70000u
#define ECONOPET_WB_IO_BASE_ADDR 0x78000u

// Keyboard matrix dimensions (See common_pkg.sv for more details)
#define ECONOPET_KBD_ROW_COUNT 8u
#define ECONOPET_KBD_COL_COUNT 16u

// Physical PET CPU byte addresses (not the MCU's IEEE snoop registers).
#define ECONOPET_PIA1_PORTA_ADDR 0xe810u
#define ECONOPET_PIA1_CRA_ADDR 0xe811u
#define ECONOPET_PIA1_PORTB_ADDR 0xe812u
#define ECONOPET_PIA1_CRB_ADDR 0xe813u
#define ECONOPET_PIA2_PORTA_ADDR 0xe820u
#define ECONOPET_PIA2_CRA_ADDR 0xe821u
#define ECONOPET_PIA2_PORTB_ADDR 0xe822u
#define ECONOPET_PIA2_CRB_ADDR 0xe823u
#define ECONOPET_VIA_PORTB_ADDR 0xe840u
#define ECONOPET_VIA_DDRB_ADDR 0xe842u
#define ECONOPET_VIA_PCR_ADDR 0xe84cu

// PIA control fields and complete port-data/manual-C2 control bytes.
#define ECONOPET_PIA_CONTROL_WRITABLE_MASK 0x3fu
#define ECONOPET_PIA_CONTROL_DATA_SELECT_MASK 0x04u
#define ECONOPET_PIA_CONTROL_C2_LOW 0x34u
#define ECONOPET_PIA_CONTROL_C2_HIGH 0x3cu
#define ECONOPET_PIA1_PORTA_KEY_MASK 0x0fu

// Physical VIA Port B pin masks and PCR CA2 control field.
#define ECONOPET_VIA_PORTB_CASS_OUT_MASK 0x18u
#define ECONOPET_VIA_PORTB_IEEE_OUT_MASK 0x06u
#define ECONOPET_VIA_PORTB_ATN_OUT_MASK 0x04u
#define ECONOPET_VIA_PORTB_NRFD_OUT_MASK 0x02u
#define ECONOPET_VIA_PORTB_NDAC_IN_MASK 0x01u
#define ECONOPET_VIA_PORTB_NRFD_IN_MASK 0x40u
#define ECONOPET_VIA_PORTB_DAV_IN_MASK 0x80u
#define ECONOPET_VIA_PORTB_IEEE_IN_MASK 0xc1u
#define ECONOPET_VIA_PCR_CA2_MASK 0x0eu
#define ECONOPET_VIA_PCR_CA2_HIGH 0x0eu

// Register-file Wishbone byte addresses (See common_pkg.sv for more details)
#define ECONOPET_WB_STATUS_ADDR 0x40000u
#define ECONOPET_WB_CPU_ADDR 0x40001u
#define ECONOPET_WB_VIDEO_ADDR 0x40002u
#define ECONOPET_WB_BP_CTL_ADDR 0x40003u
#define ECONOPET_WB_BP_LO_ADDR 0x40003u
#define ECONOPET_WB_BP_HI_ADDR 0x40004u
#define ECONOPET_WB_CPU_SEL_ADDR 0x40005u
#define ECONOPET_WB_AUDIO_ADDR 0x40006u
#define ECONOPET_REG_AUDIO_ENABLE_MASK 0x01u

// Status register masks (See common_pkg.sv for more details)
#define ECONOPET_REG_STATUS_TEXT_MODE_MASK 0x01u
#define ECONOPET_REG_STATUS_CRT_MASK 0x02u
#define ECONOPET_REG_STATUS_KEYBOARD_MASK 0x04u
#define ECONOPET_REG_STATUS_BP_HALT_MASK 0x08u
#define ECONOPET_REG_STATUS_HZ_MASK 0x10u

// CPU control masks (See common_pkg.sv for more details)
#define ECONOPET_REG_CPU_READY_MASK 0x01u
#define ECONOPET_REG_CPU_RESET_MASK 0x02u
#define ECONOPET_REG_CPU_NMI_MASK 0x04u
#define ECONOPET_REG_CPU_MASK 0x07u

// CPU selection and SuperPET I/O enable (See common_pkg.sv for more details)
#define ECONOPET_CPU_SEL_PHYS_6502 0u
#define ECONOPET_CPU_SEL_SOFT_6809 1u
#define ECONOPET_CPU_SEL_SOFT_6502 2u
#define ECONOPET_CPU_SEL_SUPERPET_IO_MASK 0x04u

// Video column mode, RAM size, and JIFFY source fields (See common_pkg.sv for more details)
#define ECONOPET_REG_VIDEO_RAM_MASK_LO_BIT 1u
#define ECONOPET_REG_VIDEO_RAM_MASK 0x06u
#define ECONOPET_REG_VIDEO_COL_80_MASK 0x01u
#define ECONOPET_REG_VIDEO_JIFFY_VIDEO_ON_MASK 0x08u

// CRTC (6545) register indices, synchronized count, and R12 fields (See common_pkg.sv for more details)
#define ECONOPET_CRTC_R0_H_TOTAL 0u
#define ECONOPET_CRTC_R1_H_DISPLAYED 1u
#define ECONOPET_CRTC_R2_H_SYNC_POS 2u
#define ECONOPET_CRTC_R3_SYNC_WIDTH 3u
#define ECONOPET_CRTC_R4_V_TOTAL 4u
#define ECONOPET_CRTC_R5_V_ADJUST 5u
#define ECONOPET_CRTC_R6_V_DISPLAYED 6u
#define ECONOPET_CRTC_R7_V_SYNC_POS 7u
#define ECONOPET_CRTC_R8_MODE_CONTROL 8u
#define ECONOPET_CRTC_R9_MAX_SCAN_LINE 9u
#define ECONOPET_CRTC_R10_CURSOR_START_LINE 10u
#define ECONOPET_CRTC_R11_CURSOR_END_LINE 11u
#define ECONOPET_CRTC_R12_START_ADDR_HI 12u
#define ECONOPET_CRTC_R13_START_ADDR_LO 13u
#define ECONOPET_CRTC_SYNC_REG_COUNT 14u
#define ECONOPET_CRTC_R12_CHR_OPTION_MASK 0x20u

// Breakpoint halt-clear control (See common_pkg.sv for more details)
#define ECONOPET_REG_BP_CTL_CLEAR_MASK 0x01u

// Configuration pin levels (See common_pkg.sv for more details)
#define ECONOPET_CONFIG_CRT_CRTC 0u
#define ECONOPET_CONFIG_CRT_FIXED 1u
#define ECONOPET_CONFIG_KEYBOARD_BUSINESS 0u
#define ECONOPET_CONFIG_KEYBOARD_GRAPHICS 1u
#define ECONOPET_CONFIG_HZ_60 0u
#define ECONOPET_CONFIG_HZ_50 1u

// SPI command masks and opcode encodings (See common_pkg.sv for more details)
#define ECONOPET_SPI_CMD_OPCODE_MASK 0xe0u
#define ECONOPET_SPI_CMD_READ_POP 0x10u
#define ECONOPET_SPI_CMD_ADDRESS_HIGH_MASK 0x0fu
#define ECONOPET_SPI_CMD_READ_AT 0x40u
#define ECONOPET_SPI_CMD_READ_NEXT 0x20u
#define ECONOPET_SPI_CMD_READ_PREV 0x60u
#define ECONOPET_SPI_CMD_READ_SAME 0x00u
#define ECONOPET_SPI_CMD_WRITE_AT 0xc0u
#define ECONOPET_SPI_CMD_WRITE_NEXT 0xa0u
#define ECONOPET_SPI_CMD_WRITE_PREV 0xe0u
#define ECONOPET_SPI_CMD_WRITE_SAME 0x80u

// IEEE register indices and count (See common_pkg.sv for more details)
#define ECONOPET_IEEE_REG_CTRL 0u
#define ECONOPET_IEEE_REG_TXS_LAST 7u
#define ECONOPET_IEEE_REG_PIA2_ORA 8u
#define ECONOPET_IEEE_REG_PIA2_DDRA 9u
#define ECONOPET_IEEE_REG_PIA2_CRA 10u
#define ECONOPET_IEEE_REG_PIA2_ORB 11u
#define ECONOPET_IEEE_REG_PIA2_DDRB 12u
#define ECONOPET_IEEE_REG_PIA2_CRB 13u
#define ECONOPET_IEEE_REG_VIA_ORB 14u
#define ECONOPET_IEEE_REG_VIA_DDRB 15u
#define ECONOPET_IEEE_REG_COUNT 16u

// IEEE Wishbone byte addresses (See common_pkg.sv for more details)
#define ECONOPET_WB_IEEE_CTRL_ADDR 0x70000u
#define ECONOPET_WB_IEEE_STATUS_ADDR 0x70001u
#define ECONOPET_WB_IEEE_RX_ADDR 0x70002u
#define ECONOPET_WB_IEEE_TX_ADDR 0x70003u
#define ECONOPET_WB_IEEE_TX_LAST_ADDR 0x70004u
#define ECONOPET_WB_IEEE_SA_ADDR 0x70005u
#define ECONOPET_WB_IEEE_TXS_ADDR 0x70006u
#define ECONOPET_WB_IEEE_TXS_LAST_ADDR 0x70007u
#define ECONOPET_WB_IEEE_PIA2_ORA_ADDR 0x70008u
#define ECONOPET_WB_IEEE_PIA2_DDRA_ADDR 0x70009u
#define ECONOPET_WB_IEEE_PIA2_CRA_ADDR 0x7000au
#define ECONOPET_WB_IEEE_PIA2_ORB_ADDR 0x7000bu
#define ECONOPET_WB_IEEE_PIA2_DDRB_ADDR 0x7000cu
#define ECONOPET_WB_IEEE_PIA2_CRB_ADDR 0x7000du
#define ECONOPET_WB_IEEE_VIA_ORB_ADDR 0x7000eu
#define ECONOPET_WB_IEEE_VIA_DDRB_ADDR 0x7000fu

// IEEE control-write masks (See common_pkg.sv for more details).
// Bit 0 is reserved and ignored. FIFO flushes are one-shot requests.
#define ECONOPET_IEEE_CTRL_FLUSH_MASK 0x02u
#define ECONOPET_IEEE_CTRL_DATA_FLUSH_MASK 0x04u
#define ECONOPET_IEEE_CTRL_STATUS_FLUSH_MASK 0x08u
// Bits 4-7 select emulated devices 8-11: 1 = emulate, 0 = do not emulate.
// Every CTRL write replaces this mask, including writes requesting a flush.
// Zero disables emulation and leaves physical IEEE I/O untouched. Any set bit
// enables bus interception, masking physical devices at ALL addresses.
// This is not a per-address switch between emulated and physical devices.
#define ECONOPET_IEEE_CTRL_UNIT_MASK_SHIFT 4u
#define ECONOPET_IEEE_CTRL_UNIT_MASK 0xf0u

// IEEE control-read masks (See common_pkg.sv for more details)
// Read-only enabled indication: at least one emulated device is selected.
#define ECONOPET_IEEE_CTRL_RD_ENABLE_MASK 0x01u
#define ECONOPET_IEEE_CTRL_RD_TX_ROOM_MASK 0x02u
#define ECONOPET_IEEE_CTRL_RD_DATA_ACTIVE_MASK 0x04u
#define ECONOPET_IEEE_CTRL_RD_RX_EOI_MASK 0x08u        // RX-head EOI, valid with RX_AVAIL.
#define ECONOPET_IEEE_CTRL_RD_RX_ATN_END_MASK 0x10u    // Ordered boundary: zero = ATN release, else listener mask.
#define ECONOPET_IEEE_CTRL_RD_STATUS_ACTIVE_MASK 0x20u // Status DAV awaits acknowledgement.
#define ECONOPET_IEEE_CTRL_RD_RX_TALK_EVENT_MASK 0x40u // Ordered source progress/IDLE metadata.

// TALK-event payload uses the owner unit/channel layout in bits 5:0.
// No EOI_GET means native TLK20 returned to IDLE without GET.
// EOI_GET records consumed data EOF. RECHECK marks the subsequent TALK1 boundary.
#define ECONOPET_IEEE_RX_TALK_EOI_GET_MASK 0x80u
#define ECONOPET_IEEE_RX_TALK_RECHECK_MASK 0x40u
// Boundary payload: listeners whose first data DAV has released in this ATN phase.
#define ECONOPET_IEEE_RX_LISTEN_UNITS_MASK 0x0fu

// IEEE status masks (See common_pkg.sv for more details)
#define ECONOPET_IEEE_ST_RX_AVAIL_MASK 0x01u
#define ECONOPET_IEEE_ST_RX_ATN_MASK 0x02u
#define ECONOPET_IEEE_ST_TX_FULL_MASK 0x04u
#define ECONOPET_IEEE_ST_TX_EMPTY_MASK 0x08u
#define ECONOPET_IEEE_ST_ATN_MASK 0x10u
#define ECONOPET_IEEE_ST_LISTENING_MASK 0x20u
#define ECONOPET_IEEE_ST_TALKING_MASK 0x40u
#define ECONOPET_IEEE_ST_TALK_STARVED_MASK 0x80u

// IEEE data FIFO capacity guaranteed by TX room (See common_pkg.sv for more details)
#define ECONOPET_IEEE_TX_BURST_CHUNK 64u

// TX/TXS reads report modulo-256 NRFD GET progress for data/status respectively.
// FIFO replacement preserves counts. IFC and global flush reset them.
// SA writes bind either source to a unit/channel. PAUSE holds new presentations.
// Zero retains unbound bench access. Pausing preserves active DAV until NDAC.
#define ECONOPET_IEEE_TX_OWNER_VALID_MASK 0x80u
#define ECONOPET_IEEE_TX_OWNER_PAUSE_MASK 0x40u
#define ECONOPET_IEEE_TX_OWNER_UNIT_SHIFT 4u
