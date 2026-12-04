# Xbox 360 port

The same recompiled game and runtime as the PS Vita and Windows versions,
built for the Xbox 360 with RXDK-360 (a patched Clang targeting
`powerpc64-unknown-xbox360`, with the XDK's libraries). The runtime's GL 1.x
renderer is drawn by D3D9, input comes from XInput and audio goes out
through XAudio2.

## Byte order

The recompiled code treats memory as the x86 did: little-endian. Values are
written as four bytes and read back one by one, and files and the EXE's data
are loaded straight into structures. The 360 is big-endian. Rather than
rewrite that C, everything that shares the game's memory (the generated code,
DDSE.dll, the lifted 3D engine, the runtime) is built in a **little-endian
world**:

1. clang emits LLVM IR straight from the front end (`-Xclang -disable-llvm-passes`);
2. `tools/leswap.py` turns every 16/32/64-bit, float, double and pointer load
   and store into a byte-reversed one (`llvm.bswap`, which PowerPC folds into
   `lhbrx`/`lwbrx`/`sthbrx`/`stwbrx`), byte-swaps the integer and float
   constants of static data, and generates a constructor that swaps the
   pointers in static data at start-up;
3. the module is then optimised and compiled. Running the pass before
   optimisation matters: an optimised module has already folded byte
   sequences into native-order constants (`memcmp(p, ".text", 5)` becomes a
   32-bit compare).

The pass leaves three things alone:
- accesses through a `va_list`;
- aggregate copies (structs passed or returned by value);
- variables defined in native code (`build/le_globals.txt` lists the
  little-endian world's own variables; any other, such as picolibc's
  `stderr`, is native).

**The native world** is:
- `runtime/host.c` (picolibc);
- `plat_x360.cpp` (D3D9 device, XInput, XAudio2, threads);
- `gl_d3d9.cpp` (the GL subset);
- the RXDK runtime and the XDK.

Where data crosses between the worlds it is converted explicitly:
- the pad state and screen size are stored little-endian;
- audio samples are swapped for XAudio2;
- `host.c` stores its out-parameters (`strtol`'s end pointer, directory
  entries, the time) little-endian;
- vertices are converted while `gl_d3d9.cpp` interleaves them.

On the GPU:
- **Textures** use little-endian formats (`GPUENDIAN_NONE`), so the RGBA
  bytes go up unchanged.
- **Indices** use `D3DFMT_LE_INDEX16`.
- **Vertices** are converted on the CPU: the endian field of a vertex
  declaration is not used for user-pointer draws.

## Building

Requirements (the same toolchain as the Sonic 3 A.I.R. Xbox 360 port):
- Xbox 360 SDK;
- RXDK-360 (fixed with `fix_rxdk_ppc64.py`); set `RXDK360` to its folder
  (`build.py` and `shaders/build_shaders.cmd` default to `E:\RXDK-360`);
- Visual Studio 2022.

```
python xbox360/build.py xex
```

This builds `build/daytona.lib` (54 little-endian units plus `host.c`); then
`daytona.vcxproj` compiles the native C++ and links `deploy/default.xex`.
The shaders (`shaders/gl.hlsl`) are precompiled to headers by
`shaders/build_shaders.cmd` (the XDK's `fxc`).

## Running

The game files (from the converter, `tools/converter`) go next to
`default.xex`, or in `data\dayusadx\` beside it. Log and settings:
`daytona_log.txt` and `registry.dat` in the same folder.

- **Xenia**: `xenia_canary.exe deploy\default.xex`. Writing next to the xex
  needs `allow_game_relative_writes = true`.
- **Console** (RGH/JTAG): copy the folder to the hard disk and start
  `default.xex` from Aurora / FSD / XeXMenu.

**Controls**:

| Action | Button |
|--------|--------|
| Steer | left stick / d-pad |
| Accelerate | A or RT |
| Brake | X or LT |
| Change view | Y |
| Back | B |
| Shift | LB / RB |
| Start | START |
| Options menu (on the main menu) | BACK |

In 1P vs 2P, player 2 uses controller 2 (`plat_poll2`).

**Debug**: a file `gltest.txt` next to the xex draws a colour test pattern
over every frame (vertex colours and a little-endian texture).

## State

- **Tested on hardware** (RGH): the whole game at 30 FPS, music, fades,
  widescreen and the HUD, and 1P vs 2P with two controllers.
- `glReadPixels` returns black; the fades do not need it on the 360.
