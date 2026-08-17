/* gba-trace: single-instruction-level ARM/Thumb execution tracer for mGBA.
 *
 * Built for reverse-engineering runtime bugs (e.g. a renderer that silently
 * truncates a value) where static disassembly alone can't tell you which
 * code path actually executes. Steps the CPU one instruction at a time and
 * logs whenever execution reaches a watched PC, or whenever a general
 * register takes on a watched value.
 *
 * Register-value watches are inherently noisy: any loop counter that
 * happens to sweep through your target's numeric range will "hit". Prefer
 * watch-pc once you have a real address; use watch-value for the initial
 * "where does this value even show up" sweep, then narrow down.
 *
 * usage:
 *   gba-trace ROM OUTDIR [options] STEP [STEP ...]
 *
 * options (repeatable where noted):
 *   --watch-pc=ADDR[:LABEL]     log + capture when PC == ADDR (repeatable)
 *   --watch-value=HEXVAL        log when r0-r12 becomes HEXVAL (repeatable)
 *   --capture-bytes=N           bytes of code to dump around a watch-pc hit
 *                                (default 128, split ~40/60 before/after PC)
 *   --capture-limit=N           max captures per watch-pc address (default 2)
 *
 * STEP := "run:<frames>" | "press:<KEY>:<holdFrames>" | "snap:<name>"
 *       | "trace:<maxInstructions>" | "mark:<name>"
 *
 * Notes on ARM pipeline PC readback: reading r15 mid-instruction returns
 * the executing instruction's address + 8 in ARM state, +4 in Thumb state
 * (classic 3-stage-pipeline artifact). --watch-pc compares against the raw
 * r15 value (so if you got ADDR from a disassembler, that's what you want),
 * but capture windows are centered on the corrected real instruction
 * address.
 */
#include <mgba/core/core.h>
#include <mgba/core/config.h>
#include <mgba/core/log.h>
#include <mgba/internal/arm/arm.h>
#include <mgba-util/vfs.h>
#include <mgba-util/png-io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>

static void quietLog(struct mLogger* logger, int category, enum mLogLevel level, const char* format, va_list args) {
    (void) logger; (void) category; (void) level; (void) format; (void) args;
}
static struct mLogger quietLogger = { .log = quietLog, .filter = NULL };

static int key_value(const char* name) {
    if (!strcmp(name, "A")) return 0;
    if (!strcmp(name, "B")) return 1;
    if (!strcmp(name, "SELECT")) return 2;
    if (!strcmp(name, "START")) return 3;
    if (!strcmp(name, "RIGHT")) return 4;
    if (!strcmp(name, "LEFT")) return 5;
    if (!strcmp(name, "UP")) return 6;
    if (!strcmp(name, "DOWN")) return 7;
    if (!strcmp(name, "R")) return 8;
    if (!strcmp(name, "L")) return 9;
    fprintf(stderr, "unknown key %s\n", name);
    exit(1);
}

#define MAX_WATCH_PC 32
#define MAX_WATCH_VAL 32

static uint32_t g_watchPc[MAX_WATCH_PC];
static char g_watchPcLabel[MAX_WATCH_PC][64];
static int g_watchPcCount = 0;
static int g_watchPcCaptures[MAX_WATCH_PC];

static uint32_t g_watchVal[MAX_WATCH_VAL];
static int g_watchValCount = 0;

static uint32_t g_captureBytes = 128;
static int g_captureLimit = 2;

static FILE* g_log;
static struct mCore* g_core;

static void captureAround(uint32_t rawPc, int thumb) {
    uint32_t realpc = rawPc - (thumb ? 4 : 8);
    uint32_t before = g_captureBytes * 2 / 5;
    uint32_t start = realpc >= before ? realpc - before : 0;
    uint32_t end = start + g_captureBytes;
    fprintf(g_log, "  code around real-pc=0x%08x (raw r15=0x%08x, %s): ", realpc, rawPc, thumb ? "THUMB" : "ARM");
    for (uint32_t a = start; a < end; a += 2) {
        uint16_t hw = (uint16_t) g_core->busRead16(g_core, a);
        fprintf(g_log, "%02x%02x ", hw & 0xff, (hw >> 8) & 0xff);
    }
    fprintf(g_log, "\n");
}

