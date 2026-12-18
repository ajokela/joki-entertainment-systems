#ifndef CPU_65C02_H
#define CPU_65C02_H

#include <stdbool.h>
#include <stdint.h>
#include "jes_chipset.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint16_t pc;
    uint8_t  a, x, y, sp, p;
    bool     wai;
    bool     stp;
    uint64_t total_cycles;
} cpu_65c02_t;

void     cpu_65c02_reset(cpu_65c02_t *cpu, jes_system_t *sys);
uint32_t cpu_65c02_step(cpu_65c02_t *cpu, jes_system_t *sys);

#ifdef __cplusplus
}
#endif

#endif /* CPU_65C02_H */
