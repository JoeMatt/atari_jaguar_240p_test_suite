#include "./timing_core.h"

/* ---------------------------------------------------------------------------
 * Reference figures
 *
 * Every refMilli below is a measurement from Budfolk's Atari Jaguar
 * Almanac, https://atari-jaguar.com (measurements page, tables
 * "Instruction timing" and "Cost by mode"), used under CC BY 4.0.
 * They were taken on real consoles (a German Jaguar at 60 Hz and an
 * early NTSC one, within a few percent of each other), in system
 * clocks (26.59 MHz), on a quiet bus, with 68000 code in DRAM and the
 * blitter at 16 bpp with the display off. Only the numbers are taken
 * from the Almanac; all code here is original.
 *
 * Keep names at 17 characters or fewer: the result screen pads to that.
 * --------------------------------------------------------------------------- */
const ttRowInfo ttCpuRows[TT_CPU_ROWS] = {
    { "move.l Dn,Dn",     10300 },
    { "add.l Dn,Dn",      18500 },
    { "move.l (An)+,Dn",  40900 },
    { "move.l Dn,(An)+",  45000 },
    { "move.w VC,Dn",     41100 },
    { "mulu Dn,Dn",       91700 },
    { "divu 100000/7",   272000 }
};

const ttRowInfo ttBlitRows[TT_BLIT_ROWS] = {
    { "Fill, phrase mode",  520 },
    { "Fill, pixel mode",  2040 },
    { "Copy, phrase mode", 2810 },
    { "Copy, pixel mode", 11200 }
};

/* Fixed cost per blitted line from the same Almanac table. It is not
 * shown, it only sizes each blit so it lasts about TT_TARGET_CLOCKS. */
static const uint16_t ttBlitLineOverhead[TT_BLIT_ROWS] = { 31, 33, 33, 33 };

#define TT_VC       (*(volatile uint16_t *)0xF00006)
#define TT_VC_MASK  0x07FF

#define TT_A1_BASE  (*(volatile uint32_t *)0xF02200)
#define TT_A1_FLAGS (*(volatile uint32_t *)0xF02204)
#define TT_A1_CLIP  (*(volatile uint32_t *)0xF02208)
#define TT_A1_PIXEL (*(volatile uint32_t *)0xF0220C)
#define TT_A1_STEP  (*(volatile uint32_t *)0xF02210)
#define TT_A2_BASE  (*(volatile uint32_t *)0xF02224)
#define TT_A2_FLAGS (*(volatile uint32_t *)0xF02228)
#define TT_A2_PIXEL (*(volatile uint32_t *)0xF02230)
#define TT_A2_STEP  (*(volatile uint32_t *)0xF02234)
#define TT_B_CMD    (*(volatile uint32_t *)0xF02238)
#define TT_B_COUNT  (*(volatile uint32_t *)0xF0223C)
#define TT_B_PATD   ((volatile uint32_t *)0xF02268)

#define TT_PIXEL16     0x00000020
#define TT_WID320      0x00004200
#define TT_XADDPIX     0x00010000
#define TT_SRCEN       0x00000001
#define TT_UPDA1       0x00000200
#define TT_UPDA2       0x00000400
#define TT_PATDSEL     0x00010000
#define TT_LFU_REPLACE 0x01800000
#define TT_BLIT_IDLE   0x00000001

/* A run has to stay inside one frame, because VC is the only clock
 * and it wraps every frame. 150000 clocks is about a third of a frame,
 * which leaves room for an emulator that runs up to three times slow. */
#define TT_TARGET_CLOCKS  150000
#define TT_UNROLL         16
#define TT_CAL_RUNS       4
/* What a taken dbra costs on a real console, rounded up. It only sizes
 * the loops; the cost that is subtracted is measured in ttInit. */
#define TT_DBRA_CLOCKS    25

/* From the VC edge to the first tail poll with an empty kernel: about
 * 64 CPU cycles of harness code, taken a little above nominal because
 * real bus cycles are. It only scales the tail correction, so being
 * 20 clocks out moves a result by less than 0.02 %. */
