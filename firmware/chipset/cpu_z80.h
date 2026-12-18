#ifndef CPU_Z80_H
#define CPU_Z80_H

#include <stdbool.h>
#include <stdint.h>
#include "jes_chipset.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint16_t pc, sp;
    uint16_t ix, iy;
    uint8_t  a, f;
    uint8_t  b, c, d, e, h, l;
    uint8_t  a2, f2;
    uint8_t  b2, c2, d2, e2, h2, l2;
    uint8_t  i, r;
    uint8_t  im;
    bool     iff1, iff2;
    bool     halted;
    bool     ei_delay;
    uint64_t total_tstates;
} cpu_z80_t;

void     cpu_z80_reset(cpu_z80_t *cpu);
uint32_t cpu_z80_step(cpu_z80_t *cpu, jes_system_t *sys);

#ifdef __cplusplus
}
#endif

#endif /* CPU_Z80_H */
