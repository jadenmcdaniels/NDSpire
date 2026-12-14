# src/noods provenance

`core/` is NooDS's `src/core/` (NooDS by Hydr8gon and contributors, https://github.com/Hydr8gon/NooDS, GPL-3.0-or-later) from a speed-baseline fork, taken with `git archive 1ee2cbf src/core`. Its `src/core` is upstream 4cb1439 ("Fix cart regressions and desktop joystick issues") plus the build patches of fa9ed2e (unchanged by f63b2f0 and 1ee2cbf): SPEED_OPCODE_HOOK in interpreter.cpp, NO_THREADS guards (gpu.cpp 310/567, gpu_3d_renderer.cpp 143), explicit readFallback/writeFallback instantiations (memory.cpp). `LICENSE` is NooDS's (GPL-3.0).

The import was byte for byte; every later change to `core/` was a separate commit in the development history (not published; this tree starts at 1.0). 26 files of `core/` are still identical to upstream 4cb1439, 35 are modified (each keeps its NooDS notice), and 9 are new (exact_div.*, gpu_2d_g2d.cpp, snd_drv.*, snd_hle.*, snd_shadow.cpp, io/spu_arm.S). Compare with upstream to see every change.

## Changes to core/ (each is one hunk group in `git log -p`)
- memory: maps 0x100000 -> 0x10000 entries (4 KB blocks over 0-0x0FFFFFFF; ARM9 BIOS at 0xFFFF0000 and a DTCM above 256 MB in `readHigh9/writeHigh9`, memory.cpp), `pcMap()` for opcode fetch; main RAM 16 -> 4 MB; NWRAM arrays and DSi mapping code removed (dsiMode forced false).
- gpu: 3D renderer buffers native 256x192 (both `[2]` layers kept), stride 256; frame queue, `new[]`/`delete[]` per frame, hi-res copy and ghosting static removed; `Gpu::takeFrame` hands over two RGB6 buffers (18 bits kept).
- core: constructor sets `Core::error` instead of throwing; the once-a-second `double` FPS counter removed; scheduler events saved as two uint32.
- cartridge: ROM through `rom_read()`/`rom_size()` (fe_api.h), `nothrow` allocation, no ROM/save file names, save-type DB hook (`Settings::saveDb`, off), state load sizes the save buffer, `cmdMode` and `Gpu3D::state` are uint32_t (fixed-width state), GBA carts refused.
- io/hle: `sqrt`/`sqrtl` replaced by integer square roots (no libm, no double).
- sd_mmc: `fclose(NULL)` guarded (crashed at exit on glibc).
- settings: defaults threaded2D/3D 0, fpsLimiter 0, screenFilter 0 (emulateAudio stays 1: with 0 games diverge, MKDS frame 2091).
`nothreads.h` is the speed-baseline fork's `speed/nothreads.h` at 1ee2cbf, unchanged. `noods_core.cpp`, `rtc_fixed.cpp`, `devices.h` are ours.

## Sound out (FE_API 2) changes to core/
- io/spu.h, io/spu.cpp: a ring of 8192 stereo s16 frames (`tapRing`, allocated once by `Spu::tapEnable`, freed in the destructor) with `tapAvail/tapRead`. `Spu::runSample` appends the final mixed `sampleLeft/sampleRight` (after master volume, bias and clipping, just before `pushSample`) when `tapRing` is set; the oldest frame is dropped when full. Not part of the save state; timing, channel logic and the NooDS `getSamples` buffer path are untouched. Cost off: one load and branch per sample.
- memory/cartridge.h: `setSaveDirty()` (nds_core_reset keeps the battery dirty flag).
