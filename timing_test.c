#include "./timing_test.h"

#include "./main.h"
#include "./text_engine.h"

/* Result rows are right-aligned columns in a fixed-width font, so
 * every row is padded to the same length and each text box can be
 * created at its final size. */
#define TT_NAME_CHARS   17
#define TT_VALUE_CHARS  8
#define TT_DIFF_CHARS   6
#define TT_ROW_CHARS    (TT_NAME_CHARS + 2 * TT_VALUE_CHARS + TT_DIFF_CHARS + 6)

/* A real console reads a little above the quiet-bus reference because
 * the Object Processor still walks the (empty) display list while the
 * test runs, and two consoles differ by a few percent between
 * themselves. */
#define TT_TOLERANCE_PERCENT 5

#define TT_TEXT_X       16
#define TT_TEXT_Y       10
#define TT_LINE_STEP    10

enum {
    TT_LINE_TITLE = 0,
    TT_LINE_CPU_HEAD,
    TT_LINE_CPU_FIRST,
    TT_LINE_BLIT_HEAD = TT_LINE_CPU_FIRST + TT_CPU_ROWS,
    TT_LINE_BLIT_FIRST,
    TT_LINE_TIMEBASE = TT_LINE_BLIT_FIRST + TT_BLIT_ROWS + 1,
    TT_LINE_CREDIT1,
    TT_LINE_CREDIT2,
    TT_LINE_KEYS,
    TT_LINES
};

static int ttAppendStr(char *out, int pos, const char *s){
    while(*s != '\0'){
        out[pos++] = *s++;
    }
    return pos;
}

static int ttPadTo(char *out, int pos, int column){
    while(pos < column){
        out[pos++] = ' ';
    }
    return pos;
}

static int ttAppendRight(char *out, int pos, const char *s, int width){
    int len = (int)strlen(s);

    pos = ttPadTo(out, pos, pos + width - len);
    return ttAppendStr(out, pos, s);
}

static int ttAppendUnsigned(char *out, int pos, uint32_t value, int minDigits){
    char digits[10];
    int n = 0;

    do {
        digits[n++] = (char)('0' + (value % 10));
        value /= 10;
    } while(value != 0 && n < (int)sizeof(digits));
    while(n < minDigits){
        digits[n++] = '0';
    }
    while(n-- > 0){
        out[pos++] = digits[n];
    }
    return pos;
}

/* milli is in 1/1000 clock; decimals is 1 or 2. */
static void ttFormatClocks(char *out, int32_t milli, int decimals){
    uint32_t scale = (decimals == 1) ? 10 : 100;
    uint32_t scaled = ((uint32_t)milli + 500 / scale) / (1000 / scale);
    int n;

    n = ttAppendUnsigned(out, 0, scaled / scale, 1);
    out[n++] = '.';
    n = ttAppendUnsigned(out, n, scaled % scale, decimals);
    out[n] = '\0';
}

/* Builds "name  measured  reference  diff%  verdict" and returns the
 * colour for the line. measured < 0 means "not measured". */
static int ttFormatRow(char *out, const ttRowInfo *info, int32_t measured, int decimals){
    char field[16];
    int32_t ref = (int32_t)info->refMilli;
    int32_t delta;
    int32_t percent;
    int color = WHITE;
    int n = 0;
    int f;

    n = ttAppendStr(out, n, info->name);
    n = ttPadTo(out, n, TT_NAME_CHARS);

    if(measured < 0){
        n = ttAppendRight(out, n, "--", TT_VALUE_CHARS);
    } else {
        ttFormatClocks(field, measured, decimals);
        n = ttAppendRight(out, n, field, TT_VALUE_CHARS);
    }

    ttFormatClocks(field, ref, decimals);
    n = ttAppendRight(out, n, field, TT_VALUE_CHARS);

    if(measured >= 0){
        delta = measured - ref;
        percent = (delta * 100 + ((delta < 0) ? -ref / 2 : ref / 2)) / ref;
        if(percent > 999){
            percent = 999;
        }
        f = 0;
        field[f++] = (percent < 0) ? '-' : '+';
        f = ttAppendUnsigned(field, f, (uint32_t)((percent < 0) ? -percent : percent), 1);
        field[f++] = '%';
        field[f] = '\0';
        n = ttAppendRight(out, n, field, TT_DIFF_CHARS);

        if(delta < 0){
            delta = -delta;
        }
        if(delta * 100 <= ref * TT_TOLERANCE_PERCENT){
            n = ttAppendStr(out, n, "  OK");
            color = GREEN;
        } else {
            n = ttAppendStr(out, n, "  DIFF");
            color = RED;
        }
    }

    n = ttPadTo(out, n, TT_ROW_CHARS);
    out[n] = '\0';
    return color;
}

