<p align="center">
  <img src="docs/assets/perf.png" alt="Performance" width="100%">
</p>

<p align="center">
  <b>English</b> & <a href="README.ru.md">Русский</a>
</p>

<p align="center">
  <img src="https://img.shields.io/badge/status-OPEN_BETA-c2df77?style=flat-square&amp;labelColor=171d20" alt="Open beta">
  <img src="https://img.shields.io/badge/platform-Windows_x64-8ca6b8?style=flat-square&amp;labelColor=171d20" alt="Windows x64">
  <img src="https://img.shields.io/badge/renderer-DX11_%2F_AVX-8ca6b8?style=flat-square&amp;labelColor=171d20" alt="DirectX 11 / AVX">
</p>

<p align="center">
  <b>Our priorities are to improve performance significantly, add useful new features, and make the engine more stable</b>
</p>

<p align="center">
  <a href="https://github.com/quark-engine-stalker/quark-engine/releases">Download / Releases</a> &
  <a href="#installation-and-requirements">Installation</a> &
  <a href="CHANGELOG.md">Changelog</a> &
  <a href="#documentation">Documentation</a>
</p>

---

## Support and Changelog

We test the engine with **STALKER: Anomaly 1.5.3** and **STALKER: GAMMA 0.9.5.1**.
See [CHANGELOG.md](CHANGELOG.md) for the update history.

## Installation and Requirements

Your CPU must support **AVX**. Install or update the [Microsoft Visual C++ Redistributable x64](https://aka.ms/vs/17/release/vc_redist.x64.exe).

1. Make sure STALKER: Anomaly 1.5.3 and STALKER: GAMMA 0.9.5.1 are installed correctly
2. **Back up** the `Anomaly\bin` and `Anomaly\gamedata` folders as a precaution
3. Download the latest `AnomalyDX11AVX.rar` archive from the [Releases page](https://github.com/quark-engine-stalker/quark-engine/releases) and extract it
4. Copy `AnomalyDX11AVX.exe`, `AnomalyDX11AVX.pdb`, and `nvngx_dlss.dll` to `Anomaly\bin`, replacing the existing files. DLSS only works if `nvngx_dlss.dll` is in the same folder as `AnomalyDX11AVX.exe`
5. Copy the `gamedata` folder from the archive to the root of your `Anomaly` folder (next to `bin`), replacing the existing files
6. Open **Anomaly Launcher** through MO2 (Mod Organizer), enable **Support for AVX CPU** and **Delete Shader Cache**, then start the game. The engine will recompile the shaders on the first launch
7. To open the engine's control panel, type `quark_panel` in the console or press `Fn + F10` for ImGui. The panel includes settings for REFLEX, DLSS, FSR, and more

We recommend keeping the default graphics settings. If you run into any errors, send us a report on Discord and attach the logs from `AppData\Roaming\QUARK-ENGINE\ERROR`.

<p align="center">
  <img src="docs/assets/install-replace.png" alt="Replacing files" width="655">
  <img src="docs/assets/gamedata.png" alt="Replacing gamedata" width="655">
  <img src="docs/assets/Launcher.png" alt="Starting the game with Anomaly Launcher" width="655">
</p>

## Source Code and Building

```text
quark-engine/
├── src/                 # Main engine source code
│   ├── 3rd party/       # Third-party libraries and their source code
│   └── QUARK-ENGINE.sln
├── sdk/                 # Headers, codec sources, and libraries used for linking
├── docs/assets/         # README assets and installation illustrations
├── licenses/            # License texts for dependencies
├── CHANGELOG.md         # Version history in English
├── CHANGELOG.ru.md      # Version history in Russian
└── License.txt          # X-Ray distribution terms
```

The main build configuration is **`DX11-AVX | x64`**. The [build guide](BUILDING.md) includes the MSBuild command and instructions for building with [GitHub Actions](BUILDING.md#building-with-github-actions).

## Documentation

| Document | English | Русский |
| :--- | :--- | :--- |
| Project overview and installation | [README](README.md) | [README](README.ru.md) |
| Building from source | [Building](BUILDING.md) | [Сборка](BUILDING.ru.md) |
| Version history | [Changelog](CHANGELOG.md) | [История изменений](CHANGELOG.ru.md) |

## License and Source Code

The original X-Ray Engine, developed for the S.T.A.L.K.E.R. game series, is the intellectual property of **GSC Game World**. [License.txt](License.txt) sets out the terms for using, modifying, and distributing the source code.

QUARK-ENGINE is an independent, noncommercial project based on [X-Ray Monolith](https://github.com/themrdemonized/xray-monolith). Its goal is to continue developing and improving the engine.
