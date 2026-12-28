# Vita hardware and toolchain model

Docs pass, 2026-12-20. Every fact has a source. **Unverified** marks a claim no
source confirmed; those get measured on the console instead of assumed. The
target console is a PCH-1103 (OLED, 3G), SoC rev 4.2, firmware 3.65 with Ensō.

## CPU
| Fact | Value | Source |
|---|---|---|
| Core | ARM Cortex-A9 MPCore, 4 cores | [Copetti][copetti] |
| Clock | up to 500 MHz | [Copetti][copetti] |
| L1 | 32 KB I + 32 KB D per core | [Copetti][copetti] |
| L2 | 2 MB shared by all cores | [Copetti][copetti] |
| FPU / SIMD | VFPv3-D32, NEON (v1) | [Copetti][copetti] |
| Instruction set | apps are mainly Thumb-2 | [Copetti][copetti] |
| Cores for a game | 3 (`SCE_KERNEL_CPU_MASK_USER_0..2`); the 4th is `SCE_KERNEL_CPU_MASK_SYSTEM` | [VitaSDK thread.h][thread_h] |
| 4th core | usable by game apps with CapUnlocker (kernel plugin) | [CapUnlocker][capunlocker] |
| Threads | all threads are kernel threads; pinned by a CPU affinity mask at creation, any core by default | [wiki SceKernelThreadMgr][wiki_thread] |

**Port impact:** A9 NEON is 64 bits per cycle, so the gains are modest. VFP
doubles are fine. Thread pinning is explicit, with one mask per thread.

## GPU
| Fact | Value | Source |
|---|---|---|
| Model | PowerVR SGX543MP4+ | [Copetti][copetti] |
| Tile size | 32 × 32 pixels (`SCE_GXM_TILE_SHIFTX/Y = 5`) | [VitaSDK gxm.h][gxm_h] |
| Parameter buffer | 16 MiB default (`SCE_GXM_DEFAULT_PARAMETER_BUFFER_SIZE`), min 0x40000; CDRAM by default, LPDDR with `SCE_GXM_INITIALIZE_FLAG_PB_LPDDR` | [VitaSDK gxm.h][gxm_h] |
| Scene API | `sceGxmBeginScene` / `sceGxmEndScene`; `sceGxmMidSceneFlush` splits a scene | [VitaSDK gxm.h][gxm_h] |
| Partial renders | **Unverified here (general PowerVR behaviour):** a full parameter buffer forces a mid-frame tile flush to memory. No Vita source read in this pass documents it. To be measured. |  |

## Clocks
Values are in MHz. The PSVshell table matches what scePower accepts.

| Domain | Steps | Game default | Source |
|---|---|---|---|
| ARM (CPU) | 41, 83, 111, 166, 222, 333, 444, 500 | **333** | [PSVshell oc.c][psvshell] |
| GPU ES4 | 41, 55, 83, 111, 166, 222 | **111** | [PSVshell oc.c][psvshell] |
| Bus | 55, 83, 111, 166, 222 | 222 | [PSVshell oc.c][psvshell] |
| GPU Xbar | 83, 111, 166 | 111 | [PSVshell oc.c][psvshell] |

- **Correction to the porting brief:** the default game GPU clock is **111 MHz**, not 166. 166 is an intermediate step. The 222 MHz target is 2× the default.
- 500 MHz CPU needs a kernel patch. PSVshell raises scePower's ARM limit (`ScePower_41C8 = 500`, [oc.c][psvshell]). Without it the user-mode ceiling is 444.
- Shell (not game) defaults: ARM 333, GPU 41, Xbar 111, Bus 222 ([wiki ScePower][wiki_power]).
- **Unverified:** "444 MHz with Wi-Fi and Bluetooth off". `scePowerSetConfigurationMode` exists ([wiki ScePower][wiki_power], [VitaSDK power.h][power_h]) but neither source documents its modes or a Wi-Fi link.
- Overclocking adds heat and can shorten the hardware's life. The user sets it with an overclock plugin (PSVshell).

## Memory
| Partition | Size | Source |
|---|---|---|
| Main RAM (LPDDR2) | 512 MB total | [Copetti][copetti] |
| CDRAM | 128 MB total, two 512-bit buses | [Copetti][copetti] |
| `ScePhyMemPartGame` | 256 MiB default for the game | [wiki Memory budget][wiki_mem] |
| Remaining memory ("Game +109MiB mode") | 125 MiB | [wiki Memory budget][wiki_mem] |
| `ScePhyMemPartGameCdram` | **112 MiB**: our VMEM target | [wiki Memory budget][wiki_mem] |
| `ScePhyMemPartPhyCont` | 26 MiB physically contiguous | [wiki Memory budget][wiki_mem] |
| GameOS maximum | 482 MiB main, 128 MiB CDRAM | [GameOS][gameos] |

