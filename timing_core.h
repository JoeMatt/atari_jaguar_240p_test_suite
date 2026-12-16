#ifndef TIMING_CORE
#define TIMING_CORE

#include <stdint.h>

/* ---------------------------------------------------------------------------
 * Timing Test measurement core
 *
 * Measures what single 68000 instructions and blitter pixels cost in
 * system clocks, so the result can be held against figures taken from
 * real consoles. Reference figures and their credit live in
 * timing_core.c.
 *
 * Kept free of rmvlib / suite headers on purpose: nothing in here
 * draws, so the measurement can be exercised off-console.
 * --------------------------------------------------------------------------- */

/* RAM the caller lends to the core. The code buffer receives generated
 * 68000 code, so it has to be DRAM: the .rom/.j64 builds execute from
 * cartridge, where every opcode fetch costs about five times a DRAM
 * fetch, and the reference figures are for code in DRAM. */
#define TT_CODE_WORDS   128
#define TT_DATA_BYTES   (20 * 1024)

#define TT_CPU_ROWS     7
#define TT_BLIT_ROWS    4

typedef struct {
    const char *name;
    /* Reference cost in 1/1000 system clock, quiet bus. */
    uint32_t refMilli;
} ttRowInfo;

typedef struct {
    uint16_t *harness;
    uint16_t *kernel;
    uint8_t  *data;
    /* System clocks in one VC step (HP + 1) and VC steps in one frame. */
    uint32_t halfLineClocks;
    uint32_t frameHalfLines;
    /* Clocks per tail poll, as a fraction. */
    uint32_t pollNum;
    uint32_t pollDen;
    /* Kernel with an empty loop that runs once, and what each further
     * dbra costs: both are subtracted from every 68000 row. */
    int32_t  emptyClocks;
    int32_t  dbraMilli;
} ttContext;

extern const ttRowInfo ttCpuRows[TT_CPU_ROWS];
extern const ttRowInfo ttBlitRows[TT_BLIT_ROWS];

/* Returns 0 when VC does not count (nothing can be measured then). */
int ttInit(ttContext *c, uint16_t *code, uint8_t *data);

/* Cost in 1/1000 system clock per instruction / per pixel. */
int32_t ttMeasureCpu(ttContext *c, int row);
int32_t ttMeasureBlit(ttContext *c, int row);

#endif
