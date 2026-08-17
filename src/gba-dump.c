/* gba-dump: gba-walk plus raw memory snapshots (VRAM/palette/IO/EWRAM/IWRAM).
 *
 * Same step grammar as gba-walk, plus:
 *   dump:<name>   writes <name>.vram.bin, <name>.pal.bin, <name>.io.bin,
 *                 <name>.ewram.bin, <name>.iwram.bin to OUTDIR.
 *
 * usage: gba-dump ROM OUTDIR STEP [STEP ...]
 */
#include <mgba/core/core.h>
#include <mgba/core/config.h>
#include <mgba/core/log.h>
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

static void dumpRange(struct mCore* core, const char* outdir, const char* name, const char* suffix, uint32_t start, uint32_t end) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s.%s.bin", outdir, name, suffix);
    FILE* f = fopen(path, "wb");
    for (uint32_t addr = start; addr < end; addr += 2) {
        uint16_t v = (uint16_t) core->busRead16(core, addr);
        fwrite(&v, 2, 1, f);
    }
    fclose(f);
}

int main(int argc, char** argv) {
    if (argc < 4) {
        fprintf(stderr, "usage: gba-dump ROM OUTDIR STEP [STEP ...]\n");
        return 1;
    }
    mLogSetDefaultLogger(&quietLogger);

    const char* rom_path = argv[1];
    const char* outdir = argv[2];

    struct mCore* core = mCoreFind(rom_path);
    if (!core) { fprintf(stderr, "failed to find a core for %s\n", rom_path); return 1; }
    mCoreInitConfig(core, NULL);
    core->init(core);
    if (!mCoreLoadFile(core, rom_path)) { fprintf(stderr, "failed to load ROM\n"); return 1; }

    unsigned width, height;
    core->desiredVideoDimensions(core, &width, &height);
    color_t* buffer = calloc(width * height, sizeof(color_t));
    core->setVideoBuffer(core, buffer, width);
    core->reset(core);

    long total_frames = 0;
    for (int i = 3; i < argc; i++) {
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
        } else if (!strcmp(kind, "dump")) {
            char* name = strtok(NULL, ":");
            dumpRange(core, outdir, name, "vram", 0x06000000, 0x06018000);
            dumpRange(core, outdir, name, "pal", 0x05000000, 0x05000400);
            dumpRange(core, outdir, name, "io", 0x04000000, 0x04000100);
            dumpRange(core, outdir, name, "ewram", 0x02000000, 0x02040000);
            dumpRange(core, outdir, name, "iwram", 0x03000000, 0x03008000);
            fprintf(stderr, "dumped VRAM/palette/IO/EWRAM/IWRAM at frame %ld to %s/%s.*\n", total_frames, outdir, name);
        } else {
            fprintf(stderr, "unknown step kind %s\n", kind);
            return 1;
        }
        free(step);
    }
    fprintf(stderr, "done, total_frames=%ld\n", total_frames);
    return 0;
}
