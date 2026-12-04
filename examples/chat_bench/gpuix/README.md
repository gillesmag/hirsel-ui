# gpuix side of the chat benchmark

These files are for [gpuix](https://github.com/remorses/gpuix) (Apache-2.0), not for hirsel-ui:
nothing here is built or linked by this repository. They let the gpuix chat example be timed
headless on Linux, where gpuix ships no test renderer. Measured at gpuix commit `162e372`.

- `gpuix-linux-test-renderer.patch`: widens gpuix's test renderer to Linux and lets
  `examples/chat.tsx` take its font families from `GPUIX_FONT_SANS` / `GPUIX_FONT_MONO`.
- `headless_test_cx.rs`: the Linux stand-in the patch refers to; goes in `packages/native/src/`.
  It wraps gpui's headless context with the real Linux text system. Frames are laid out and
  painted into a scene, never rasterised.
- `baseline-scroll.tsx`: `examples/profile-chat-scroll.tsx` with an explicit exit and more
  samples; goes in `examples/`.
- `run.sh`: five pinned runs of `chat.perf.test.tsx` and `baseline-scroll.tsx`, plus peak memory.

```
sudo apt-get install libasound2-dev libfontconfig-dev libglib2.0-dev libva-dev libvulkan-dev \
  libwayland-dev libx11-xcb-dev libxkbcommon-x11-dev libzstd-dev cmake clang
S=$HOME/gpuix-scratch; mkdir -p $S/buntool $S/gpuix-home/.local/share/fonts
(cd $S/buntool && npm i bun)                       # bun 1.4.5 was used
# put DejaVuSans.ttf (package fonts-dejavu-core) in $S/gpuix-home/.local/share/fonts
export PATH=$S/buntool/node_modules/.bin:$PATH
git clone https://github.com/remorses/gpuix /tmp/ref-gpuix && cd /tmp/ref-gpuix
git checkout 162e372 && git submodule update --init --depth 1 zed && bun install
git apply <here>/gpuix-linux-test-renderer.patch
cp <here>/headless_test_cx.rs packages/native/src/
cp <here>/baseline-scroll.tsx examples/
(cd packages/native && bun run build) && (cd packages/react && bun run build)
GPUIX_SCRATCH=$S <here>/run.sh
```

Liberation Sans and Noto Sans Mono must be installed (`/usr/share/fonts/truetype`), the same
faces the hirsel-ui chat loads.
