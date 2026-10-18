# BlackBox FX

**A fork of [NewBlackbox](https://github.com/ALEX5402/NewBlackbox) that adds ShaderFx: client-side graphics upgrades for Unity games running inside the virtual space.**

BlackBox FX is a virtual space app (no root required): you add apps to it from your phone and run them inside it. For Unity games that render with OpenGL ES, ShaderFx can make them look better:

| | |
|---|---|
| **Post-processing** | Contrast-adaptive sharpening, bloom, ambient occlusion, depth of field, sky-tinted haze, colour grading, `.cube` LUTs, vignette, debanding |
| **HUD-aware** | Effects are applied before the game draws its interface, so menus and text stay crisp |
| **Rendering upgrades** | 32-bit colour instead of 16-bit, MSAA, 16x anisotropic + trilinear texture filtering |
| **Unity settings** | Frame-rate cap above 30 fps, longer shadow distance, more per-pixel lights (optional) |
| **In-game menu** | 3-finger tap opens a settings panel: presets, frame rate, every shader value as a slider, live FPS / GPU time / battery temperature |
| **Heat guard** | Steps the frame rate down automatically when the battery gets warm |
| **Safe mode** | If a game keeps closing right after launch (for example after a game update), ShaderFx falls back to its simplest mode by itself |

ShaderFx only changes what is drawn on **your** screen. It does not read or change game memory, game logic or network traffic. No game files are included in this repository or its releases.

> **Use at your own risk.** Many online games' terms of service forbid modifying the game client, whatever the modification does. Check the rules of any game you use this with. This project is not affiliated with or endorsed by any game developer or publisher.

## Download

Get the APK from the [Releases](../../releases) page (`arm64-v8a` for almost all current phones). It installs as **BlackBox FX** next to any other BlackBox app.

## Using ShaderFx

1. Open BlackBox FX and add a game from your installed apps.
2. Launch the game from BlackBox FX. ShaderFx switches on automatically for Unity games.
3. In game:
   * **3-finger tap**: open / close the settings menu
   * **4-finger tap**: effects on / off (quick before/after comparison)

Settings and shaders live in `Download/ShaderFx/` on the phone and are reloaded while you play:

| File | Purpose |
|---|---|
| `config.txt` | All settings, including `packages=` (`auto` = every Unity game, or a list of package names) |
| `*.frag` | Presets (GLSL ES 3.00). Bundled: `beautiful`, `cinematic`, `vivid`, `clarity`, `debug_depth`. Write your own; `README.txt` in the folder documents the inputs |
| `*.cube` | Colour LUTs (Adobe/Resolve 3D LUT format) |
| `last_error.txt` | Appears if a preset fails to compile (the previous shader keeps running) |
| `safe_mode` | Present while safe mode is on; delete it or use the menu to leave safe mode |

Logs: `adb logcat -s ShaderFx` shows what was applied, plus FPS and per-stage GPU timings every 5 seconds.

### Requirements and limits

* Android 7.0+ (tested on Android 16, Adreno 730). arm64 recommended.
* Unity games using OpenGL ES 3. Games rendering with Vulkan are not supported yet.
* Some Unity engine options may not exist in a given game (engine code stripping); ShaderFx skips those.

## Other changes from NewBlackbox

* APKs that guest apps ask to install are installed inside the virtual space (instead of opening the system installer).
* Guest apps can see the other apps running in the same virtual space.
* Release builds keep guest processes inspectable by same-user tools (dumpable).
* The phone's `Download` folder is shared with guest apps.
* `largeHeap`, Android game-mode configuration, and the game app category for the host app.
* **Crash/debug log uploads to the upstream developer's server are disabled.** Logs never leave the device.

Full list of modified files: [CHANGES.md](CHANGES.md).

## Building

Requirements: JDK 21, Android SDK 35, NDK `29.0.13846066`.

```bash
./gradlew :app:assembleRelease
```

APKs are written to `app/build/outputs/apk/release/`. Release builds are signed with the debug key unless you configure your own signing.

## Credits and licences

* **[NewBlackbox](https://github.com/ALEX5402/NewBlackbox)** by ALEX5402, which this fork is based on.
* **BlackBox** (niunaijun), the original virtual engine, and the projects it credits (VirtualApp, VirtualAPK, BlackReflection, FreeReflection).
* **[Dobby](https://github.com/jmpews/Dobby)** (Apache 2.0) for native hooking, **[xDL](https://github.com/hexhacking/xDL)** (MIT) for symbol lookup.

BlackBox FX is distributed under the Apache License 2.0, like NewBlackbox. See [LICENSE](LICENSE) and [NOTICE](NOTICE).

```
Copyright 2022 BlackBox
Modifications copyright 2026 the BlackBox FX contributors

Licensed under the Apache License, Version 2.0 (the "License");
you may not use this file except in compliance with the License.
You may obtain a copy of the License at

   http://www.apache.org/licenses/LICENSE-2.0

Unless required by applicable law or agreed to in writing, software
distributed under the License is distributed on an "AS IS" BASIS,
WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
See the License for the specific language governing permissions and
limitations under the License.
```