#define TT_CAL_OVERHEAD   140

/* Rows that walk (An)+ get this much of the data buffer; the blitter
 * rows use what follows it. */
#define TT_CPU_DATA_BYTES 16384
/* Source and destination lines of a blit are placed this far apart so
 * they never share a DRAM page: the Almanac measures a same-page copy
 * at less than half the cost, and its copy rows are the other-page
 * case. */
#define TT_BLIT_SRC_OFFSET 16384
#define TT_BLIT_WIDE      320
#define TT_BLIT_NARROW    64

/* Timing harness, position independent, run from DRAM:
 *
 *   uint32_t harness(void (*kernel)(void), uint16_t out[2]);
 *
 * It masks interrupts, waits for VC to wrap so the run starts at the
 * top of a frame, waits for the next VC edge, calls the kernel, then
 * counts polls until the following edge. out[] gets VC at the start
 * edge and at the end edge; the return value is the poll count, which
 * says how far before the end edge the kernel returned.
 *
 * VC is used rather than HC or a PIT because it is the one counter
 * that emulators model consistently, and its period is known exactly
 * (HP + 1 system clocks). */
static const uint16_t ttHarnessCode[] = {
    0x48E7, 0x3038,         /* movem.l d2-d3/a2-a4,-(sp)   */
    0x246F, 0x0018,         /* movea.l 24(sp),a2           */
    0x266F, 0x001C,         /* movea.l 28(sp),a3           */
    0x49F9, 0x00F0, 0x0006, /* lea     VC,a4               */
    0x40C3,                 /* move.w  sr,d3               */
    0x007C, 0x0700,         /* ori.w   #$0700,sr           */
    0x3414,                 /* move.w  (a4),d2             */
    0x0242, 0x07FF,         /* andi.w  #$07FF,d2           */
    0x3002,                 /* wrap: move.w d2,d0          */
    0x3414,                 /* move.w  (a4),d2             */
    0x0242, 0x07FF,         /* andi.w  #$07FF,d2           */
    0xB440,                 /* cmp.w   d0,d2               */
    0x64F4,                 /* bcc.s   wrap                */
    0x3414,                 /* move.w  (a4),d2             */
    0x3014,                 /* edge: move.w (a4),d0        */
    0xB042,                 /* cmp.w   d2,d0               */
    0x67FA,                 /* beq.s   edge                */
    0x36C0,                 /* move.w  d0,(a3)+            */
    0x4E92,                 /* jsr     (a2)                */
    0x3414,                 /* move.w  (a4),d2             */
    0x7200,                 /* moveq   #0,d1               */
    0x5281,                 /* tail: addq.l #1,d1          */
    0x3014,                 /* move.w  (a4),d0             */
    0xB042,                 /* cmp.w   d2,d0               */
    0x67F8,                 /* beq.s   tail                */
    0x36C0,                 /* move.w  d0,(a3)+            */
    0x46C3,                 /* move.w  d3,sr               */
    0x2001,                 /* move.l  d1,d0               */
    0x4CDF, 0x1C0C,         /* movem.l (sp)+,d2-d3/a2-a4   */
    0x4E75                  /* rts                         */
};
#define TT_HARNESS_WORDS ((int)(sizeof(ttHarnessCode) / sizeof(ttHarnessCode[0])))

typedef struct {
    uint16_t words[3];
    uint8_t  count;
    /* Walks (An)+ through the data buffer, so the iteration count is
     * capped by the buffer rather than by time alone. */
    uint8_t  usesData;
    /* The body starts with a "move.l d2,d1" reload that is not part of
     * the instruction under test; its cost is measured and removed. */
    uint8_t  reloads;
} ttCpuBody;

