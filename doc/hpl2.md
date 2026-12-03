# Экспонаты HPL2: Amnesia: The Dark Descent и Amnesia: A Machine for Pigs

| | `hpl2-tdd` | `hpl2-amfp` |
|---|---|---|
| Исходники | `museum/hpl2-tdd` = FrictionalGames/AmnesiaTheDarkDescent (`acc95cd`) | `museum/hpl2-amfp` = FrictionalGames/AmnesiaAMachineForPigs (`88f378f`) |
| Рендер | `cRendererDeferred`: G-буфер, карты теней, SSAO, edge smooth, параллакс, отражения, bloom | тот же рендер, поздняя редакция (+ цветокоррекция) |
| Шейдеры | GLSL игры (`core/shaders` установленной игры) | то же |
| AngelScript | 2.19.2 | 2.24.1 |
| Правки сборки | — | `0001-scriptarray-cmpfunc-pointer.patch`: `ptr >= 0` → `ptr` (сравнение указателя с нулём — ошибка в новых компиляторах) |

## Как устроен хост

`hosts/hpl2/hpb_host.cpp` создаёт движок как игра (`cLuxBase::InitEngine`): те же статические настройки рендера
(качество теней, параллакс, SSAO, edge smooth, G-буфер 32 бит на 3 текстуры), `CreateHPLEngine(eHplAPI_OpenGL,
eHplSetup_All)`, `resources.cfg` игры, плюс папка сцены аддона. Окно SDL скрыто (`-hpb_show` — показать).

`hosts/hpl2/hpb_world.cpp`:

- мир — `cScene::CreateWorld` (сцена Blender) или `cScene::LoadWorld(map, eWorldLoadFlag_NoGameEntities)` (карта
  игры; сущности игры — двери, предметы, враги — требуют модуля игры и пропускаются движком);
- камера — `eCameraRotateMode_Matrix`, вьюпорт с `eRenderer_Main` (отложенный рендер) и `cPostEffectComposite`
  с bloom, как у `cLuxMapHandler`;
- кадр рисуется во framebuffer ровно размера кадра (текстура `eTextureType_Rect` + depth/stencil — как вьюпорты
  редакторов HPL2), `glReadPixels` из него. G-буферы рендер создаёт размера окна, поэтому кадр не больше окна;
- цикл кадра — `cEngine::Run` без холостого вращения: мир рисуется, только пока ждут кадр.

## Сборка

`build.bat -TddGame "<папка Amnesia TDD>"` (и/или `-Exhibit hpl2-amfp -AmfpGame "<папка AMFP>"`):

1. подмодуль, правки, `HPL2\dependencies.zip` → `build\<экспонат>\dependencies`;
2. AngelScript той же версии, что в `dependencies.zip`, скачивается с angelcode.com и собирается вместе с движком:
   `angelscript.lib` из архива собран VS2010 (объекты несут `_MSC_VER=1600`, LNK2038 с новыми компиляторами);
   остальные `.lib` архива — библиотеки импорта DLL (SDL2, DevIL, GLEW, OpenAL, Newton, Ogg/Vorbis/Theora, zlib);
3. CMake (`hosts\hpl2\CMakeLists.txt`) Win32: ядро HPL2 статической библиотекой + `hplBridge.exe`;
4. `runtime\<экспонат>\bin`: `hplBridge.exe` + DLL установленной игры, `game_path.txt`.

FBX SDK 2012 (импорт .fbx в редакторах) больше нигде не скачать: вместо `MeshLoaderFBX.cpp` — заглушка-загрузчик
(`compat/hpb_fbx_stub.cpp`, `compat/fbxsdk.h`), игры его не используют.

## Проверено

- Ядро HPL2 (TDD и AMFP) и хост собираются и линкуются GCC 13 под Linux теми же `CMakeLists.txt`
  (библиотеки `dependencies.zip` для Linux x64).
- Хост стартует (Mesa llvmpipe, OpenGL 4.5 compatibility под Xvfb): SDL2, GLEW, создание окна; дальше нужны
  шейдеры игры — их нет в открытых исходниках, только в установленной игре.
- Протокол: общие заголовки (`hosts/common`) против клиента аддона — `tests/native`.

## Не проверено (первая сборка у пользователя)

- Сборка MSVC 14.5 (VS 2026, v145) этого дерева.
- Кадр: ориентация, цвет, размер под-кадра в окне; сверка со снимком игры при той же камере.
- Список DLL установленной игры (SDL2, DevIL, OpenAL32, newton, …) — build.ps1 копирует все `*.dll` из папки игры.
