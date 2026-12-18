# Changelog

**English** & [Русский](CHANGELOG.ru.md)

VER 1.5.5 [BUG FIXES]

NEW:

- Added support for Shader Bus 7 [ported from [SSS24-MT](https://github.com/themrdemonized/xray-monolith/tree/SSS24-MT)]
- Added support for SSS24, including thermal scopes, contact shadows, and Ambient Occlusion [ported from [SSS24-MT](https://github.com/themrdemonized/xray-monolith/tree/SSS24-MT)]
- Added support for Atmospherics and water shaders

FIXES:

- Fixed a crash when loading a save if an item's parent object is missing due to a removed mod
- Fixed incorrect engine behavior with certain detectors [turned out to be an engine bug after all]
- Fixed numerous visual bugs

VER 1.5.4 [BUG FIXES & PERFORMANCE]

NEW:

- Added QUARK MEMORY MANAGEMENT [BETA] - automatic resource management, freeing unused data during gameplay and cleaning up other garbage when transitioning between locations.
> The engine monitors game resource usage, takes the amount of available RAM into account, and automatically adjusts the cleanup intensity. When switching locations, QMM determines which models may be needed in the next location and releases unneeded resources from the previous one. During gameplay, it gradually clears cached sounds, weather textures, and other resources that have not been used for a long time.
> The longer you play, the more frequently you transition between locations, and the greater the variety of resources in your modpack, the greater the potential RAM savings (keep in mind that frequently used data cannot be cleared, and doing so may lead to performance regressions, freezes, or crashes). In tests on vanilla GAMMA 0.9.5.1, RAM usage after transitioning between locations decreased by approximately 32.6% compared to running with QMM disabled. The feature is enabled by default and can be disabled in the QUARK-PANEL settings.
- Added QUARK LUA OPTIMIZER [BETA] - the engine automatically speeds up script and mod execution by reducing unnecessary computations and game object accesses.
> When searching for objects in the game world, such as when recalculating anomalies, selecting NPCs for quests, or cleaning up temporary items, the engine skips empty IDs and filters out unsuitable objects in advance. Scripts that frequently query the properties and states of game objects have also been accelerated. The engine takes changes introduced by mods into account and automatically falls back to standard processing wherever optimization could affect script logic (so as not to fuck anything up). In tests on vanilla GAMMA 0.9.5.1, a full anomaly recalculation took 43–49% less time, while temporary item cleanup took 78–81% less time compared to running with Anti Lag enabled. The feature is enabled by default and can be disabled in the QUARK-PANEL settings.
- Updated the engine's Lua API and gamedata files to support certain mods in accordance with [xray-monolith 2026.11.27](https://github.com/themrdemonized/xray-monolith/releases/tag/2026.11.27)
- Added support for GAMMA 0.9.5.1 [Disable the Anti Lag mod in MO2, this is required for the engine to function correctly]

FIXES:

- Fixed a race condition when updating 3D interface textures in the HUD
- Fixed a crash when loading mod configuration files containing long lines
- Fixed a crash when switching audio output devices in Windows
- Fixed crashes when using AMD FSR 3.1
- Fixed memory handling errors when updating shader data that could cause memory corruption and crashes while rendering game objects
- Fixed a game freeze when restarting the renderer from scripts running in background threads
- Several other minor fixes

OPTIMIZATION:

- Optimized AMD FSR 3.1, reducing the load on the graphics driver
- Several other minor improvements

VER 1.5.3 [BUG FIXES]

NEW:

- Added QUARK-PANEL to ImGui
- Added the ability to bind the opening of QUARK-PANEL through ImGui to a desired key or key combination
- Added Geometry Overdraw to ImGui

FIXES:

- Fixed a crash when refreshing a trader's inventory if an item had no class defined
- Fixed a crash when equipping a modded weapon if its model lacked a shell ejection point
- Fixed a crash when picking up a weapon again after removing its scope while holding it
- Resolved a data race that could cause a crash when changing a model's texture or shader during rendering
- Fixed errors in parsing text animations, console commands, and filters
- Fixed issues with 64-bit address handling and third-party libraries
- Fixed a race condition during NPC updates that could cause a crash when Lua scripts were executed concurrently
- Fixed a rare crash related to the NPC memory system in mutants
- Fixed a crash when colliding with a static object after a nearby physics object had been removed
- Fixed a crash when leaving a location or loading another save if the owner's object list still contained a reference to an object that had changed ownership or been removed
- Fixed excessive culling of distant vegetation
- Fixed several issues in the engine's error logger and updated it to version 2.4
- Ported some fixes from [xray-monolith 2026.11.27](https://github.com/themrdemonized/xray-monolith/releases/tag/2026.11.27)

VER 1.5.2 [BUG FIXES & PERFORMANCE]

NEW:

- Updated the UI and made various minor improvements to QUARK-PANEL (VER 0.2)
- Added a new MODS-INFO section to QUARK-PANEL. Shows how much CPU time (%) each MO2 mod's scripts consume and how much Lua garbage they generate, with detailed breakdowns down to individual scripts and functions. Includes a mod name search feature and has no impact on FPS (**yes, you no longer need Tracy to identify which mods are putting the most load on Lua and how much CPU time they consume**)
- Improved the 'THREADS' section in QUARK-PANEL. Enabling 'Detailed Information' now shows exactly what is putting load on each individual thread, with detailed statistics
- Improved the engine-level ON low-latency mode. With an FPS cap enabled, it reduces latency with G-SYNC and VSync to nearly NVIDIA Reflex levels, without sacrificing FPS. (Test results: G-SYNC, 60 FPS cap == **18.61 → 5.53 ms**, VSync, 60 FPS cap == **21.41 → 8.74 ms**, GPU-BOUND without an FPS cap == **no change**)
- Made minor improvements to DLSS and FSR upscalers
- Added the ability to manually resize QUARK-PANEL and maximize it to fullscreen

FIXES:

- Fixed crashes when rendering weapons in hand and sun shadows
- Fixed crashes caused by loading models while shaders were being unloaded
- Fixed severe FPS degradation after extended gameplay sessions
- Fixed 'Beer from the creator' crashes and NPC inventory (best_weapon) crashes after removing items
- Fixed the game freezing for several seconds when exiting after extended gameplay sessions
- Weapons with missing mod upgrades no longer cause crashes. The missing upgrade is now reported in the log
- Ported several fixes from [xray-monolith 2026.11.21](https://github.com/themrdemonized/xray-monolith/releases/tag/2026.11.21)
- Various other bug fixes I discovered

OPTIMIZATION:

- Distant sun shadows are now updated every other frame
- Moved static object searches for sun shadows to a worker thread (added a new MT option, 'Sun Shadow Statics', in QUARK-PANEL)
- Added precise culling of invisible distant grass

VER 1.5.1 [BUG FIXES & PERFORMANCE]

NEW:

- Added QUARK-PANEL, opened with the `quark_panel` console command (no impact on performance or latency). It lets you configure engine features and track many important metrics
- Added NVIDIA DLSS (DLSS 4.5, DLSS 4 and DLSS 3) and AMD FSR 3.1 (found in QUARK-PANEL). AUTO mode picks the appropriate model based on your GPU generation
- If you have an RTX 2000-3000 series GPU, I recommend DLSS 4 with the Quality preset (I have an RTX 3060 Ti, and in my testing it gives the best FPS-to-quality ratio). DLSS 4.5 has a heavy performance cost, so use it only on RTX 4000-5000 series
- Updated the error logger to version 2.2 (more detailed and accurate crash logging)

FIXES:

- Fixed crashes related to butchering mutant corpses.
- Other bug fixes that I noticed myself.

OPTIMIZATION:

- Grass is now processed across multiple workers (up to 4). Grass visibility and render data are calculated in parallel
- End-of-frame work (rays under NPCs' feet, shooting checks) now runs across multiple workers (up to 4)
- After teleporting or loading a save, grass around the player now appears without frame drops
- Buildings, rocks and trees are now culled for rendering on workers
- The transparent render pass no longer re-walks all static geometry that has no transparent objects
- Highlighting of pickable items now checks only a few meters around the player instead of the entire field of view every frame

VER 1.5.0 [BUG FIXES AND PERFORMANCE]

NEW:

- Added NVIDIA Reflex support (recommended when GPU-bound). While the console is open, the latency in ms is shown at the very top, from the start of frame simulation on the CPU to the end of its render on the GPU (mouse and monitor latency are not included).

Enter in the console (the value persists across restarts):
`r__low_latency off` (disabled, default)
`r__low_latency on` (**recommended**: 1-frame queue and a pause before reading input. Noticeably lower latency (the mouse feels snappier) with no FPS loss, works on NVIDIA & AMD)
`r__low_latency reflex` (true NVIDIA Reflex with even lower latency than `on`, but a slight FPS drop is possible)
`r__low_latency reflex_boost` (Reflex + maximum GPU clocks)

FIXES:

- Fixed crashes related to looting NPC corpses and using weapons taken from them
- Fixed the weapon shadow display in the player's hands
- Fixed freezes when NPCs see an item with incorrect physics, e.g. one that has fallen under the level
- Fixed a game hang that could occur when compiling a shader during gameplay
- Fixed detected data races and memory leaks
- Several other fixes

OPTIMIZATION:

- NPC and A-Life logic now runs on a separate thread in parallel with rendering
- Player scripts (actor updates from mods) now run in parallel with rendering
- Most of the Lua garbage collection and NPC hearing events were moved to a worker
- NPC raycasts, foot placement (IK), and NPC item handling were moved to a worker
- Hit marks on NPC bodies (holes, blood) are calculated on workers
- Distant and invisible NPCs are updated less often
- Reduced overhead in NPC-vs-NPC firefights
- Freezes on NPC spawns almost eliminated
- Fixed freezes on sharp camera movement (e.g. when teleporting around a location)
- Faster save loading and location transitions (i.e. loads faster than before)
- Reduced Lua load in combat (scripts are called less often for repeated sounds, already spotted targets, and enemy checks)
- Lua garbage collection runs less often and takes less time
- Reduced VRAM usage

VER 1.0.2 [BUG FIXES]

FIXES:

- Fixed a crash that occurred when an item pickup animation started immediately after an eating animation (FDDA).
- Fixed a crash caused by the engine calling `net_Destroy` on an object that had not been fully created (e.g. when a monster failed to spawn).
- Fixed visual bugs with thermal scopes.
- Fixed items disappearing from the player's inventory.
- Fixed NPC pathfinding issues that could prevent them from entering buildings and cause them to block each other.
- The hand shadow rendering issue is still present.

MISC:

- Added support for [JitProfiler](https://www.moddb.com/mods/stalker-anomaly/addons/jitprofiler) (requires installation through MO2).
- Added the LuaJIT profilers `jit.profile` for CPU profiling (backported from LuaJIT 2.1 by damiansirbu) and `jit.allocprof` for allocation profiling (designed by damiansirbu).
  Ported and adapted from Xray-Monolith, PR #641:
  https://github.com/themrdemonized/xray-monolith/pull/641
- Ported reliability and sampling improvements for `jit.profile` / `jit.allocprof`, along with `jit.util.gcstat` for Lua garbage collector statistics (by damiansirbu).
  Ported and adapted from Xray-Monolith, PR #670:
  https://github.com/themrdemonized/xray-monolith/pull/670

VER 1.0.1 [BUG FIXES AND PERFORMANCE]

FIXES:

- Fixed a crash shortly after loading a save near artifacts
- Fixed a crash near bloodsuckers and other mutants when the game runs out of video memory
- Fixed a crash when loading a save near a campfire (the root of the problem still lies in the GAMMA Cooking Overhaul mod; the fixes only cover the engine side)
- Fixed crashes when an NPC exits combat state
- Fixed a crash in combat with zombified stalkers (scripts that mistakenly pass an empty value instead of a position or another object no longer crash the game)
- Fixed crashes in the Zone's life simulation (A-Life) when an NPC, monster, or squad disappears
- Fixed a crash at the end of animations with a camera effect (drinking Anabiotic during an emission sometimes caused a crash)
- Fixed full-screen "gibberish characters" while loading a save (with the RTSS/MSI Afterburner overlay enabled, its font was drawn instead of the loading background)

OPTIMIZATION:

- Texture warm-up cache increased from 256 to 512 MB (half for UI, half for models). If video memory is insufficient, the cache shrinks and is freed.
- Sped up script callbacks (gamedata -> axr_main.script): the subscriber list is no longer re-sorted on every call and is taken from a cache instead.
- Faster XML processing in DXML (gamedata -> dxml_core.script). XML files are no longer parsed and rebuilt in Lua if no mod modifies them. In synthetic tests on 142 real XML files from GAMMA (before: 681 ms -> after: 2 ms)
- Sped up the weapon scope check (gamedata -> aaaa_script_fixes_mp.script). (before: up to 62 µs -> after: up to 3.3 µs)
- Sped up the IsWeapon and IsLauncher checks (gamedata -> _g_patches.script). For items that are not weapons, there is one fewer engine call and no memory allocation per call.
- Reduced the load from monsters' per-frame anomaly traversal (gamedata -> aaaa_script_fixes_mp.script). In a test with 60 anomalies and 30 monsters (before: 164 -> after: 110 engine calls per frame)

PORTED AND ADAPTED FIXES:

- Fixed memory corruption and graphical artifacts when a shader declares an engine constant as a single number (weapon blur in Screen Space Shaders).
  Part of the fix ported from Xray-Monolith, PR #736:
  https://github.com/themrdemonized/xray-monolith/pull/736
- Fixed lightning flash accumulating in the sky color while the game is paused.
  Ported from Xray-Monolith, PR #733:
  https://github.com/themrdemonized/xray-monolith/pull/733
- Fixed a UI element's texture color being reset when its color animation is removed.
  Ported from Xray-Monolith, PR #682:
  https://github.com/themrdemonized/xray-monolith/pull/682
- Fixed small changes to a script light source's range being ignored.
  Part of the fix ported from Xray-Monolith, PR #674:
  https://github.com/themrdemonized/xray-monolith/pull/674
- Weapons dropped by NPCs no longer fly off in the direction of the player's gaze (fixed a crash when no actor is present).
  Ported and adapted from Xray-Monolith, commit 6eefc64:
  https://github.com/themrdemonized/xray-monolith/commit/6eefc64
- Added Tracy 0.14.1 (https://github.com/wolfpld/tracy) for profiling the engine and more

VER 1.0 [BUG FIXES AND PERFORMANCE]

FIXES:

- Fixed detected crashes when loading saves and changing screen resolution
- Fixed crashes when opening sound settings (+ gamedata updated, replace it with the latest one from the archive)
- Fixed FPS drop in the PDA when tracking a quest with a target marker
- Fixed 'One Life' mode: all corresponding saves are now deleted after death
- Fixed and improved the engine error logger to version 2.1 (added a feature for the lazy: if the game crashes, the engine's ERROR folder containing the necessary files opens automatically)
- Other crash and bug fixes

OPTIMIZATION:

- NPC skeletons moved to multithreading and overhead reduced (according to tests, 90%+ of the heavy work is already processed on workers)
- Lua- and render-related optimizations
- Improved shadow cache for static objects (walls, lamps, etc.)
- Slightly reduced freeze when taking quests from NPCs
- Several other minor optimizations

ADDED QUARK-SCHEDULER TO THE ENGINE
Especially useful for hybrid CPUs (Intel P & E cores and multi-CCD Ryzen), given that this is a THREAD-BOUND engine.
orchestration_threads on is enabled by default, but you can disable it by typing orchestration_threads off in the console (it's enough to enter it once, and it stays permanent).

How it works:

>> Regular CPUs (Intel & AMD, SINGLE-CCD & SMT): the engine reads core rankings (CPPC on AMD / Turbo Boost Max 3.0 on Intel) and assigns the main thread an ideal processor (a hint to the Windows scheduler) on the first logical processor of the best core. The engine's other threads (workers, driver, sound) are not allowed onto this core, so there is no SMT-set splitting by engine threads and no local cache pollution. Once per second, outside the frame (meaning it doesn't affect the pipeline), the engine checks where the Windows scheduler is actually keeping the main thread and moves the reserve there. If core 'X' stays loaded for 2 seconds in a row (for example, by heavy threads from other software), core 'X' is excluded for 30 seconds and the main thread moves to another core. If CPPC is disabled on AMD and Intel has no Turbo Boost Max 3.0 (so the rankings cannot be read), the engine does not interfere with thread placement.
>> Intel with P/E cores (Alder Lake and newer): the engine distinguishes P-cores from E-cores by core classes. The main thread is allowed to run only on P-cores, and it also gets an ideal processor on the first logical processor of the best P-core. The engine's other threads (workers, driver, sound) run on all remaining cores, both P and E, but do not start on the core where the main thread is running, so the main thread's HT sibling is not occupied by engine threads (+ a cache boost, as I mentioned earlier). Once per second, outside the frame (doesn't affect the pipeline), the engine checks which P-core the Windows scheduler is actually keeping the main thread on and moves the reserve there. If P-core 'X' stays loaded for 2 seconds in a row (for example, by heavy threads from other software), core 'X' is excluded for 30 seconds and the main thread moves to another P-core. If all P-cores are busy, the main thread is temporarily allowed to run on E-cores.
>> AMD Dual-CCD (7900X/7950X/9950X and X3D): the engine picks the one CCD with the largest L3 (on X3D, the V-Cache CCD), and if L3 is equal, the one containing the core with the best CPPC ranking. All engine threads (main thread, workers, driver, sound) run only on this CCD, so there is no inter-CCD latency between the main thread and workers. Within the CCD the logic is the same as on regular CPUs (ideal processor for the main thread on the CCD's best core), and the engine's other threads are not allowed onto that core. If CPPC is disabled, only the CCD affinity remains.
+ On any CPU, the main thread is marked High QoS, which disables its throttling by the Windows scheduler.

VER 0.0.6 [BUG FIXES]

FIXES:

- Fixed ray query lock release when exceptions occur.
- Fixed COM reference leaks in HDAO that kept render targets and the depth buffer alive after their owners were released.
- Fixed a sound object leak when resetting and destroying the trader animation manager.
- Fixed an artifact status string leak in the item information window. Added safe cleanup when XML initialization is incomplete.
- Fixed preloaded textures being retained without an owner.
- Fixed GPU resource leaks during shutdown in the legacy DXGI mode.
- Fixed MSAA and UAV render target restoration after reset.
- Fixed resource release before swap chain recreation.
- Improved repeated cleanup of the 3D Fluid renderer.
- Fixed memory counter overflows and render target size accounting.
- Fixed memory leaks caused by re-registering script callbacks.
- Fixed callback removal by method name and across Lua coroutines.
- Fixed C++ object cleanup when a Lua finalizer fails.
- Fixed the lifetime management of strings and script attachment windows.
- Fixed callback removal while callbacks are being executed.
- Fixed an engine crash when saving during a level transition.
- Fixed a crash during game shutdown in the `CRender` renderer destructor.
- Fixed several crashes occurring during save loading.
- Various other minor fixes.

VER 0.0.5 [AKA MAJOR UPDATE]

OPTIMIZATIONS:

- Optimized NPC memory object lookups using a shared group cache.
- Reduced repeated full scans for objects missing from NPC memory.
- Eliminated full shared-cache invalidation when replacing a single memory entry.
- Reduced redundant memory data preparation within NPC groups.
- Reduced redundant calls and CPU overhead when processing Lua GC objects.
- Optimized batch processing of Lua GC objects with execution time budgeting.
- Parallelized sorting of large render graphs for main geometry and shadows.
- Eliminated unnecessary previous-frame matrix calculations for skeletal objects in rendering passes where shaders do not use them.
- Small batches are processed sequentially, avoiding unnecessary task creation and queue waits when the worker pool is busy.
- Optimized the transfer of positions and other vectors from C++ to Lua.
- Reduced luabind overhead when handling NPC sound events and position queries.
- Reworked the sound cache to allocate memory on demand instead of preallocating the entire cache at startup.
- Limited unnecessary preloading of models, animations, and textures.
- Limited additional retention of preloaded UI textures.
- Improved cleanup of unused models and animation data when unloading levels.
- Optimized loading of 24-bit DDS textures by eliminating redundant intermediate pixel conversions and temporary buffer initialization.
- Accelerated patrol path loading during savegame loading and level transitions, partly by eliminating redundant data moves when building the path registry.
- Accelerated Lua string pattern processing during XML parsing.
- Eliminated redundant texture creation and copying operations on first use.
- Added early asynchronous preparation of PDA and selected HUD item resources before their first appearance, while respecting the shared preload budget.
- Prepared HUD data is now retained after level loading until it is used or the level is unloaded.
- Optimized CPU-side grass preparation in main rendering and shadow passes, reducing redundant classification and repacking of unchanged data across frames and rendering passes.
- Limited the prepared grass cache by memory usage and the amount of new work performed per frame.
- Optimized HUD material lookups for NPC items, eliminating unnecessary animation and GPU resource loading for supported models.
- Optimized NPC sound event handling by eliminating repeated Lua constant lookups.
- Reduced redundant object type checks in AI and gameplay queries, including an unnecessary check when determining an object's relevance to NPC vision.
- Optimized matrix and vector writes in the DX11 renderer.
- Accelerated resource indexing during engine startup and savegame loading.
- Limited the startup metadata cache by memory usage and ensured it is released before initialization completes.
- Reduced redundant validation of cached shader packets during DSGraph construction.
- Optimized large and ordered DSGraph queues while preserving rendering order.
- Eliminated redundant matrix calculations during sun cascade preparation.
- Moved the primary sun shadow sector lookup to the level-loading stage.
- Eliminated redundant clearing of sun shadow working data.
- Reduced unnecessary memory writes when expanding rendering containers.
- The preloaded texture cache now accounts for the available VRAM budget and the estimated video memory footprint of GPU textures.
- Added selective eviction of long-unused textures retained exclusively by the cache.
- Optional texture preloading is now suspended under VRAM pressure, while required texture loading remains unaffected.
- Eliminated repeated full scans of Lua globals when looking up engine callbacks.
- Accelerated callback checks when removing items from dead NPC inventories.

FIXES:

- Fixed redundant empty Lua GC passes after the atomic phase that unnecessarily consumed frame time.
- Fixed worker task waits that could unnecessarily stall the main thread.
- Fixed the retention of unused base models from automatic preloading.
- Fixed sound cache initialization with large memory limits.
- Fixed the shutdown order of background resource preparation before renderer reset and destruction.
- Fixed early HUD requests being dropped when the background model queue was full by reserving queue slots for selected items.
- Fixed retry handling after a background resource preparation request fails.
- Fixed a native crash in `game_object:name()` during hit processing.
- Fixed sun shadow working buffers remaining allocated after level unloading.
- Fixed COM reference leaks involving GPU resources in post-processing and MSAA resolve passes.
- Fixed the release of a temporary COM reference to the 3D scope depth buffer.
- Fixed a COM reference leak involving the source GPU resource during screenshot export.
- Improved synchronization of texture acquisition and release during concurrent worker requests and cache eviction.
- Added input bounds checks when decompressing corrupted or incomplete compressed data, including savegames.
- Reworked the engine's error logger, upgrading it to v2.0.
- Fixed numerous other minor memory leaks.

PORTED AND ADAPTED FIXES:

- Fixed memory corruption when entering text through Lua ImGui.
  Ported from Xray-Monolith, PR #694:  
  https://github.com/themrdemonized/xray-monolith/pull/694
- Fixed an out-of-bounds buffer access in ImGui text fields with hint text.
  Ported from Dear ImGui, commit 5dd8408:  
  https://github.com/ocornut/imgui/commit/5dd8408
- Fixed crashes when no matching overload exists for Lua functions or methods.
  Ported the defensive portion of the fix from Xray-Monolith, PR #674:  
  https://github.com/themrdemonized/xray-monolith/pull/674
- Fixed cleanup of models used by scripted HUD animations.
  Ported and adapted from Xray-Monolith, PR #726:  
  https://github.com/themrdemonized/xray-monolith/pull/726
- Fixed an issue when detaching launched rockets.
  Ported from Xray-Monolith, PR #713:  
  https://github.com/themrdemonized/xray-monolith/pull/713
- Fixed incorrect movement point lookup results for Chimeras and Lurkers when no suitable point is found.
  Ported from Xray-Monolith, PR #710:  
  https://github.com/themrdemonized/xray-monolith/pull/710
- Fixed incorrect misfire state reset when NPCs reload automatic shotguns.
  Ported from Xray-Monolith, PR #717:  
  https://github.com/themrdemonized/xray-monolith/pull/717

VER 0.0.4 [BUG-FIX]

FIXES:

- The test warm‑up of the inventory UI when loading a save has been removed
- The engine crash when throwing `M24 SWS` and `decor_poster5` from the inventory has been fixed
- Corrections have been made to the detected item physics issues
- The movement order of the initial spawn has been fixed when loading a single‑player game

VER 0.0.3 [OPEN BETA]

OPTIMIZATIONS:

- Reduced repeated checks of nearby cover points.
- Optimized cover occupancy and danger zone checks.
- Reduced repeated distance and position calculations in combat AI logic.
- Increased `scheduler_batch_size` from 128 to 512.
- Increased the main-thread scheduler queue reserve from 512 to 4096.
- Switched the class predictor to a more stable `EWMA`, reducing the impact of individual spikes on predictions for an entire section.
- Reduced the buildup of `pending/due` scheduled objects during heavy NPC activity.
- Removed repeated material calculations for dynamic opaque shadow casters.
- Removed repeated material constant lookups when rendering NPCs and other dynamic objects in opaque shadow passes.
- Removed a redundant world-matrix update before shadow rendering.
- Removed redundant preparation of an intermediate matrix when rendering NPC parts attached to the same bone in main and shadow passes.
- Removed unnecessary rendering of objects from large destruction queues in main geometry, local shadows and sun shadows.
- The snapshot of a normal object destruction batch is now stored on the stack without an additional memory allocation.

FIXES:

- Fixed a `pure virtual function call` crash in `seqRender` when a UI ComboBox was destroyed between Update and Render.
- Fixed an `integer divide by zero` crash in skeletal animation calculations when a motion had zero sampled keys.
- Fixed the cause of a large number of false `predicted_heavy` detections and the resulting scheduler deferrals.
- Objects marked for deletion are no longer retained in main and shadow render passes until batch deletion is completed.
- Fixed the use of a stale pointer to the deletion queue when objects were added from callbacks.
- New deletion requests are no longer lost after the current batch finishes processing.
- Fixed a race condition between scheduled-object registration and removal that could result in access to an already deleted object.
- Fixed a DX11 crash when starting light visibility checks.
- Fixed handling of stale GPU queries after a renderer reset.
- Fixed a race condition when cancelling light visibility checks from worker threads.
- Fixed cleanup of GPU queries for shadow-casting objects when a light source is modified or removed.
- Removed a redundant firing-distance calculation within a single check.
- Fixed and optimized the cache used for checking objects in an NPC's path.

VER 0.0.2 [CLOSED BETA]

OPTIMIZATIONS:

- Optimized dynamic object visibility.
- Optimized sun shadow cascades and shadow preparation for dynamic lights.
- Optimized object deletion.
- Optimized bulk object spawning and reduced potential stalls, most noticeable when spawning many NPCs.
- Optimized NPC memory processing, enemy searches and group AI checks.
- Optimized the use of previously calculated data: the engine reuses some results.
- Optimized sound occlusion calculations.
- Optimized the startup and buffering of multiple sounds.
- Reduced unnecessary repeated checks and object lookups.
- Slightly reduced rendering overhead when many NPCs and mutants are in the camera's viewing direction.
- Partially removed duplicate and repeated stalker and mutant NPC / AI work that added overhead to the main thread.
- Other minor memory and cache optimizations.
- Added an adaptive caching system to reduce stalls. **[TESTED]**

  | RAM | Mode |
  | :--- | :--- |
  | **32+ GB** | The engine uses memory more actively. Sounds, models and some resources are prepared in advance and remain cached longer. |
  | **16 GB** | Balanced mode: caches are increased moderately. |
  | **8 GB** | Memory-saving mode. GAMMA may experience stalls due to the large volume of mods and scripts. |

- Parallelized NPC vision preparation.

FIXES:

- Fixed recovery after losing focus: repeated Alt + Tab could freeze the image while sound continued playing.
- Fixed a crash when unloading levels without grass details.
- Fixed some stalls when NPCs died.
- Fixed numerous crashes found during testing.
- Fixed local light rendering.

VER 0.0.1 [CLOSED BETA]

OPTIMIZATIONS AND FIXES:

- Removed DX8/DX9 code and support. Only DX11-AVX2 is supported.
- Updated LuaJIT from 2.0.4 to a newer branch of version 2.0.
- Optimized GC / Lua processing.
- Optimized lighting and shadows.
- Reduced unnecessary CPU pipeline overhead that affected performance.
- Optimized the main thread and parts of multithreaded synchronization.
- Optimized memory handling and allocations.
- Improved save and level loading speed.
- Optimized mathematical and geometric calculations using AVX2 where appropriate.
- Optimized NPC skeletons and animations.
- Fixed identified memory leaks and data races.
- Other minor optimizations and removal of obsolete code.
