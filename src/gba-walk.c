/* gba-walk: headless mGBA input automation + screenshot capture.
 *
 * Runs a sequence of button-press / frame-advance / screenshot steps against
 * a ROM with no window, no audio, and no verbose internal logging. Useful for
 * scripting a route to a specific game state before handing off to gba-dump
 * or gba-trace.
 *
 * usage: gba-walk ROM OUTDIR STEP [STEP ...]
 * STEP := "run:<frames>" | "press:<KEY>:<holdFrames>" | "snap:<name>"
 * KEY  := A | B | SELECT | START | RIGHT | LEFT | UP | DOWN | R | L
 */
#include <mgba/core/core.h>
#include <mgba/core/config.h>
#include <mgba/core/log.h>
#include <mgba/core/serialize.h>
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

int main(int argc, char** argv) {
    if (argc < 4) {
        fprintf(stderr, "usage: gba-walk ROM OUTDIR STEP [STEP ...]\n");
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
    mCoreAutoloadSave(core);

    unsigned width, height;
    core->desiredVideoDimensions(core, &width, &height);
    color_t* buffer = calloc(width * height, sizeof(color_t));
    core->setVideoBuffer(core, buffer, width);
    core->reset(core);

    long total_frames = 0;
    for (int i = 3; i < argc; i++) {
        fprintf(stderr, "[progress] arg %d/%d: %s (frames so far: %ld)\n", i, argc, argv[i], total_frames);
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
        } else if (!strcmp(kind, "savestate")) {
            char* name = strtok(NULL, ":");
            char path[1024];
            snprintf(path, sizeof(path), "%s/%s.ss", outdir, name);
            struct VFile* vf = VFileOpen(path, O_RDWR | O_CREAT | O_TRUNC);
            bool ok = mCoreSaveStateNamed(core, vf, SAVESTATE_SAVEDATA);
            vf->close(vf);
            fprintf(stderr, "savestate %s (%s) at frame %ld\n", path, ok ? "ok" : "FAILED", total_frames);
        } else if (!strcmp(kind, "loadstate")) {
            char* name = strtok(NULL, ":");
            char path[1024];
            snprintf(path, sizeof(path), "%s/%s.ss", outdir, name);
            struct VFile* vf = VFileOpen(path, O_RDONLY);
            bool ok = mCoreLoadStateNamed(core, vf, SAVESTATE_SAVEDATA);
            vf->close(vf);
            fprintf(stderr, "loadstate %s (%s) at frame %ld\n", path, ok ? "ok" : "FAILED", total_frames);
        } else {
            fprintf(stderr, "unknown step kind %s\n", kind);
            return 1;
        }
        free(step);
    }
    fprintf(stderr, "done, total_frames=%ld\n", total_frames);
    return 0;
}