static void ttFormatHeader(char *out, const char *label){
    int n = 0;

    n = ttAppendStr(out, n, label);
    n = ttPadTo(out, n, TT_NAME_CHARS);
    n = ttAppendRight(out, n, "MEAS", TT_VALUE_CHARS);
    n = ttAppendRight(out, n, "REF", TT_VALUE_CHARS);
    n = ttAppendRight(out, n, "DIFF", TT_DIFF_CHARS);
    out[n] = '\0';
}

static void ttFormatTimebase(char *out, const ttContext *ctx, int usable){
    int n = 0;

    if(!usable){
        n = ttAppendStr(out, n, "Cannot measure: VC is not counting");
    } else {
        n = ttAppendStr(out, n, "Clock: VC, ");
        n = ttAppendUnsigned(out, n, ctx->frameHalfLines, 1);
        n = ttAppendStr(out, n, " half-lines x ");
        n = ttAppendUnsigned(out, n, ctx->halfLineClocks, 1);
        n = ttAppendStr(out, n, " clocks");
    }
    n = ttPadTo(out, n, TT_ROW_CHARS);
    out[n] = '\0';
}

void TimingTest(void){
    int exit_test = 0;
    int needMeasure = 1;
    int usable = 0;
    int color;
    int i;
    int32_t milli;
    uint16_t *code;
    uint8_t *data;
    ttContext ctx;
    textBox *tb[TT_LINES];
    char line[TT_ROW_CHARS + 1];

    code = malloc(sizeof(uint16_t) * TT_CODE_WORDS);
    data = malloc(TT_DATA_BYTES);

    for(i = 0; i < TT_LINES; i++){
        tb[i] = NULL;
    }

    /* The initial strings are also the worst-case lengths: every
     * later update of a row goes through the same padded formatters. */
    tb[TT_LINE_TITLE] = newTextBox("TIMING TEST (THIS SYSTEM VS REAL CONSOLE)",
                                   320, 9, mainFont, 0, settings->d,
                                   TT_TEXT_X, TT_TEXT_Y + settings->PALOffset, 13, 1);
    updateLine(settings, mainFont, tb[TT_LINE_TITLE], NULL, 999999, 999999, GREEN);

    ttFormatHeader(line, "68000 (CLK/INSTR)");
    tb[TT_LINE_CPU_HEAD] = newTextBox(line, 320, 9, mainFont, 0, settings->d,
                                      TT_TEXT_X, TT_TEXT_Y + TT_LINE_CPU_HEAD * TT_LINE_STEP + settings->PALOffset, 13, 1);
    updateLine(settings, mainFont, tb[TT_LINE_CPU_HEAD], NULL, 999999, 999999, GREY);

    for(i = 0; i < TT_CPU_ROWS; i++){
        ttFormatRow(line, &ttCpuRows[i], -1, 1);
        tb[TT_LINE_CPU_FIRST + i] = newTextBox(line, 320, 9, mainFont, 0, settings->d,
                                               TT_TEXT_X, TT_TEXT_Y + (TT_LINE_CPU_FIRST + i) * TT_LINE_STEP + settings->PALOffset, 13, 1);
    }

    ttFormatHeader(line, "BLIT (CLK/PIXEL)");
    tb[TT_LINE_BLIT_HEAD] = newTextBox(line, 320, 9, mainFont, 0, settings->d,
                                       TT_TEXT_X, TT_TEXT_Y + TT_LINE_BLIT_HEAD * TT_LINE_STEP + settings->PALOffset, 13, 1);
    updateLine(settings, mainFont, tb[TT_LINE_BLIT_HEAD], NULL, 999999, 999999, GREY);

    for(i = 0; i < TT_BLIT_ROWS; i++){
        ttFormatRow(line, &ttBlitRows[i], -1, 2);
        tb[TT_LINE_BLIT_FIRST + i] = newTextBox(line, 320, 9, mainFont, 0, settings->d,
                                                TT_TEXT_X, TT_TEXT_Y + (TT_LINE_BLIT_FIRST + i) * TT_LINE_STEP + settings->PALOffset, 13, 1);
    }

    ttFormatTimebase(line, &ctx, 0);
    tb[TT_LINE_TIMEBASE] = newTextBox(line, 320, 9, mainFont, 0, settings->d,
                                      TT_TEXT_X, TT_TEXT_Y + TT_LINE_TIMEBASE * TT_LINE_STEP + settings->PALOffset, 13, 1);

    tb[TT_LINE_CREDIT1] = newTextBox("REF: Budfolk's Atari Jaguar Almanac,",
                                     320, 9, mainFont, 0, settings->d,
                                     TT_TEXT_X, TT_TEXT_Y + TT_LINE_CREDIT1 * TT_LINE_STEP + settings->PALOffset, 13, 1);
    updateLine(settings, mainFont, tb[TT_LINE_CREDIT1], NULL, 999999, 999999, GREY);

    tb[TT_LINE_CREDIT2] = newTextBox("atari-jaguar.com, CC BY 4.0 (quiet bus)",
                                     320, 9, mainFont, 0, settings->d,
                                     TT_TEXT_X, TT_TEXT_Y + TT_LINE_CREDIT2 * TT_LINE_STEP + settings->PALOffset, 13, 1);
    updateLine(settings, mainFont, tb[TT_LINE_CREDIT2], NULL, 999999, 999999, GREY);

    tb[TT_LINE_KEYS] = newTextBox("A: AGAIN   DOWN+OPTION: HELP   OPTION: EXIT",
                                  320, 9, mainFont, 0, settings->d,
                                  TT_TEXT_X, TT_TEXT_Y + TT_LINE_KEYS * TT_LINE_STEP + settings->PALOffset, 13, 1);
    updateLine(settings, mainFont, tb[TT_LINE_KEYS], NULL, 999999, 999999, GREY);

    while(!exit_test){

        if(needMeasure){
            needMeasure = 0;

            /* Everything the Object Processor draws steals bus time
             * from the 68000 and the blitter, and the reference is a
             * quiet bus, so the screen stays blank while measuring.
             * Two frames let the emptied display list take effect. */
            hide_or_show_display_layer_range(settings->d, 0, 0, 15);
            vsync();
            vsync();

            usable = (code != NULL && data != NULL) && ttInit(&ctx, code, data);

            for(i = 0; i < TT_CPU_ROWS; i++){
                milli = usable ? ttMeasureCpu(&ctx, i) : -1;
                color = ttFormatRow(line, &ttCpuRows[i], milli, 1);
                updateLine(settings, mainFont, tb[TT_LINE_CPU_FIRST + i], line, 999999, 999999, color);
            }
            for(i = 0; i < TT_BLIT_ROWS; i++){
                milli = usable ? ttMeasureBlit(&ctx, i) : -1;
                color = ttFormatRow(line, &ttBlitRows[i], milli, 2);
                updateLine(settings, mainFont, tb[TT_LINE_BLIT_FIRST + i], line, 999999, 999999, color);
            }

            ttFormatTimebase(line, &ctx, usable);
            updateLine(settings, mainFont, tb[TT_LINE_TIMEBASE], line, 999999, 999999, usable ? GREY : RED);

            hide_or_show_display_layer_range(settings->d, 1, 3, 15);
        }

        read_joypad_state(settings->j_state);
        settings->joy1 = settings->j_state->j1;
        vsync();

        if((settings->joy1 & 0xFFFFFF) == 0){
            settings->controllerLock = 0;
        }

        if(((settings->joy1 & JOYPAD_DOWN) && (settings->joy1 & JOYPAD_OPTION))
                && settings->controllerLock == 0){
            settings->controllerLock = 1;
            DrawHelp(HELP_TIMING_TEST);
        }

        if((settings->joy1 & JOYPAD_A) && settings->controllerLock == 0){
            settings->controllerLock = 1;
            needMeasure = 1;
        }

        if((settings->joy1 & JOYPAD_OPTION) && settings->controllerLock == 0){
            settings->controllerLock = 1;
            exit_test = 1;
        }
    }

    hide_or_show_display_layer_range(settings->d, 0, 3, 15);

    for(i = TT_LINES - 1; i >= 0; i--){
        if(tb[i] != NULL){
            tb[i] = freeTextBox(tb[i]);
        }
    }

    free(data);
    free(code);
}
