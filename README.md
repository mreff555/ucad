# ucad

A small 2D CAD shell. The drawing model is still a foundation: a window, a dark editor frame, a pan/zoom grid, and a text command line. DXF comes later.

The program is C. It does not use a GUI toolkit, FreeType, or a GPU abstraction library. UI text is IBM Plex Sans, licensed under the SIL Open Font License 1.1 (`src/third_party/IBMPlexSans-OFL.txt`), rasterized at startup into a grayscale atlas by the vendored public-domain `stb_truetype`. macOS draws with Metal. Linux and Windows draw with Vulkan, loaded at runtime (`libvulkan.so.1` or `vulkan-1.dll`) so the executable does not link the loader. Both backends speak one C API and upload the same quad, line, and glyph records. Shaders are compiled inside the process: Metal from source, Vulkan from SPIR-V 1.3 built by `src/spirv.c`.

World space is Y-up. The framebuffer is Y-down, origin at the top left. One NDC formula is shared. Metal uses +1 for the Y sign (NDC Y up). Vulkan uses -1 (NDC Y down).

## Build

CMake 3.16+, a C11 compiler, and pthreads.

macOS (Metal, no Vulkan headers):

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
./build/ucad --self-test
./build/ucad
```

Linux needs the Vulkan headers, X11, and a Vulkan driver. `libXi` is optional and enables smooth scroll. Windows needs the Vulkan headers. The Windows backend is a normal console process so `--self-test` and the startup line stay visible.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/ucad --self-test
```

`--self-test` checks the camera math, scroll conversion, clipping, the font atlas, the job pool, the command parser, a tuning file, and the SPIR-V modules. On macOS it also draws one rectangle on an offscreen target and reads it back. On Linux and Windows it loads Vulkan and checks that a device is present. It does not open a window.

The Metal path is the one that has been run: an offscreen pixel test and a live window on an AMD Radeon, with the dark frame, grid, axes, and reference mark. The Vulkan, X11, and Win32 files are written against that same API and have not been executed on this machine.

## Window

The frame is a dark activity bar, one document tab, the drawing, and a status bar. Typing opens a command field above the status bar. Enter runs the line, Escape clears it.

Commands today:

- `help`
- `zoom <percent>` — 100% is 16 logical pixels per world unit, times the display scale
- `ppu <pixels per unit>`
- `pan <x> <y>` — moves the view center
- `smooth <seconds>` — camera chase time; `0` snaps
- `sens <zoom per pixel>`
- `wheel <pixels per notch>`
- `gain <pan multiplier>`
- `trackpad pan|zoom`

The mouse wheel zooms about the cursor. A precise trackpad scroll pans, unless Option, Control, or Command is held (those force zoom) or Shift is held (that forces pan). The middle button pans. Space plus the left button pans. Space does not open the command line. The left button selects an activity icon. A left drag is reserved for a later selection tool.

## Input file

Defaults, then `~/.config/ucad/input.conf`, then `./ucad-input.conf`. `#` starts a comment.

```
zoom_per_pixel 0.0025
wheel_pixels_per_line 80
pan_gain 1
smooth_tau_sec 0.045
min_pixels_per_unit 1e-6
max_pixels_per_unit 1e6
grid_minor_px 12
precise_scroll pan
```

`precise_scroll` is `pan` or `zoom`. A mouse notch is a line count and is multiplied by `wheel_pixels_per_line`. A trackpad delta is already in points and is scaled into backing pixels by the display scale. On X11, XInput2 scroll valuators are fractional notches (`precise` stays off), so `wheel_pixels_per_line` remains the resolution hook. Buttons 4 through 7 are the notch fallback.

Set `UCAD_VK_VALIDATION=1` to enable the Khronos validation layer when it is installed.