static const ttCpuBody ttCpuBodies[TT_CPU_ROWS] = {
    { { 0x2202, 0, 0 },           1, 0, 0 },    /* move.l d2,d1         */
    { { 0xD280, 0, 0 },           1, 0, 0 },    /* add.l  d0,d1         */
    { { 0x2218, 0, 0 },           1, 1, 0 },    /* move.l (a0)+,d1      */
    { { 0x20C1, 0, 0 },           1, 1, 0 },    /* move.l d1,(a0)+      */
    { { 0x3239, 0x00F0, 0x0006 }, 3, 0, 0 },    /* move.w VC,d1         */
    { { 0xC2C4, 0, 0 },           1, 0, 0 },    /* mulu   d4,d1         */
    { { 0x2202, 0x82C3, 0 },      2, 0, 1 }     /* move.l d2,d1 + divu d3,d1 */
};

typedef struct {
    uint32_t cmd;
    uint32_t xadd;
} ttBlitMode;

static const ttBlitMode ttBlitModes[TT_BLIT_ROWS] = {
    { TT_PATDSEL | TT_UPDA1,                          0          },
    { TT_PATDSEL | TT_UPDA1,                          TT_XADDPIX },
    { TT_SRCEN | TT_UPDA1 | TT_UPDA2 | TT_LFU_REPLACE, 0          },
    { TT_SRCEN | TT_UPDA1 | TT_UPDA2 | TT_LFU_REPLACE, TT_XADDPIX }
};

typedef uint32_t (*ttHarnessFn)(void (*kernel)(void), uint16_t *out);

/* Runs whatever is in c->kernel and returns how long it took, in
 * system clocks, counted from the VC edge the harness started on. */
static int32_t ttRun(ttContext *c){
    uint16_t vc[2];
    uint32_t polls;
    int32_t halfLines;

    polls = ((ttHarnessFn)c->harness)((void (*)(void))c->kernel, vc);

    halfLines = (int32_t)(vc[1] & TT_VC_MASK) - (int32_t)(vc[0] & TT_VC_MASK);
    if(halfLines <= 0){
        halfLines += (int32_t)c->frameHalfLines;
    }
    return halfLines * (int32_t)c->halfLineClocks
         - (int32_t)((polls * c->pollNum) / c->pollDen);
}

/* Kernel shape, shared by every 68000 row so the fixed part cancels:
 *
 *   setup; loop: <body> x copies; dbra d0,loop; restore; rts
 *
 * d2 = 100000 and d3 = 7 are the divu operands the Almanac names.
 * d4 = 7 has three set bits, which is what makes mulu take the
 * nominal 88 clocks the Almanac lists next to its measurement. */
static void ttBuildKernel(ttContext *c, const uint16_t *body, int bodyWords, int copies, uint32_t iterations){
    uint16_t *p = c->kernel;
    uint16_t *loop;
    uint32_t data = (uint32_t)c->data;
    int i;
    int j;

    *p++ = 0x48E7; *p++ = 0x3800;                       /* movem.l d2-d4,-(sp) */
    *p++ = 0x207C;                                      /* movea.l #data,a0    */
    *p++ = (uint16_t)(data >> 16);
    *p++ = (uint16_t)data;
    *p++ = 0x243C; *p++ = 0x0001; *p++ = 0x86A0;        /* move.l #100000,d2   */
    *p++ = 0x7607;                                      /* moveq  #7,d3        */
    *p++ = 0x7807;                                      /* moveq  #7,d4        */
    *p++ = 0x2202;                                      /* move.l d2,d1        */
    *p++ = 0x303C; *p++ = (uint16_t)(iterations - 1);   /* move.w #n-1,d0      */
    loop = p;
    for(i = 0; i < copies; i++){
        for(j = 0; j < bodyWords; j++){
            *p++ = body[j];
        }
    }
    *p++ = 0x51C8;                                      /* dbra   d0,loop      */
    *p = (uint16_t)((uint8_t *)loop - (uint8_t *)p);
    p++;
    *p++ = 0x4CDF; *p++ = 0x001C;                       /* movem.l (sp)+,d2-d4 */
    *p++ = 0x4E75;                                      /* rts                 */
}

