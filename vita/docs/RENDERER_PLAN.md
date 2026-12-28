# Renderer port plan: Xbox (Direct3D 8 / NV2A) → Vita (sceGxm)

Status: **carried out** (v1.0 and later). This is the original plan of 2026-12-20, kept as the record of why. Every number
below was measured from the repo or the Xbox game data (`game_files_xbox`)
unless marked as an estimate.

## 1. What the Xbox renderer is

| Layer | Files | Lines | Role |
|---|---|---|---|
| Game renderer | `Support/Render/Render.cpp` | 4,062 | Platform-independent: sorting, instances, lights, passes |
| Xbox platform layer | `xbox_platform.inl`, `xbox_Post.inl`, `shader_mgr.inl`, `geom_mgr.inl` | ~9,960 | ~90 `platform_*` functions (`platform_Render.hpp`) |
| Engine (eng/draw/vram) | `xCore/Entropy/Xbox/*.cpp` | ~10,700 | Device, frame begin/end, `draw_*` immediate drawing, textures, fonts |

`Render.cpp` already calls each platform through the `platform_*` interface
(`Render.cpp:313-332` includes the Xbox, PS2 or PC implementation). **The Vita
adds a fourth implementation of the same interface.** The game code above it
is not changed.

The simple draw layer `draw_*` (`e_Draw.hpp`, 47 functions) is used by 63
game files: UI, menus, fonts, HUD, debug drawing. `eng_*` is used by 32 and
`render::` by 89.

## 2. The data, measured

**Levels** (37, 509 MB total): median 14.4 MB, largest 18.7 MB (LASTSTND).
Per level at most 4.5 MB of textures and 6.4 MB of geometry. At the measured
10.2 MiB/s card speed a level loads in about 1.5–2 s **[bandwidth-bound]**,
and everything fits the 90 MiB of free VMEM with room to spare.

**Textures** (8,956 in levels, all power-of-two, all linear, none swizzled):

| Format | MB (levels) | Vita |
|---|---|---|
| DXT5 | 129.4 | native `UBC3`, no conversion |
| A8 | 17.2 | native `U8` with an alpha swizzle |
| DXT1 | 13.0 | native `UBC1` |
| ARGB8888 | 2.4 | native `U8U8U8U8_ARGB` |

COMMON is 112 uncompressed ARGB8888 images (151.5 MB, 720×480, the "lore"
screens) loaded one at a time. PRELOAD adds ARGB1555 (native `U1U5U5U5`).
Formats confirmed in VitaSDK `psp2/gxm.h`. **No texture conversion is needed.**

**Geometry** (`rigid_geom::vertex_xbox`, `skin_geom::vertex_xbox`):

| Field | Xbox type | Vita |
|---|---|---|
| Position | float3 | `F32` ×3 |
| Normal | `NORMPACKED3` (11:11:10 in a u32) | **no GXM equivalent** → rewrite in place at load to `S8N` ×4 (same 4 bytes, so buffers keep their size) |
| UV | float2 | `F32` ×2 |
| Skin weights / bones | float2 + float2 (2 bones per vertex) | `F32` ×2 each |
| Colour (rigid, stream 1) | `D3DCOLOR` | `U8N` ×4, BGRA order |

Each display list also carries a prebuilt NV2A push buffer, which the Vita
ignores; it uses the plain index and vertex arrays stored beside it.

**Shaders:** the Xbox links each material's shader at runtime from
**29 vertex and 45 pixel fragments** (`shader_mgr.inl`), from a fixed table
of allowed combinations. The fragments are readable D3D8 shader assembly with
comments (`Apps/GameApp/media/*.vsh/.psh`, 2,353 lines in total), so the exact
maths of each is available.

## 3. Approach

**Native sceGxm**, as the brief says: no vitaGL layer between the engine and
the GPU. The engine already batches by material and manages its own buffers,
which maps directly onto GXM.

**Shaders:** translate each fragment to a Cg snippet by hand, then build each
allowed combination from its snippets, as the Xbox does. Compile with the
Vita's own runtime compiler (`libshacccg.suprx`, already at `ux0:data/`,
interface in `psp2/shacccg.h`) on first launch, and cache the compiled `.gxp`
files on the card. Nothing proprietary goes in the repo: the compiler stays on
the user's console. Risk: first launch takes longer while the cache is built;
measured once the combination count is known.

## 4. Order of work

The renderer cannot be exercised on its own: `Render.cpp` and the draw layer
are driven by the game. So the first step is getting the game code to build.

| Step | Work | Done when |
|---|---|---|
| **R0** | Compile all game code (724 files, ~504 k lines) for the Vita, with every not-yet-ported platform function stubbed and logged | VPK links; game reaches its main loop and logs which stubs it hits |
| **R1** | `eng_*` on GXM: frame begin/end, clears, views, the existing locked-30 display queue | game loop runs at a locked rate with a cleared screen |
| **R2** | Textures (`vram_*`, xbitmap → GXM texture, data copied to CDRAM once) and `draw_*` (2D/3D immediate quads, lines, sprites) with two fixed shaders | front-end menus and text visible |
| **R3** | Shader system: fragments to Cg, combination builder, compile cache | all allowed combinations compile; count and first-launch time logged |
| **R4** | Rigid geometry: normal conversion at load, static vertex/index buffers, lighting | a level's world geometry draws |
| **R5** | Skinned geometry: matrix palette uploads, 2-bone skinning | characters and weapons draw |
| **R6** | Shadows, projected textures (flashlight), fog, distortion | gameplay visuals complete |
| **R7** | Post effects: glow, motion blur, radial blur, depth blur | each measured on its own, kept or cut against the frame budget |

**R3 result (2026-12-21).** Instead of hand-porting each fragment, the Vita
stitches the same fragments as `shader_mgr.inl` and translates the stitched
assembly to Cg (`Support/Render/vita_xsh_cg.cpp`; host test
`vita/scripts/test_xsh_cg.sh`, all 74 fragments). The combination list is the
Xbox's own prebuilt lists in BOOT.DFS: 225 vertex + 127 pixel + 52 cube-map
pixel variants = 404, **all compile**. Measured at stock clocks: vertex 541 ms
each, pixel 214 ms; first launch about 160 s of compiling. Programs are kept in
one pack file (`shadercache/pack.bin`, 340 KiB): a cached launch reads it in
46 ms and has every shader ready in 0.77 s (one file per program took 14 s).
Not yet verified: that they draw correctly (R4).

Each step ends with an on-device run and a measured log. Every step after R2
logs GPU time per pass, so cost is known before the next pass goes in.

## 5. Risks, stated plainly

- **Post effects are the expensive part.** Each is at least one extra
  full-screen pass. At the current 111 MHz GPU clock (222 MHz target, user
  overclock) they are where the frame budget will go; some may need lower
  resolution or may not fit at all. Measured in R7, not guessed now.
- **Resolution.** Xbox rendered 640×480; the Vita screen is 960×544
  (about 70% more pixels). Rendering 3D at a lower internal resolution and
  scaling up is the fallback if fill rate limits the frame. Decided by
  measurement.
- **R0 is large.** Half a million lines of 2005 C++ on a modern compiler will
  surface the same kinds of issues x_files did (strict C++98, missing
  platform branches), across many more files. It is mostly mechanical.
- **Precision.** The shader assembly assumes NV2A precision; Cg on the SGX
  allows half precision, which would be faster but may band. Start at full
  precision; lower it per shader only where measured to help.