**Port impact:**
- The 16 MiB parameter buffer comes out of the 112 MiB CDRAM unless it's moved to LPDDR.

## Media
| API | Use | Source |
|---|---|---|
| `sceAvPlayerInit` / `sceAvPlayerAddSource` | hardware H.264 + AAC playback (transcoded Bink cutscenes) | [VitaSDK avplayer.h][avplayer_h] |
| `sceAudioOutOpenPort(type, len, freq, mode)` | audio output | [VitaSDK audioout.h][audioout_h] |
| `sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT / BACK, …)` | front corners (L3/R3) and rear touch (L2/R2) | [VitaSDK touch.h][touch_h] |

## Shaders (native sceGxm path)
- vitaShaRK compiles shaders on the console through `SceShaccCg`, from the PSM runtime. It also needs the SceShaccCgExt plugin ([vitaShaRK][vitashark], [SceShaccCgExt][shaccext]).
- `libshacccg.suprx` must be extracted and decrypted on the console ([vitaGL README][vitagl], linking [this guide][shacc_guide]).
- Plan: compile once on first boot, then cache the compiled shaders on `ux0:`.

## Toolchain and tool status
| Tool | Status | Notes |
|---|---|---|
| VitaSDK | **Usable** | Install with `vdpm/bootstrap-vitasdk.sh` under WSL, `VITASDK=/usr/local/vitasdk` ([vdpm][vdpm]) |
| vitaShaRK + SceShaccCgExt | **Usable** | See Shaders |
| vitaGL | **Not used** | The source isn't GL; native sceGxm was chosen |
| vkvita | **Not used** | The source isn't Vulkan. GPL-3.0 if ever used |
| CapUnlocker | **Usable** | `*KERNEL` plugin; enables the 4th core for game apps |
| GameOS | **Blocked pending hardware check** | Needs an SD2VITA as `ux0:` and is marked developer use only ([GameOS][gameos]) |
| vita-agent-use | **Usable, needs user setup** | Kernel and Shell plugins in `ur0:tai/`, pairing tapped on the Vita, Mbed TLS 3.6.7 to build ([vita-agent-use][agent]) |
| Fallback profilers | **Proposed** | libperf (CPU) and psp2-cex-gpues4-prof (GPU) on retail, listed as vita-agent-use companions ([vita-agent-use][agent]) |

[copetti]: https://www.copetti.org/writings/consoles/playstation-vita/
[thread_h]: https://github.com/vitasdk/vita-headers/blob/master/include/psp2/kernel/threadmgr/thread.h
[gxm_h]: https://github.com/vitasdk/vita-headers/blob/master/include/psp2/gxm.h
[power_h]: https://github.com/vitasdk/vita-headers/blob/master/include/psp2/power.h
[avplayer_h]: https://github.com/vitasdk/vita-headers/blob/master/include/psp2/avplayer.h
[audioout_h]: https://github.com/vitasdk/vita-headers/blob/master/include/psp2/audioout.h
[touch_h]: https://github.com/vitasdk/vita-headers/blob/master/include/psp2/touch.h
[psvshell]: https://github.com/Electry/PSVshell/blob/master/src/oc.c
[wiki_power]: https://wiki.henkaku.xyz/vita/ScePower
[wiki_mem]: https://wiki.henkaku.xyz/vita/Memory_budget
[wiki_thread]: https://wiki.henkaku.xyz/vita/SceKernelThreadMgr
[capunlocker]: https://github.com/GrapheneCt/CapUnlocker
[gameos]: https://github.com/shoui520/PSP2-GameOS
[vitashark]: https://github.com/Rinnegatamante/vitaShaRK
[shaccext]: https://github.com/bythos14/SceShaccCgExt
[vitagl]: https://github.com/Rinnegatamante/vitaGL
[shacc_guide]: https://samilops2.gitbook.io/vita-troubleshooting-guide/shader-compiler/extract-libshacccg.suprx
[vdpm]: https://github.com/vitasdk/vdpm
[agent]: https://github.com/shoui520/vita-agent-use
