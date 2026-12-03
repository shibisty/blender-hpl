# Экспонат HPL1: Penumbra: Overture

| | `hpl1` |
|---|---|
| Исходники | `museum/hpl1` = FrictionalGames/HPL1Engine (`5e441bb`), `museum/penumbra` = FrictionalGames/PenumbraOverture (`6a6953a`) |
| Рендер | `cRenderer3D`: прямой рендер по проходам на источник света, стенсильные тени (shadow volumes), Cg-программы, `cRendererPostEffects` (bloom, motion blur) |
| Шейдеры | Cg игры (`core/programs`; те же лежат в `HPL1Engine/assets/core/programs` под zlib) |
| Качество | `iMaterial::SetQuality` — настройка `ShaderQuality` Penumbra: Very low … Very high |

## Сборка

```
build.bat -Exhibit hpl1 -PenumbraGame "C:\...\Penumbra Overture"
```

Нужна установленная игра — уже для сборки: хост линкуется с теми самыми DLL, с которыми работает игра.

## Зависимости (`deps\hpl1`, собирает build.ps1)

HPL1Engine выложен без папки `dependencies`. build.ps1 собирает её сам, как blender-xray собирает `deps\`:

| Что | Заголовки | Библиотека |
|---|---|---|
| SDL 1.2, SDL_ttf | `dependencies.zip` из `museum/hpl2-tdd` | импорт из `SDL.dll`, `SDL_ttf.dll` игры |
| SDL_image 1.2 | `museum/libs/sdl_image-1.2` = libsdl-org/SDL_image, ветка `SDL-1.2` (`2ffb2e3`) | импорт из `SDL_image.dll` игры |
| NVIDIA Cg | `dependencies.zip` | импорт из `cg.dll`, `cgGL.dll` игры |
| Newton Game Dynamics 1.53 | `museum/libs/newton-1.53` = RobQuistNL/GMNewton (`c7f3cc8`, `DLL/NewtonSDK/1.53` — SDK 1.53 целиком) | импорт из `newton.dll` игры |
| OpenAL, Ogg/Vorbis | `dependencies.zip` | импорт из DLL игры |
| OALWrapper | `dependencies.zip` (исходники) | собирается вместе с движком |
| AngelScript 2.7.1b | `museum/libs/angelscript-2.7.1b` = m-amazirh/PenumbraOvertureBuildProject (`8f3ebad`, `dependencies_sources/angelscript-2.7.1b`) | собирается вместе с движком (в игре он слинкован статически) |
| GLee | в дереве HPL1 | собирается вместе с движком |

Библиотеки импорта: `dumpbin /exports <dll игры>` → `.def` → `lib /def /machine:x86`. Если какой-то DLL в папке игры
нет, берётся библиотека импорта того же DLL из `dependencies.zip` (или `Newton.lib` из SDK 1.53).

Версии проверены по API, которым пользуется HPL1: `asIScriptEngine::AddScriptSection/Build/Discard`,
`asOBJ_CLASS_CDA`, `asBEHAVE_ASSIGNMENT` — AngelScript 2.7.1b (в HPL2 уже 2.19 с модулями); `NewtonContact`,
`NewtonAddBodyImpulse`, `NewtonCreateBox` с 5 аргументами — Newton 1.53 (в HPL2 — 2.00, в ScummVM — 2.36 с
переписанным движком). Все файлы физики HPL1 компилируются с `Newton.h` 1.53 без ошибок.

## Как устроен хост

`hosts/hpl1/hpb_host1.cpp` создаёт `cGame` как `cInit::Init` Penumbra (`PenumbraOverture/Init.cpp`): те же
переменные окна, качество материалов, `resources.cfg` игры, bloom. Отличия от хоста HPL2 — от самого HPL1:

- HPL1 рисует в окно и всё считает от размера окна (scissor-прямоугольники ламп, постэффекты). Кадр рисуется
  размером окна в свой framebuffer (цвет + depth24/stencil8 — стенсильным теням нужен stencil), который хост
  привязывает на время `cScene::Render`; камера — с пропорциями запрошенного кадра; затем кадр масштабируется до
  запрошенного размера (усреднение при уменьшении, билинейно при увеличении);
- у `cCamera3D` только углы Эйлера: направление и «верх» камеры переводятся в yaw/pitch/roll;
- box-света нет: окружающий свет — `cRenderer3D::SetAmbientColor`, area-лампы Blender пропускаются;
- меши: тот же набор вершин, что у загрузчика Collada HPL1 + рёбра и треугольники (`cMath::CreateEdges`,
  `CreateTriangleData`) и `CreateShadowDouble` для стенсильных теней.

## Проверено

- `hpb_host1.cpp` и физика HPL1 компилируются (GCC, `-fsyntax-only`) против заголовков HPL1Engine, SDL 1.2 и Cg из
  `dependencies.zip`, Newton 1.53. Заголовок AngelScript 2.7.1b GCC не принимает (двухфазный поиск в шаблоне
  `asSMethodPtr`) — MSVC с `/permissive` принимает, сборка идёт под MSVC.

## Не проверено

Сборка MSVC 14.5 (VS 2026) дерева 2007 года (`/Zc:forScope-`, `/permissive` включены заранее), AngelScript 2.7.1b
на новом MSVC, запуск, кадр.
