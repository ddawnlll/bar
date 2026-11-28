CC ?= cc
PKGS = freetype2 libpng wayland-client xkbcommon
CFLAGS ?= -O2

.PHONY: all release test install clean

all:
	goose build bar.goose

release:
	@tmp=$$(mktemp /tmp/bar-cc.XXXXXX); \
	printf '#!/bin/sh\nis_link=1\nfor a in "$$@"; do [ "$$a" = "-c" ] && is_link=0; done\nif [ "$$is_link" = 1 ]; then\n  exec %s -Os -ffunction-sections -fdata-sections -fno-unwind-tables -fno-asynchronous-unwind-tables -Wl,--gc-sections -Wl,--as-needed -s "$$@"\nelse\n  exec %s -Os -ffunction-sections -fdata-sections -fno-unwind-tables -fno-asynchronous-unwind-tables "$$@"\nfi\n' "$(CC)" "$(CC)" > "$$tmp" && \
	chmod +x "$$tmp" && \
	GOOSE_CC="$$tmp" goose build bar.goose; \
	rc=$$?; rm -f "$$tmp"; exit $$rc

test:
	@t1=$$(mktemp /tmp/bar-redraw.XXXXXX); t2=$$(mktemp /tmp/bar-bench.XXXXXX); \
	$(CC) $(CFLAGS) -ffunction-sections -fdata-sections $$(pkg-config --cflags freetype2 libpng) tests/wl_redraw.c -Wl,--gc-sections -o "$$t1" && "$$t1"; \
	$(CC) $(CFLAGS) -ffunction-sections -fdata-sections $$(pkg-config --cflags freetype2 libpng) tests/bench_text.c c/proto/*-protocol.c -Wl,--gc-sections -Wl,--wrap=FT_Load_Glyph $$(pkg-config --libs $(PKGS)) -lm -o "$$t2" && "$$t2"; \
	rm -f "$$t1" "$$t2"

install: release
	install -Dm755 bar ~/.local/bin/bar

clean:
	rm -f bar
