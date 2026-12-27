# Building from source

Players do not need this: the finished VPK is on the Releases page.

## Requirements

- Linux, or Windows with WSL
- [VitaSDK](https://vitasdk.org), with `VITASDK` set to its folder
- CMake 3.16 or newer, Ninja and Python 3

`vita/scripts/wsl_install_vitasdk.sh` installs VitaSDK on Arch Linux.

## Build

```bash
bash vita/scripts/wsl_build_game.sh
```

The result is `build/vita/area51_game.vpk`. The log is `build/vita/game_build.log`.

`VITA_RELEASE` is on by default: the engine's retail configuration, without asserts, debug menu, memory
tracking, profiling or test switches. `wsl_build_game.sh dev` turns those on and builds in
`build/vita-dev`. Development builds are slower and only useful for debugging.

Shaders are translated from the original Xbox shader source and compiled on the console, so no shader
compiler is needed on the PC.

## Layout

| Path | Contents |
|---|---|
| `vita/` | Platform layer, build files, LiveArea |
| `Support/Render/vita_*` | Renderer |
| `xCore/Entropy/Vita/` | Engine layer: display, frame pacing, 2D drawing, textures, input |
| `Apps/`, `Support/`, `xCore/`, `MiscUtils/` | Original game and engine source |
| `tools/` | Preparation of the player's own game files |
| `docs/` | Documentation |

## French build (experimental)

The default build keeps its existing language selection. To select French regardless
of the console language, build a separate VPK and prepare the movies with track 1.

```bash
cmake -S vita -B build/vita-fr -G Ninja -DCMAKE_BUILD_TYPE=Release -DVITA_RELEASE=ON -DVITA_FRENCH=ON
cmake --build build/vita-fr --target area51_game.vpk
```

Use the data package described in the README. From a fresh copy of that package,
run `python3 setup/prepare_data.py "path/to/disc.iso" --lang 1` with FFmpeg available.
Use your own Xbox image containing French text, dialogue and movie tracks.
The VPK and the default build share a title ID.

Vita-specific labels live in the dialog sources. Additional French text for entries
left in English is in `vita/french.json`. Keep the original string IDs and credit
control markers. The build generates the 16-bit string table automatically.
