# Patrician III HD

**A native Direct3D 11 renderer for *Patrician III*.** It replaces the game's own graphics library, so the city and sea are drawn at full resolution. Nothing is stretched, and the executable stays untouched.

**[Download the beta](https://github.com/onethree7/patrician-d3d11/releases)** · [Features](#features) · [Install](#install) · [Settings](#settings) · [Help](#help)

![Gdańsk in Patrician III at 2560×1440](docs/images/gdansk-2560x1440.jpg)

<sub>Gdańsk at 2560×1440. GOG and Steam editions, Windows.</sub>

## Not a wrapper

DirectDraw wrappers sit under the original renderer and scale its finished 1280×1024 image to your screen. This project replaces that renderer instead: `ddraw_Dll.dll` with all 180 original SGL entry points, drawn through Direct3D 11.

| | Original game | DirectDraw wrapper | **This renderer** |
|---|:---:|:---:|:---:|
| City and sea drawn at your resolution | ✗ | ✗ scaled image | **✓ up to 2560×1600** |
| More of the city and the Baltic on screen | ✗ | ✗ | **✓** |
| Larger interface over a sharp native world | ✗ | ✗ | **✓** |
| Beyond the 50 FPS limit | ✗ | ✗ | **✓** |
| NVIDIA Image Scaling for lower resolutions | ✗ | – | **✓** |
| One DLL for GOG, Steam and P3Modding | – | – | **✓** |
| Executable on disk unchanged | – | ✓ | **✓** |

## Features

- **14 resolutions** from 1280×720 to 2560×1600 in 16:9, 16:10, 4:3, 5:4 and 21:9, picked in the game options
- **Sharp fast-forward map at every size**, made from your game's own 2400×1800 sea map with its frame kept in proportion
- **Interface scaling**: sidebar, top bar and game windows up to 2× while the world stays at native resolution
- **Uncapped frame rate**: any limit from 10 to 1000 FPS, or none, with optional VSync and tearing support
- **Smooth ships on the sea map**: they glide instead of stepping once per game tick
- **Borderless or resizable window**, switched with Alt+Enter while the game runs
- **NVIDIA Image Scaling** when a lower game resolution fills a larger screen
- **FPS and frame-time overlay**
- **Drop-in**: GOG, Steam and the P3Modding modloader, one DLL, no exe patch
- **Tested against the original library**: rendering comparisons in the test suite

## Interface scaling

A 1440p world with an interface the size of 720p. The views stay sharp, and the buttons and letters stay readable.

| [![Luebeck at 2560×1440 with ui_scale=2.25](docs/images/ui-scale/01-luebeck-ui-scale-2.25-thumb.jpg)](docs/images/ui-scale/01-luebeck-ui-scale-2.25.jpg) | [![Luebeck at 1920×1080 with ui_scale=1.75 on a 2560×1440 display](docs/images/ui-scale/03-luebeck-1080p-ui-scale-1.75-thumb.jpg)](docs/images/ui-scale/03-luebeck-1080p-ui-scale-1.75.jpg) |
|:---:|:---:|
| Lübeck, 2560×1440, `ui_scale=2.25` | Lübeck, 1920×1080 on a 1440p display, `ui_scale=1.75` |
| [![Trading goods at 2560×1440 with ui_scale=2](docs/images/ui-scale/02-trading-goods-ui-scale-2-thumb.jpg)](docs/images/ui-scale/02-trading-goods-ui-scale-2.jpg) | [![Sea battle at 2560×1440 with ui_scale=1.75](docs/images/ui-scale/02-sea-battle-ui-scale-1.75-thumb.jpg)](docs/images/ui-scale/02-sea-battle-ui-scale-1.75.jpg) |
| Trading goods, 2560×1440, `ui_scale=2` | Sea battle, 2560×1440, `ui_scale=1.75` |

Choose the scale in the game options, in the `UI scale` row:

[![The UI scale row in the game options](docs/images/ui-scale/04-options-ui-scale-row-thumb.jpg)](docs/images/ui-scale/04-options-ui-scale-row.jpg)

## Smooth ships

The game moves the ships on the sea map only once per game tick, about three times a second at the slow speed. The renderer lets them glide between those steps; `smooth_ships=0` in `high_res.ini` turns that off. This only changes the picture, not the game: ships are shown about three ticks (a few pixels) behind.

![The western Baltic from the same save, before and after](docs/images/smooth-ships-baltic.gif)

Close up:

![The same ships from the same save, before and after](docs/images/smooth-ships.gif)

## Install

1. **Download** `Patrician3-D3D11.zip` from [Releases](https://github.com/onethree7/patrician-d3d11/releases).
2. **Back up** `ddraw_Dll.dll` from the folder containing `Patrician3.exe`.
3. **Extract** the ZIP into that folder and let Windows replace the DLL.

Start the game, choose a resolution in the options and enter a city. That's it. Everything below is optional.

> [!NOTE]
> **P3Modding modloader:** move `high_res.dll` out of the `mods` folder (renaming it is not enough). `shipyard-details`, `town-hall-details` and `debug-nav` are also incompatible.

## Settings

Resolution and interface scale are set in the game options; the interface scale is the `UI scale` row, which replaces the former color depth setting (the output is always 32-bit). Everything else lives in `high_res.ini` under `[display]`. The supplied file contains the defaults below, and a missing line means the same value.

Supported resolutions: 1280×720, 1280×800, 1280×960, 1280×1024, 1366×768, 1440×900, 1600×900, 1600×1200, 1680×1050, 1920×1080, 1920×1200, 2560×1080, 2560×1440 and 2560×1600. Larger sizes such as 3440×1440 or 3840×2160 are not offered, because the sea view would be larger than the game's 2400×1800 sea map. On such screens pick 2560×1080 (21:9) or 2560×1440 and 1920×1080 (4K); the renderer scales the image to fill the screen.

| Setting | Values | Default |
|---|---|---|
| `mode` | `borderless` · `windowed` | `borderless` |
| `max_fps` | `0` = unlimited · `10`–`1000` | `0` |
| `vsync` | `0` off · `1` on | `0` |
| `show_fps` | `0` off · `1` FPS · `2` detailed | `0` |
| `smooth_ships` | `0` off · `1` on | `1` |
| `ui_scale` | `1` · `1.25` · `1.5` · `1.75` · `2` · `2.25` | `1` |
| `upscaler` | `nis` · `present_sharp` | `nis` |
| `nis_sharpness` | `0`–`100` | `1` |

<details>
<summary>How <code>ui_scale</code> depends on resolution</summary>

| Game resolution | Allowed values | Interface at the largest value |
|---|---|---|
| 1280×720, 1280×800, 1280×960, 1280×1024 | 1 | – |
| 1366×768 | up to 1.25 | 1093×614 |
| 1440×900 | up to 1.5 | 960×600 |
| 1600×900 | up to 1.5 | 1067×600 |
| 1600×1200 | up to 2 | 800×600 |
| 1680×1050 | up to 1.75 | 960×600 |
| 1920×1080 | up to 1.75 | 1097×617 |
| 1920×1200 | up to 2 | 960×600 |
| 2560×1080 | up to 1.75 | 1463×617 |
| 2560×1440 | up to 2.25 | 1138×640 |
| 2560×1600 | up to 2.25 | 1138×711 |

The options offer only the values the chosen resolution allows. An unsupported value in `high_res.ini` keeps the normal interface. Tooltips and ticker texts stay at native size.

</details>

<details>
<summary>Frame rate, VSync and upscaling in detail</summary>

- With the defaults `vsync=0` and `max_fps=0`, nothing limits the frame rate. The original game ran at 50 FPS; `max_fps=50` brings that back. On compatible systems the renderer uses flip-model presentation and allows tearing when VSync is off. Variable refresh depends on your display and system settings.
- NIS runs when the game image is enlarged by up to 2×, for example 1920×1080 in borderless mode on a 2560×1440 display. That shows the 1080p view enlarged, not the wider 1440p view. Beyond 2×, for example the interface at `ui_scale=2.25`, NIS doubles the image and a smooth filter finishes the rest. At native size or when shrinking, PresentSharp is used.
- If NIS cannot start, the renderer logs the error and falls back to PresentSharp. `nis_sharpness=0` keeps NIS scaling without sharpening. Restart the game after changing either NIS setting.

</details>

## Update or uninstall

**Update:** close the game, save your `high_res.ini` if you changed it, and extract the new ZIP over the old files.

**Uninstall:** copy your backed-up `ddraw_Dll.dll` back into the game folder.

<details>
<summary>Updating from 0.6.x or older</summary>

You can delete the `renderer-assets` folder. Since 0.7.0 the renderer makes the fast-forward map from your game's own sea map and reads nothing from that folder.

</details>

## Help

<details>
<summary>The main menu still has black bars. Is widescreen working?</summary>

Yes. The original menus keep their proportions. Enter a city: the view, top bar and side panels use the full width.

</details>

<details>
<summary>Does it run on Linux or macOS with Wine?</summary>

Not tested yet. The renderer needs only Direct3D 11 from Wine (DXVK or wined3d) and no `d3dcompiler_47.dll`. *Patrician III* is 32-bit, so on current macOS that means CrossOver or Wine in its new WoW64 mode. Without a Direct3D 11 device the renderer falls back to software (WARP) where available. The game then runs slowly, and a notice says so at startup.

</details>

<details>
<summary>The game crashed or something looks wrong</summary>

[Open an issue](https://github.com/onethree7/patrician-d3d11/issues) with what you were doing, the exact text of any error window, and a screenshot for drawing problems.

Attach `patrician-d3d11.log` from the game folder (or `%TEMP%` if that folder is not writable). It is replaced on every start, so copy it first. Also include your game edition, renderer version, graphics card, screen resolution, `high_res.ini`, and whether you use the modloader. A save that reproduces the problem helps a lot.

</details>

## Building from source

The renderer replaces `ddraw_Dll.dll`, exposes the original 180 SGL entry points and draws through Direct3D 11. Widescreen support adjusts the game's resolution handling in memory, so the executable on disk stays unchanged.

<details>
<summary>Build and run the tests</summary>

Requirements: Windows, Visual Studio 2022 with the C++ desktop workload (x86 tools and a Windows SDK), CMake 3.25+, Node.js.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A Win32
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

Output: `build\Release\ddraw_Dll.dll`. For a local install, copy it into the game folder.

Unit tests and the export check need no game files. To compare rendering against the original library, point CMake at a game folder containing the original `ddraw_Dll.dll`, `AIM.dll`, `archiver.dll` and `p2arch0_eng.cpr` (the comparisons are labelled `original` and need PowerShell 7):

```powershell
cmake -S . -B build -DP3_REFERENCE_DIRECTORY="<game folder>"
ctest --test-dir build -C Release -L original --output-on-failure
```

</details>

## License

Source code: [Apache License 2.0](LICENSE). NVIDIA Image Scaling SDK files in `third_party/nis`: [MIT](third_party/nis/LICENSE). Include that notice when distributing a renderer binary.

*Patrician III* is a trademark of its respective owners. This project is independent of them.
