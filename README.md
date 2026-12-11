# Patrician III Widescreen Renderer

Play in widescreen up to **2560×1440** on Windows. For the GOG and Steam editions of *Patrician III*.

**[Download the beta](https://github.com/onethree7/patrician-d3d11/releases)** · [Install](#install) · [Settings](#settings) · [Update or uninstall](#update-or-uninstall) · [Help](#help)

![Gdańsk in Patrician III at 2560×1440](docs/images/gdansk-2560x1440.jpg)

*Gdańsk at 2560×1440.* Play in a borderless or resizable window and go beyond the original 50 FPS limit. Some scenes in this beta may still show drawing errors or crashes.

## Install

1. **Download the ZIP.** On the [Releases page](https://github.com/onethree7/patrician-d3d11/releases), choose `Patrician3-D3D11.zip` under **Assets**.

2. **Back up the original.** Open the folder containing `Patrician3.exe` and copy `ddraw_Dll.dll` somewhere safe.

3. **Extract the ZIP** into that game folder and allow Windows to replace the DLL. You should see `high_res.ini` and `renderer-assets` beside `Patrician3.exe`.

<details>
<summary>Using the P3Modding modloader?</summary>

Before launching, move the modloader’s `high_res.dll` out of the `mods` folder. The modloader still loads the file if you rename it there.

</details>

Start the game and choose your resolution in the game options. The main menu stays centred. Enter a city to see the wider view.

## Settings

**For resolution changes, use the in-game options.** Choose **1280×1024**, **1600×900**, **1920×1080**, or **2560×1440**. The game saves your choice for the next launch.

For window and frame-rate settings, open `high_res.ini` in the game folder with Notepad. Under `[display]`, edit the setting you want to change or add it if it is missing, then save the file.

| What you want | What to put in `high_res.ini` |
|---|---|
| Fill the screen with a borderless window (default) | `mode=borderless` |
| Use a window you can move and resize | `mode=windowed` |
| Remove the frame-rate limit | `max_fps=0` |
| Wait for the screen refresh on every frame (default) | `vsync=1` |
| Don't wait for the screen refresh, so only `max_fps` limits the frame rate | `vsync=0` |
| Show FPS in the top-left corner | `show_fps=1` |
| Show detailed frame statistics | `show_fps=2` |
| Hide the frame counter | `show_fps=0` |
| Use NVIDIA Image Scaling when the game image is enlarged (default) | `upscaler=nis` |
| Set NIS sharpness, from 0 to 100 (default 5) | `nis_sharpness=5` |
| Use the previous presentation filter | `upscaler=present_sharp` |
| Show the sidebar, top bar and game windows larger ([details](#interface-scaling)) | `ui_scale=1.5` |

If `nis_sharpness` is omitted, the renderer uses 5. NIS scales the finished game image when it is enlarged by up to 2×, for example when running the game at 1920×1080 on a 2560×1440 display in borderless mode. The 1080p setting shows the smaller game view enlarged to the screen. At native display size, when shrinking, or above 2× enlargement, the renderer uses PresentSharp instead. If NIS cannot initialize or scale the image, the renderer logs the error to Windows debug output and falls back to PresentSharp. `nis_sharpness=0` still uses NIS scaling but adds no sharpening. Restart the game after changing either NIS setting.

You can set a frame-rate limit between `10` and `1000`. If the `max_fps` line is missing, the game uses its original 50 FPS limit. With `vsync=0` and `max_fps=0` nothing limits the frame rate. On compatible systems the renderer uses flip-model presentation and allows tearing when VSync is off. Actual variable refresh depends on the display and system settings.

### Interface scaling

With `ui_scale` above 1, the sidebar, the top bar and the game windows (building pictures, letters, notifications) are enlarged, while the city and sea views stay at native resolution. Tooltips and ticker texts stay at native size.

| Game resolution | `ui_scale` values | Interface at the largest value looks like |
|---|---|---|
| 1280×1024 | 1 only | – |
| 1600×900 | 1, 1.25, 1.5 | 1067×600 |
| 1920×1080 | 1, 1.25, 1.5, 1.75 | 1097×617 |
| 2560×1440 | 1, 1.25, 1.5, 1.75, 2 | 1280×720 |

A value the resolution does not support keeps the normal interface, as does the default `ui_scale=1`.

| [![Aalborg at 2560×1440 with ui_scale=1.5](docs/images/ui-scale/01-aalborg-ui-scale-1.5-thumb.jpg)](docs/images/ui-scale/01-aalborg-ui-scale-1.5.jpg) | [![Sea battle at 2560×1440 with ui_scale=1.75](docs/images/ui-scale/02-sea-battle-ui-scale-1.75-thumb.jpg)](docs/images/ui-scale/02-sea-battle-ui-scale-1.75.jpg) | [![Rostock shipyard at 1920×1080 with ui_scale=1.5](docs/images/ui-scale/03-rostock-shipyard-1080p-ui-scale-1.5-thumb.jpg)](docs/images/ui-scale/03-rostock-shipyard-1080p-ui-scale-1.5.jpg) |
|:---:|:---:|:---:|
| Aalborg, 2560×1440, `ui_scale=1.5` | Sea battle, 2560×1440, `ui_scale=1.75` | Rostock shipyard, 1920×1080, `ui_scale=1.5` |

## Update or uninstall

**To update**, close the game and extract the new release ZIP into the same game folder. Keep the backup of your original `ddraw_Dll.dll`. If you’ve changed `high_res.ini`, save a copy before extracting so you can reapply your settings.

<details>
<summary>Updating from 0.2.x?</summary>

You can delete the old `wqhd-side-fill` folder inside `renderer-assets`. Keep `renderer-assets` itself. The renderer still uses its `fast-forward-map` folder.

</details>

**To uninstall**, close the game and copy your backed-up original `ddraw_Dll.dll` back into the game folder. Allow Windows to replace the renderer’s DLL.

## Help

**The main menu still has black bars. Is widescreen working?**

The original menus keep their proportions. Choose a widescreen resolution in the game options, then enter a city. The city view, top bar, and side panels use the full width.

**I use the P3Modding modloader. Which mods conflict?**

Move the modloader’s `high_res.dll` out of `mods` before starting the game. The `shipyard-details`, `town-hall-details`, and `debug-nav` mods are also incompatible with this renderer.

**Does it run on Linux or macOS with Wine?**

The renderer is made for Windows and has not been tested under Wine yet. It needs only Direct3D 11 from Wine, through DXVK or Wine’s own wined3d, and no `d3dcompiler_47.dll`. *Patrician III* is a 32-bit game, so Wine must run 32-bit Windows programs; on current macOS that means CrossOver or Wine in its new WoW64 mode. If no graphics adapter provides a Direct3D 11 device, the renderer draws in software (WARP) where Wine offers it. The game then runs slowly, and a notice says so at startup.

**The game crashed or something looks wrong. How do I report it?**

[Open an issue](https://github.com/onethree7/patrician-d3d11/issues) and start with what you were doing when it happened. If an error window appeared, include its title and exact message. For a drawing problem, a screenshot is especially helpful.

Attach `patrician-d3d11.log` from the game folder. The renderer writes it on every start and replaces it on the next one, so copy it before starting the game again. If the game folder is not writable, the log is in your `%TEMP%` folder instead; error windows show its exact path.

Include your game edition, renderer version, graphics card, screen resolution, and `high_res.ini` if available. Mention whether you use the modloader. If the problem happens every time you load a particular save, attaching it makes the problem easier to reproduce.

## For developers

The renderer replaces `ddraw_Dll.dll`, the game’s graphics library. It exposes the original 180 SGL entry points and draws through Direct3D 11. Widescreen support adjusts the game’s resolution handling in memory. The executable on disk stays unchanged.

<details>
<summary><strong>Build and run the tests</strong></summary>

You’ll need Windows, Visual Studio 2022 with the C++ desktop workload, x86 tools and a Windows SDK, CMake 3.25 or newer, and Node.js.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A Win32
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

The build produces `build\Release\ddraw_Dll.dll`. For a local installation, copy the DLL into the game folder and the contents of `assets\` into `renderer-assets\`.

The unit tests and the export check run without game files. To compare rendering against the original library, configure with a game folder containing the original `ddraw_Dll.dll`, `AIM.dll`, `archiver.dll`, and `p2arch0_eng.cpr`. CTest then also runs the comparisons (labelled `original`, they need PowerShell 7):

```powershell
cmake -S . -B build -DP3_REFERENCE_DIRECTORY="<game folder>"
ctest --test-dir build -C Release -L original --output-on-failure
```

</details>

## License

The project source code is licensed under the [Apache License 2.0](LICENSE). The NVIDIA Image Scaling SDK files in `third_party/nis` use the [MIT license](third_party/nis/LICENSE); include that notice when distributing a renderer binary.

The fast-forward maps in `assets\` are derived from the *Patrician III* map and are excluded from that license. *Patrician III* is a trademark of its respective owners. This project is independent of them.
