# Building QUARK-ENGINE

**English** / [Русский](BUILDING.ru.md)

## Building with GitHub Actions

1. Fork [QUARK-ENGINE](https://github.com/quark-engine-stalker/quark-engine). Open the **Actions** tab in your fork and enable GitHub Actions if prompted
2. Select **Build QUARK-ENGINE**, click **Run workflow**, choose a branch, and start the build. GitHub builds QUARK-ENGINE from the selected branch of your fork. No SSH or custom secrets are required
3. Once the build succeeds, open the workflow run and download `QUARK-ENGINE-DX11-AVX-x64-<SHA>` from **Artifacts**. The `<SHA>` in the archive name is the hash of the commit used for the build. The archive is available for 14 days

The archive contains only `AnomalyDX11AVX.exe` and its matching `AnomalyDX11AVX.pdb`. The run summary lists the SHA-256 hashes of both files.

Pushes to `main` that change `src/`, `sdk/`, or `.github/workflows/build.yml` also trigger a build.

## Tools

- Windows x64.
- Visual Studio 2026 with the **Desktop development with C++** workload.
- **MSVC v145**, x64/x86 build tools; the projects use this toolset.
- Windows 10/11 SDK.
- **C++ ATL** and **C++ MFC** components for v145.
- Git to obtain and update the source code.

See [src/MsvcToolset.props](src/MsvcToolset.props) for the local build requirements. Use MSVC **14.52.37025**.

Dependencies are included in this source tree; an additional `git submodule update` is not required. LuaJIT, OpenAL Soft, LuaBind, ODE and codecs with included projects are built from source. Required prebuilt link libraries are located in `sdk/libraries/x64` and `src/3rd party/stackwalker/lib`.

## Getting the source code

```powershell
git clone https://github.com/quark-engine-stalker/quark-engine.git
cd quark-engine
```

## Building with Visual Studio

1. Open **`src/QUARK-ENGINE.sln`**.
2. Select the **`DX11-AVX`** configuration and **`x64`** platform.
3. From the **Build** menu, select **Build Solution**.

The internal projects use `ReleaseR4-AVX` and `Release-AVX`; the solution already provides the required configuration mappings. The configuration name is retained for compatibility, but the main build uses **AVX**.

## Building with MSBuild

Open **Developer PowerShell for VS 2026** at the repository root:

```powershell
msbuild "src\QUARK-ENGINE.sln" /t:Build /p:Configuration=DX11-AVX /p:Platform=x64 /p:PlatformToolset=v145 /m:4 /p:CL_MPCount=4
```

Adjust the number of parallel processes to fit the available memory. Use the same command for subsequent builds; for a full rebuild, replace `/t:Build` with `/t:Rebuild`.

Building individual `.vcxproj` files outside the solution context may fail to locate `Common.props`: relative paths are defined through `$(SolutionDir)`.

## Build output

The main output files are:

```text
_build/_game/bin_dbg/AnomalyDX11AVX.exe
_build/_game/bin_dbg/AnomalyDX11AVX.pdb
```

Other projects also create intermediate `.lib` and `.obj` files in `_build`. These files are excluded from Git.

To use the build in the game, replace the corresponding files in **`Anomaly\bin`** as shown in the [README](README.md#installation-and-requirements). If the `.pdb` is used for diagnostics, it must match that exact `.exe`.

## Building with the Tracy profiler

A separate build for profiling the engine and Lua scripts with [Tracy](https://github.com/wolfpld/tracy) 0.14.1. The Tracy client is located in `src/3rd party/tracy` and is compiled only into this build; the regular `.exe` does not contain it. It can be built only with MSBuild:

```powershell
msbuild "src\QUARK-ENGINE.sln" /t:Build /p:Configuration=DX11-AVX /p:Platform=x64 /p:PlatformToolset=v145 /p:QuarkTracy=true /m:4 /p:CL_MPCount=4
```

Output:

```text
_build/_game_tracy/bin_dbg/AnomalyDX11AVX.exe
_build/_game_tracy/bin_dbg/AnomalyDX11AVX.pdb
```

Intermediate files go to separate folders with the `_tracy` suffix, so the regular build is not rebuilt afterwards.

Recording a profile:

1. Download Tracy 0.14.1 for Windows from the [release page](https://github.com/wolfpld/tracy/releases/tag/v0.14.1) and run `tracy-profiler.exe`. The profiler version must match the client version.
2. Replace the `.exe` and `.pdb` in `Anomaly\bin` with the Tracy build and start the game.
3. In the Tracy window, select `AnomalyDX11AVX` and click **Connect**. The engine collects no data until a profiler connects. Only connections from the same computer are accepted.

Additionally:

- When the game (MO2) runs as administrator, Tracy also collects CPU samples and context switches.
- The console command `tracy_alloc 1` sends every memory allocation with its call stack to Tracy. This slows the game down noticeably.
- To see individual Lua functions in the profile, mark a mod's scripts with `src/tools/tracy/prof_event_marker_gui.py`. It inserts `PROF_EVENT_BEGIN`/`PROF_EVENT_END` and keeps a `.bak` next to every file for restoring. Marked scripts also work in the regular build, but slower, so remove the markers after profiling.