/* Milli-clocks for one pass through `body`, loop overhead removed. */
static int32_t ttMeasureBody(ttContext *c, const uint16_t *body, int bodyWords, uint32_t iterations){
    int32_t clocks;
    int32_t milli;

    ttBuildKernel(c, body, bodyWords, TT_UNROLL, iterations);
    clocks = ttRun(c) - c->emptyClocks;
    if(clocks < 0){
        clocks = 0;
    }
    milli = (clocks * 1000 - c->dbraMilli * (int32_t)(iterations - 1)) / (int32_t)iterations;
    if(milli < 0){
        milli = 0;
    }
    return milli / TT_UNROLL;
}

static uint32_t ttIterationsFor(uint32_t refMilli, int usesData){
    uint32_t n = TT_TARGET_CLOCKS / ((refMilli * TT_UNROLL) / 1000 + TT_DBRA_CLOCKS);

    if(usesData && n > TT_CPU_DATA_BYTES / (4 * TT_UNROLL)){
        n = TT_CPU_DATA_BYTES / (4 * TT_UNROLL);
    }
    if(n < 2){
        n = 2;
    }
    return n;
}

/* VC has to be seen counting before the harness is trusted with the
 * interrupt mask: a VC that never moves would hang it for good. The
 * same pass finds the frame length, which also tells 50 Hz from 60 Hz
 * timing without relying on the region setting. */
static int ttProbeFrame(ttContext *c){
    uint32_t guard = 400000;
    uint16_t prev;
    uint16_t cur;
    uint16_t max = 0;
    int wraps = 0;

    prev = TT_VC & TT_VC_MASK;
    while(wraps < 2 && --guard != 0){
        cur = TT_VC & TT_VC_MASK;
        if(cur < prev){
            wraps++;
        }
        if(wraps == 1 && cur > max){
            max = cur;
        }
        prev = cur;
    }
    if(wraps < 2 || max < 100){
        return 0;
    }
    c->frameHalfLines = (uint32_t)max + 1;
    /* HP + 1: 845 clocks at 60 Hz (524 half-lines a frame), 851 at
     * 50 Hz (624). */
    c->halfLineClocks = (c->frameHalfLines > 574) ? 851 : 845;
    return 1;
}

int ttInit(ttContext *c, uint16_t *code, uint8_t *data){
    static const uint16_t noBody[1] = { 0 };
    uint16_t vc[2];
    uint32_t polls = 0;
    int32_t halfLines = 0;
    int32_t span;
    int32_t longClocks;
    uint32_t longRuns;
    int i;

    c->harness = code;
    c->kernel = code + TT_HARNESS_WORDS;
    /* The blitter wants phrase-aligned bases. */
    c->data = (uint8_t *)(((uint32_t)data + 7) & ~(uint32_t)7);

    if(!ttProbeFrame(c)){
        return 0;
    }

    for(i = 0; i < TT_HARNESS_WORDS; i++){
        c->harness[i] = ttHarnessCode[i];
    }

    /* Poll calibration: a bare rts returns well inside the first
     * half-line, so the polls counted cover that half-line minus the
     * fixed harness overhead. */
    c->kernel[0] = 0x4E75;
    for(i = 0; i < TT_CAL_RUNS; i++){
        polls += ((ttHarnessFn)c->harness)((void (*)(void))c->kernel, vc);
        span = (int32_t)(vc[1] & TT_VC_MASK) - (int32_t)(vc[0] & TT_VC_MASK);
        if(span <= 0){
            span += (int32_t)c->frameHalfLines;
        }
        halfLines += span;
    }
    if(polls == 0){
        return 0;
    }
    c->pollNum = (uint32_t)halfLines * c->halfLineClocks - TT_CAL_RUNS * TT_CAL_OVERHEAD;
    c->pollDen = polls;

    ttBuildKernel(c, noBody, 0, 0, 1);
    c->emptyClocks = ttRun(c);

    longRuns = TT_TARGET_CLOCKS / TT_DBRA_CLOCKS;
    ttBuildKernel(c, noBody, 0, 0, longRuns);
    longClocks = ttRun(c) - c->emptyClocks;
    if(longClocks < 0){
        longClocks = 0;
    }
    c->dbraMilli = (longClocks * 1000) / (int32_t)(longRuns - 1);

    return 1;
}

