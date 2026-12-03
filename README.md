# HPL Bridge: the HPL renderer museum in Blender

*[Русская версия](README.ru.md)*

Blender sends its scene (camera, meshes, materials, lights) to an external process that runs the **original**
HPL engine of Frictional Games (Penumbra, Amnesia) and shows the frame rendered by the game's real renderer, in the
viewport and on **Render → Render Image (F12)**. Each engine version is its own host; renderer code is never
modified. The companion of [blender-xray](../blender-xray) (the X-Ray museum): same protocol shape, same add-on
structure.

Protocol: [doc/protocol.md](doc/protocol.md).

| Exhibit | Renderer | Host | Status |
|---|---|---|---|
| HPL2, Amnesia: The Dark Descent (`FrictionalGames/AmnesiaTheDarkDescent` @ `acc95cd`) | deferred: G-buffer, shadow maps, SSAO, edge smooth, parallax, reflections, bloom (GLSL) | `hosts/hpl2` ([notes](doc/hpl2.md)) | builds on Windows (Visual Studio 2026, Win32) and renders: deferred lighting, the sun with a view-fitted shadow map, SSAO, bloom |
| HPL2, Amnesia: A Machine for Pigs (`FrictionalGames/AmnesiaAMachineForPigs` @ `88f378f`) | the same deferred renderer, later revision | `hosts/hpl2` ([notes](doc/hpl2.md)) | builds and renders, as TDD |
| HPL1, Penumbra: Overture (`FrictionalGames/HPL1Engine` @ `5e441bb`) | forward, per-light passes, stencil shadow volumes, Cg | `hosts/hpl1` ([notes](doc/hpl1.md)) | builds on Windows and renders: textures, per-light passes, stencil shadows; dependencies are submodules + import libraries from the installed game |

## Screenshots

The same Blender scene ([Amazon Lumberyard Bistro](https://developer.nvidia.com/orca/amazon-lumberyard-bistro),
exterior, 1296 objects, 2.8 M triangles; `BistroHPLTest.blend`) rendered by F12 in each engine:

| HPL1, Penumbra: Overture | HPL2, Amnesia: The Dark Descent | HPL2, Amnesia: A Machine for Pigs |
|---|---|---|
| ![HPL1](_example/hpl1.png) | ![HPL2 TDD](_example/hpl2tdd.png) | ![HPL2 AMFP](_example/hpl2amfp.png) |
| forward renderer, stencil shadow volumes | deferred renderer, the sun's shadow map fitted to the view | the same, later revision of the renderer |

The test scene is stored with Git LFS (`resources/`, `*.blend`): run `git lfs install` before cloning, or
`git lfs pull` after it.

## What it does

- The add-on is a Blender 4.2+ extension with the render engine **HPL (museum)**: the viewport in Rendered mode and
  F12 both show frames from the engine.
- Scene: meshes go from memory (per material, the engine computes tangents), the Principled BSDF Base Color and
  Normal become an HPL `.mat` with textures, point and spot lamps become HPL lights, area lamps become HPL2 box
  lights, the Blender **Sun** becomes a far shadow-casting spot (HPL has no directional light), the World colour
  gives the background and the ambient box light. A game material can be set per material with the custom
  property `hpl_material` (e.g. `wood_planks_01.mat`).
- Stage: an empty world with the Blender scene, or any map of the game (`maps/…`) plus the scene objects.
- Updates are incremental: moving an object sends only its matrix, editing a mesh rebuilds only that object,
  changing a lamp sends only lights.
- The UI follows Blender's interface language: English, Russian, Ukrainian, German, French, Spanish, Japanese,
  Simplified Chinese ([`i18n.py`](addon/hpl_bridge/i18n.py)).

## Layout

```
addon/hpl_bridge/    Blender 4.2+ extension (RenderEngine "HPL (museum)")
hosts/common/        protocol side in C++98: TCP server, JSON, frame in shared memory (Windows and POSIX)
hosts/hpl2/          hplBridge for HPL2 (CMake: engine as a static library + host), compat/, patches/
hosts/hpl1/          hplBridge for HPL1
build.bat, build.ps1 environment check, sources, build and runtime layout in one command
test.bat, test.ps1   add-on tests (unit, native protocol, inside Blender)
tests/               the tests
tools/fake_host.py   a host without an engine (sky and floor grid from the camera)
tools/test_client.py protocol check without Blender
museum/              engine sources as git submodules (FrictionalGames repositories);
                     museum/libs: AngelScript 2.7.1b, Newton 1.53 SDK, SDL_image 1.2 for HPL1
runtime/, build/     built hosts and build trees (not in the repository)
doc/                 protocol, per-exhibit notes
```

## Quick check without the engine

1. Install the add-on: Blender → Edit → Preferences → Get Extensions → Install from Disk… → a zip of
   `addon/hpl_bridge` (`build.bat` makes `runtime\hpl_bridge.zip`).
2. `python tools\fake_host.py`
3. In the add-on preferences: Host = Attach, port 47011, Runtime folder = any folder. Render Engine =
   HPL (museum), viewport → Rendered. A floor grid with red X and green Y axes appears, matching Blender's grid.

## With Penumbra: Overture

`build.bat -Exhibit hpl1 -PenumbraGame "C:\...\Penumbra Overture"` - the dependencies HPL1 was released without
are assembled from submodules and the game's own DLLs ([details](doc/hpl1.md)).

## With Amnesia

1. Requirements: git, Visual Studio 2022 or newer with C++ for Win32 and its C++ CMake tools, the installed game
   (Steam/GOG; its `resources.cfg`, shaders, textures and DLLs are used, nothing is changed).
2. `git clone --recursive <this repository>`, then `build.bat -TddGame "C:\...\Amnesia The Dark Descent"`
   (and/or `-Exhibit hpl2-amfp -AmfpGame "C:\...\Amnesia A Machine For Pigs"`). The script checks the environment,
   updates the submodules, applies the build fixes, downloads the matching AngelScript, builds the engine and the
   host and lays out `runtime\<exhibit>` ([details](doc/hpl2.md)).
3. Install `runtime\hpl_bridge.zip`. In the add-on preferences set **Runtime folder** to `runtime`. Choose the
   render engine **HPL (museum)**, the exhibit in Render → HPL, and press F12.

Logs: `runtime\<exhibit>\hpb_addon.log` (add-on) and `runtime\<exhibit>\hpb_host.log` (engine).

## Tests

`test.bat` runs all tests inside Blender; `test.bat -Python python` runs the tests that do not need Blender
(numpy required). Exit code 0 means everything passed.

- `tests/unit`, no Blender: mesh payload, TGA, `.mat` of both engine families, axis conversion, protocol client
  (batches, errors, commands while a frame is pending), session and host command line against the fake host,
  translations (complete and consistent), manifest version.
- `tests/native`: `hosts/common` built with the system C++ compiler and driven by the add-on client (payloads
  back to back, string escaping, frames in shared memory). Skipped on Windows and without a compiler.
- `tests/blender`, inside Blender: scene → host commands (first pass, move sends only a matrix, deletion, winding,
  UV, colour and image textures, normal maps, game materials, spot/area/sun), choosing the sync pass from
  `depsgraph.updates`, registration, and F12 end to end against the fake host.

## License

The add-on and hosts: GPL-3.0-or-later, like the HPL1/HPL2 sources they build. The games' data (shaders,
textures, maps) is not part of this repository and is used from the installed games. The test scene in
`resources/scenes/bistro` is Amazon Lumberyard Bistro (NVIDIA ORCA), CC BY 4.0, see its `LICENSE.txt`.
