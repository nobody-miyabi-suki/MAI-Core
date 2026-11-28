# GIF playback notes

MAI Core v2.6 reads standard GIF87a/GIF89a files from `/media/gifs` using the AnimatedGIF decoder pinned to a post-fix upstream commit.

- Maximum canvas: 128×160 pixels.
- Keep the original `.gif` extension.
- The decoder uses the per-frame delay embedded in the GIF, with a 20 ms minimum to avoid pathological zero-delay animation loops. It uses RAW palette indexes plus an RGB565 compositor rather than the library COOKED path, so the display canvas can preserve colors across local palette changes.
- The firmware decodes raw palette indexes and composes transparency into a persistent RGB565 canvas. It implements disposal methods 2 (restore to background) and 3 (restore to previous) with a reusable save buffer, then sends only the dirty rectangle to the ST7735.
- Turbo LZW decoding is used only when free heap can cover the extra dictionary/canvas memory and preserve a 64 KiB reserve; otherwise normal decoding is used. Upstream documentation reports up to 30× faster decoding on some targets and images; no benchmark has yet been made on this board.
- GIFs larger than the display are rejected rather than allocating an unexpectedly large canvas.
- Legacy MAI `.bin` animations remain supported as sequential 128×160 RGB565 frames at 40 ms per frame.

The standard GIF decoder supports palette-based GIFs, transparency, interlacing, and the common disposal methods 0–3 in the MAI RGB565 compositor. Some unusual or malformed GIF encodings may still fail; check the serial log for decoder error codes.
