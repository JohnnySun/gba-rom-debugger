# gba-rom-debugger

Small, single-purpose command-line tools built on top of [mGBA](https://mgba.io)'s
C API for headless, scriptable GBA ROM reverse engineering: automate input,
capture screenshots and raw memory, and single-step trace execution to find
the actual code path behind a runtime bug — without a GUI, without manual
emulator interaction, and in a form an agent (or a CI job) can drive directly.

Built while tracking down a real-hardware text-rendering bug in a GBA
fan-translation project, where static disassembly alone couldn't tell which
of several candidate code paths actually executed at runtime. Kept as a
standalone tool because this kind of deep ROM debugging tends to come up
again on unrelated GBA projects.

For interactive, protocol-level debugging (breakpoints, watchpoints, live
register/memory reads over GDB Remote Serial Protocol), see mGBA's own `-g`
GDB stub instead — these tools are for the parts that workflow doesn't cover
well: scripted input sequences, bulk memory dumps, and instruction-level
tracing through dynamically-loaded or self-modifying-adjacent code that a
one-shot GDB read can't see live.

## Tools

All three share a `ROM OUTDIR STEP [STEP ...]` argument convention. Every
output path is written as `OUTDIR/<name>.<ext>` — pass bare names to `snap:`,
`dump:`, `savestate:`, `loadstate:`, not full paths.

### gba-walk

Headless input automation + screenshot capture. No window, no audio, no
verbose internal logging. Useful for scripting a route to a specific game
state before handing off to `gba-dump` or `gba-trace`.

```
gba-walk ROM OUTDIR STEP [STEP ...]

STEP := "run:<frames>"
      | "press:<KEY>:<holdFrames>"
      | "snap:<name>"
      | "savestate:<name>"
      | "loadstate:<name>"
KEY  := A | B | SELECT | START | RIGHT | LEFT | UP | DOWN | R | L
```

### gba-dump

`gba-walk` plus raw memory snapshots.

```
gba-dump ROM OUTDIR STEP [STEP ...]

STEP := <all gba-walk steps>
      | "dump:<name>"   writes <name>.vram.bin, <name>.pal.bin, <name>.io.bin,
                         <name>.ewram.bin, <name>.iwram.bin
```

### gba-trace

Single-instruction-level ARM/Thumb execution tracer. Steps the CPU one
instruction at a time and logs whenever execution reaches a watched PC, or
whenever a general register takes on a watched value.

```
gba-trace ROM OUTDIR [options] STEP [STEP ...]

options (repeatable where noted):
  --watch-pc=ADDR[:LABEL]   log + capture when PC == ADDR (repeatable)
  --watch-value=HEXVAL      log when r0-r12 becomes HEXVAL (repeatable)
  --capture-bytes=N         bytes of code to dump around a watch-pc hit
                             (default 128, split ~40/60 before/after PC)
  --capture-limit=N         max captures per watch-pc address (default 2)

STEP := "run:<frames>" | "press:<KEY>:<holdFrames>" | "snap:<name>"
      | "trace:<maxInstructions>" | "mark:<name>"
```

Register-value watches are inherently noisy: any loop counter that happens
to sweep through your target's numeric range will "hit". Prefer `watch-pc`
once you have a real address; use `watch-value` for the initial "where does
this value even show up" sweep, then narrow down.

Note on ARM pipeline PC readback: reading r15 mid-instruction returns the
executing instruction's address + 8 in ARM state, +4 in Thumb state (classic
3-stage-pipeline artifact). `--watch-pc` compares against the raw r15 value
(so if you got ADDR from a disassembler, that's what you want), but capture
windows are centered on the corrected real instruction address.

## Build

Requires mGBA's C library and headers, and libpng, both installed where
`pkg-config`/`brew --prefix` can find them (on macOS: `brew install mgba
libpng`; mGBA must be built with `-DUSE_DEBUGGERS=ON` for the ARM decoder
headers `gba-trace` links against).

```sh
make
```

Override `MGBA_PREFIX` / `LIBPNG_PREFIX` if your install lives elsewhere.
Binaries land in `bin/`.

## Notes from the field

- **Dynamically-loaded / self-modifying-adjacent code**: some engines copy
  small routines into a reused scratch RAM region right before jumping to
  them, then overwrite that region again almost immediately. A naive
  same-instant memory snapshot can read empty or garbage bytes even when
  execution genuinely passed through there. Prefer reaching the point of
  interest via a breakpoint (mGBA's GDB stub) or `gba-trace`'s `trace:`
  stepping, then read memory *while still stopped*, rather than polling from
  outside.
- **GDB stub port**: some mGBA builds hardcode the GDB stub's listen port at
  compile time; a runtime `-C ports.qt.gdbPort=N`-style flag may be silently
  ignored on the headless/CLI path. Verify the actual listening port
  (`lsof -i :PORT`) rather than assuming a CLI flag took effect.
- **Savestate round-trips**: `mCoreSaveStateNamed`/`mCoreLoadStateNamed` open
  their target file internally with `MAP_WRITE`, which needs a read+write
  file descriptor — opening with `O_WRONLY` makes the save silently produce
  a black-screen state on load. Open with `O_RDWR`.
- **One GDB client per emulator lifetime**: some mGBA versions don't cleanly
  accept a second GDB connection after the first client disconnects. Budget
  for killing and relaunching the emulator process between separate
  debugging scripts rather than reusing one long-lived session.

## License

MIT. See `LICENSE`.
