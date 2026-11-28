# Renderer checks

From the repository root, build and run the offscreen text benchmark:

```sh
cc -O2 -ffunction-sections -fdata-sections $(pkg-config --cflags freetype2 libpng) \
  tests/bench_text.c c/proto/*-protocol.c -Wl,--gc-sections -Wl,--wrap=FT_Load_Glyph \
  $(pkg-config --libs freetype2 libpng wayland-client xkbcommon) -lm -o /tmp/bar-bench-text
/tmp/bar-bench-text
```

Compare CPU time, glyph loads, and the pixel checksum on the same machine and fonts. The workload includes clipping, ellipsis, alignment, Unicode, changing titles, and mixed font faces and sizes. This measures local rendering, not Wayland or compositor CPU.
