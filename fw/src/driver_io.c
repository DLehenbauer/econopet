// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"
#include "driver.h"

#include "diag/log/log.h"
#include "fatal.h"
#include "system/state.h"

#define PET_IO_FIRST 0xe810u
#define PET_IO_LAST 0xe84fu

/** Read once without queuing a successor transaction. */
uint8_t spi_read_once(const uint32_t address) {
    spi_read_seek(address);
    return spi_read_pop();
}

/** Translate the supported PIA/VIA registers, excluding the unmapped lower hole. */
static uint32_t pet_io_addr(const uint16_t address) {
    vet(address >= PET_IO_FIRST && address <= PET_IO_LAST, "PET I/O address out of range: $%04X", address);
    return ECONOPET_WB_IO_BASE_ADDR | (address & 0x7f);
}

/** Read one physical register while the CPU is halted. */
uint8_t pet_io_read(const uint16_t address) {
    vet(!(get_cpu() & CPU_READY), "PET I/O access while CPU is ready: $%04X", address);
    return spi_read_once(pet_io_addr(address));
}

/** Write one physical register while the CPU is halted. */
void pet_io_write(const uint16_t address, const uint8_t value) {
    vet(!(get_cpu() & CPU_READY), "PET I/O access while CPU is ready: $%04X", address);
    spi_write_at(pet_io_addr(address), value);
}

/** Write guest READY/RESET/NMI control. */
void set_cpu(const cpu_state_t state) { spi_write_at(ECONOPET_WB_CPU_ADDR, (uint8_t)state); }

/** Read guest control flags. */
cpu_state_t get_cpu(void) { return (cpu_state_t)(spi_read_at(ECONOPET_WB_CPU_ADDR) & ECONOPET_REG_CPU_MASK); }

/** Select which CPU core owns the PET bus and clear SuperPET I/O decode (stock PET mode). */
void set_cpu_type(const cpu_type_t cpu) {
    set_cpu_type_machine(cpu, false);
}

/** Select which CPU core owns the PET bus alongside optional SuperPET I/O decode. */
void set_cpu_type_machine(const cpu_type_t cpu, const bool superpet_io) {
    spi_write_at(ECONOPET_WB_CPU_SEL_ADDR, (uint8_t)cpu | (superpet_io ? ECONOPET_CPU_SEL_SUPERPET_IO_MASK : 0u));

    const char* name;
    switch (cpu) {
    case CPU_PHYS_6502:
        name = "physical 6502";
        break;
    case CPU_SOFT_6502:
        name = "soft 6502";
        break;
    default:
        vet(cpu == CPU_SOFT_6809, "Invalid CPU type: %u", (unsigned int)cpu);
        name = "soft 6809";
        break;
    }

    log_info("CPU select: %s (%u), SuperPET I/O flag: %s",
             name, (unsigned int)cpu, superpet_io ? "on" : "off");
}

/** Read the latched 16-bit address where the FPGA halted on an STP opcode fetch. */
uint16_t bp_hit_addr(void) {
    const uint8_t lo = spi_read_at(ECONOPET_WB_BP_LO_ADDR);
    const uint8_t hi = spi_read_at(ECONOPET_WB_BP_HI_ADDR);
    return (uint16_t)(((uint16_t)hi << 8u) | lo);
}

/** Clear the FPGA breakpoint halt latch and mirror the cleared flag in system_state. */
void bp_clear_halt(void) {
    spi_write_at(ECONOPET_WB_BP_CTL_ADDR, ECONOPET_REG_BP_CTL_CLEAR_MASK);
    system_state.bp_halted = false;
}
