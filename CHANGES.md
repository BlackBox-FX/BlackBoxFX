# Changes from NewBlackbox

BlackBox FX is based on [NewBlackbox](https://github.com/ALEX5402/NewBlackbox) at commit
`89b5983`. As required by the Apache License 2.0 (section 4b), this file lists the files that
were changed or added; each modified file also carries a short notice.

## New files

| File | Purpose |
|---|---|
| `Bcore/src/main/cpp/ShaderFx/*` | ShaderFx native library (`libshaderfx.so`): post-processing, render upgrades, heat guard, addons and faster versions of game systems for Celtic Heroes |
| `Bcore/src/main/java/top/niunaijun/blackbox/closecode/ShaderFx*.java` | Loader glue, in-game menu, gestures, config/preset file access, launch guard |
| `app/src/main/res/xml/game_mode_config.xml` | Android game-mode configuration |
| `NOTICE`, `CHANGES.md`, `.github/workflows/build.yml` | Licence notices, this file, CI build |

## Modified files

| File | Change |
|---|---|
| `Bcore/src/main/cpp/Android.mk` | Builds `libshaderfx.so` |
| `Bcore/src/main/cpp/BoxCore.cpp` | Keeps guest processes dumpable in release builds |
| `Bcore/src/main/java/.../closecode/Entry.java` | Loads ShaderFx into Unity games (or the configured packages) |
| `Bcore/src/main/java/.../app/configuration/ClientConfiguration.java` | Disables log uploads to the upstream developer's server |
| `Bcore/src/main/java/.../core/IOCore.java` | Shares the real `Download` folder; fixes pass-through paths collapsing to their prefix |
| `Bcore/src/main/java/.../core/system/BProcessManagerService.java` | Lookup of all processes of a virtual user |
| `Bcore/src/main/java/.../core/system/am/BActivityManagerService.java` | `getRunningAppProcesses` reports every app in the virtual user |
| `Bcore/src/main/java/.../fake/provider/FileProviderHandler.java` | Resolves `file://` and path-style `content://` URIs; copies other content URIs |
| `Bcore/src/main/java/.../fake/service/ActivityManagerCommonProxy.java` | Installs APKs that guest apps ask to install inside the virtual space |
| `Bcore/src/main/java/.../utils/ComponentUtils.java` | Recognises `INSTALL_PACKAGE` and `.apk` `VIEW` intents |
| `app/build.gradle` | Package `top.niunaijun.blackbox.fx` so it installs next to other BlackBox builds |
| `app/proguard-rules.pro` | Keeps `androidx.work` (looked up by reflection) |
| `app/src/main/AndroidManifest.xml` | `largeHeap`, game category, game-mode config |
| `app/src/main/java/.../view/main/BlackBoxLoader.kt` | Implements `requestInstallPackage` (install into the virtual space) |
| `app/src/main/res/values*/strings.xml` | App name "BlackBox FX" |
| `app/src/main/res/xml/setting.xml` | Removes the "Send Logs" (upload) entry |
| `README.md` | Rewritten for BlackBox FX |
| `.gitignore` | Ignores `dist/` |

## Removed files

| File | Reason |
|---|---|
| `.github/workflows/build_and_telegram.yml` | Posted builds to the upstream developer's Telegram; replaced by `build.yml` |
| `.github/FUNDING.yml` | Upstream developer's donation links (not part of the licence terms) |