int32_t ttMeasureCpu(ttContext *c, int row){
    const ttCpuBody *b = &ttCpuBodies[row];
    uint32_t iterations = ttIterationsFor(ttCpuRows[row].refMilli, b->usesData);
    int32_t milli = ttMeasureBody(c, b->words, b->count, iterations);

    if(b->reloads){
        milli -= ttMeasureBody(c, b->words, 1, ttIterationsFor(ttCpuRows[0].refMilli, 0));
        if(milli < 0){
            milli = 0;
        }
    }
    return milli;
}

/* Clocks for a blit of `lines` lines of `width` pixels. Every line
 * lands on the same memory (x steps back by the width, y does not
 * move), so a blit of any length stays inside one 640-byte line. */
static int32_t ttRunBlit(ttContext *c, int row, uint32_t width, uint32_t lines){
    const ttBlitMode *m = &ttBlitModes[row];
    uint32_t flags = TT_PIXEL16 | TT_WID320 | m->xadd;
    uint32_t stepBack = (0x10000 - width) & 0xFFFF;
    uint32_t dst = (uint32_t)c->data + TT_CPU_DATA_BYTES;
    uint16_t *p = c->kernel;
    uint32_t guard = 2000000;

    while(!(TT_B_CMD & TT_BLIT_IDLE) && --guard != 0){
    }

    TT_A1_BASE = dst;
    TT_A1_FLAGS = flags;
    /* Stale clip values upset the blitter even with clipping off;
     * rmvlib clears the register for the same reason. */
    TT_A1_CLIP = 0;
    TT_A1_PIXEL = 0;
    TT_A1_STEP = stepBack;
    TT_A2_BASE = dst - TT_BLIT_SRC_OFFSET;
    TT_A2_FLAGS = flags;
    TT_A2_PIXEL = 0;
    TT_A2_STEP = stepBack;
    TT_B_PATD[0] = 0;
    TT_B_PATD[1] = 0;
    TT_B_COUNT = (lines << 16) | width;

    *p++ = 0x23FC;                                      /* move.l #cmd,B_CMD   */
    *p++ = (uint16_t)(m->cmd >> 16);
    *p++ = (uint16_t)m->cmd;
    *p++ = 0x00F0; *p++ = 0x2238;
    *p++ = 0x2039; *p++ = 0x00F0; *p++ = 0x2238;        /* busy: move.l B_CMD,d0 */
    *p++ = 0x0800; *p++ = 0x0000;                       /* btst   #0,d0        */
    *p++ = 0x67F4;                                      /* beq.s  busy         */
    *p++ = 0x4E75;                                      /* rts                 */

    return ttRun(c);
}

static uint32_t ttBlitLinesFor(int row, uint32_t width){
    uint32_t perLine = ttBlitLineOverhead[row] + (width * ttBlitRows[row].refMilli) / 1000;
    uint32_t lines = TT_TARGET_CLOCKS / perLine;

    if(lines > 60000){
        lines = 60000;
    }
    if(lines < 1){
        lines = 1;
    }
    return lines;
}

/* Two widths, and the slope between them: the per-line and per-blit
 * overheads are the same at both widths and drop out, leaving the
 * cost of a pixel alone. */
int32_t ttMeasureBlit(ttContext *c, int row){
    uint32_t wideLines = ttBlitLinesFor(row, TT_BLIT_WIDE);
    uint32_t narrowLines = ttBlitLinesFor(row, TT_BLIT_NARROW);
    int32_t wide = (ttRunBlit(c, row, TT_BLIT_WIDE, wideLines) * 1000) / (int32_t)wideLines;
    int32_t narrow = (ttRunBlit(c, row, TT_BLIT_NARROW, narrowLines) * 1000) / (int32_t)narrowLines;
    int32_t milli = (wide - narrow) / (TT_BLIT_WIDE - TT_BLIT_NARROW);

    return (milli < 0) ? 0 : milli;
}
