MGBA_PREFIX ?= $(shell brew --prefix mgba 2>/dev/null || echo /opt/homebrew/opt/mgba)
LIBPNG_PREFIX ?= $(shell brew --prefix libpng 2>/dev/null || echo /opt/homebrew/opt/libpng)

CFLAGS := -DUSE_PNG -DUSE_DEBUGGERS -I$(MGBA_PREFIX)/include -I$(LIBPNG_PREFIX)/include
LDFLAGS := -L$(MGBA_PREFIX)/lib -L$(LIBPNG_PREFIX)/lib -lmgba -lpng

BIN := bin
SRC := src
TOOLS := gba-walk gba-dump gba-trace

all: $(addprefix $(BIN)/,$(TOOLS))

$(BIN)/%: $(SRC)/%.c | $(BIN)
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS)

$(BIN):
	mkdir -p $(BIN)

clean:
	rm -rf $(BIN)

.PHONY: all clean