int main(int argc, char** argv) {
    if (argc < 4) {
        fprintf(stderr,
            "usage: gba-trace ROM OUTDIR [--watch-pc=ADDR[:LABEL]] [--watch-value=HEX] "
            "[--capture-bytes=N] [--capture-limit=N] STEP [STEP ...]\n");
        return 1;
    }
    mLogSetDefaultLogger(&quietLogger);

    const char* rom_path = argv[1];
    const char* outdir = argv[2];

    int argi = 3;
    for (; argi < argc; argi++) {
        if (!strncmp(argv[argi], "--watch-pc=", 11)) {
            char* spec = strdup(argv[argi] + 11);
            char* addrStr = strtok(spec, ":");
            char* label = strtok(NULL, ":");
            g_watchPc[g_watchPcCount] = (uint32_t) strtoul(addrStr, NULL, 16);
            snprintf(g_watchPcLabel[g_watchPcCount], sizeof(g_watchPcLabel[0]), "%s", label ? label : "watch");
            g_watchPcCount++;
            free(spec);
        } else if (!strncmp(argv[argi], "--watch-value=", 14)) {
            g_watchVal[g_watchValCount++] = (uint32_t) strtoul(argv[argi] + 14, NULL, 16);
        } else if (!strncmp(argv[argi], "--capture-bytes=", 16)) {
            g_captureBytes = (uint32_t) atol(argv[argi] + 16);
        } else if (!strncmp(argv[argi], "--capture-limit=", 16)) {
            g_captureLimit = atoi(argv[argi] + 16);
        } else {
            break;
        }
    }

    char logpath[1024];
    snprintf(logpath, sizeof(logpath), "%s/trace.log", outdir);
    g_log = fopen(logpath, "w");

    struct mCore* core = mCoreFind(rom_path);
    if (!core) { fprintf(stderr, "failed to find a core for %s\n", rom_path); return 1; }
    g_core = core;
    mCoreInitConfig(core, NULL);
    core->init(core);
    if (!mCoreLoadFile(core, rom_path)) { fprintf(stderr, "failed to load ROM\n"); return 1; }

    unsigned width, height;
    core->desiredVideoDimensions(core, &width, &height);
    color_t* buffer = calloc(width * height, sizeof(color_t));
    core->setVideoBuffer(core, buffer, width);
    core->reset(core);

    struct ARMCore* cpu = (struct ARMCore*) core->cpu;
    long total_frames = 0;

    for (int i = argi; i < argc; i++) {
        char* step = strdup(argv[i]);
        char* kind = strtok(step, ":");
        if (!strcmp(kind, "run")) {
            int frames = atoi(strtok(NULL, ":"));
            for (int f = 0; f < frames; f++) core->runFrame(core);
            total_frames += frames;
        } else if (!strcmp(kind, "press")) {
            char* key = strtok(NULL, ":");
            int hold = atoi(strtok(NULL, ":"));
            uint32_t mask = 1u << key_value(key);
            core->setKeys(core, mask);
            for (int f = 0; f < hold; f++) core->runFrame(core);
            core->clearKeys(core, mask);
            for (int f = 0; f < 10; f++) core->runFrame(core);
            total_frames += hold + 10;
        } else if (!strcmp(kind, "snap")) {
            char* name = strtok(NULL, ":");
            char path[1024];
            snprintf(path, sizeof(path), "%s/%s.png", outdir, name);
            struct VFile* out = VFileOpen(path, O_WRONLY | O_CREAT | O_TRUNC);
            png_structp png = PNGWriteOpen(out);
            png_infop info = PNGWriteHeader(png, width, height);
            PNGWritePixels(png, width, height, width, buffer);
            PNGWriteClose(png, info);
            out->close(out);
            fprintf(stderr, "snapshot %s at frame %ld\n", path, total_frames);
        } else if (!strcmp(kind, "mark")) {
            char* name = strtok(NULL, ":");
            fprintf(g_log, "==== MARK %s (frame %ld) ====\n", name, total_frames);
            fflush(g_log);
        } else if (!strcmp(kind, "trace")) {
            long maxinsn = atol(strtok(NULL, ":"));
            uint32_t lastpc = 0xffffffffu;
            uint32_t lastval[16] = {0};
            for (long n = 0; n < maxinsn; n++) {
                core->step(core);
                uint32_t pc = cpu->gprs[15];
                if (pc != lastpc) {
                    for (int w = 0; w < g_watchPcCount; w++) {
                        if (pc == g_watchPc[w]) {
                            fprintf(g_log, "[%s] insn=%ld pc=0x%08x lr=0x%08x r0=0x%08x r1=0x%08x r2=0x%08x r3=0x%08x r4=0x%08x sp=0x%08x\n",
                                g_watchPcLabel[w], n, pc, cpu->gprs[14], cpu->gprs[0], cpu->gprs[1], cpu->gprs[2], cpu->gprs[3], cpu->gprs[4], cpu->gprs[13]);
                            if (g_watchPcCaptures[w] < g_captureLimit) {
                                g_watchPcCaptures[w]++;
                                captureAround(pc, cpu->executionMode == MODE_THUMB);
                            }
                            fflush(g_log);
                        }
                    }
                    lastpc = pc;
                }
                for (int r = 0; r < 13; r++) {
                    uint32_t v = (uint32_t) cpu->gprs[r];
                    if (v == lastval[r]) continue;
                    lastval[r] = v;
                    for (int t = 0; t < g_watchValCount; t++) {
                        if (v == g_watchVal[t]) {
                            fprintf(g_log, "[VAL] insn=%ld pc=0x%08x r%d=0x%08x lr=0x%08x\n", n, pc, r, v, cpu->gprs[14]);
                            break;
                        }
                    }
                }
            }
            fflush(g_log);
            fprintf(stderr, "trace done: %ld instructions\n", maxinsn);
        } else {
            fprintf(stderr, "unknown step kind %s\n", kind);
            return 1;
        }
        free(step);
    }
    fprintf(stderr, "done, total_frames=%ld\n", total_frames);
    fclose(g_log);
    return 0;
}
