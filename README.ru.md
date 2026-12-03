# HPL Bridge: музей рендеров HPL в Blender

*[English version](README.md)*

Blender отправляет свою сцену (камеру, меши, материалы, лампы) внешнему процессу с **оригинальным** движком HPL
Frictional Games (Penumbra, Amnesia) и показывает кадр, нарисованный настоящим рендером игры, во вьюпорте и по
**Render → Render Image (F12)**. Каждая версия движка — свой хост; код рендеров не меняется. Пара к
[blender-xray](../blender-xray) (музей X-Ray): тот же вид протокола и то же устройство аддона.

Протокол: [doc/protocol.md](doc/protocol.md).

| Экспонат | Рендер | Хост | Состояние |
|---|---|---|---|
| HPL2, Amnesia: The Dark Descent (`FrictionalGames/AmnesiaTheDarkDescent` @ `acc95cd`) | отложенный: G-буфер, карты теней, SSAO, edge smooth, параллакс, отражения, bloom (GLSL) | `hosts/hpl2` ([заметки](doc/hpl2.md)) | собирается под Windows (Visual Studio 2026, Win32) и рендерит: отложенное освещение, солнце с картой теней по кадру, SSAO, bloom |
| HPL2, Amnesia: A Machine for Pigs (`FrictionalGames/AmnesiaAMachineForPigs` @ `88f378f`) | тот же отложенный рендер, поздняя редакция | `hosts/hpl2` ([заметки](doc/hpl2.md)) | собирается и рендерит, как TDD |
| HPL1, Penumbra: Overture (`FrictionalGames/HPL1Engine` @ `5e441bb`) | прямой, проходы по лампам, стенсильные тени, Cg | `hosts/hpl1` ([заметки](doc/hpl1.md)) | собирается под Windows и рендерит: текстуры, проходы по лампам, стенсильные тени; зависимости — подмодули + библиотеки импорта из установленной игры |

## Скриншоты

Одна и та же сцена Blender ([Amazon Lumberyard Bistro](https://developer.nvidia.com/orca/amazon-lumberyard-bistro),
экстерьер, 1296 объектов, 2,8 млн треугольников; `BistroHPLTest.blend`), отрендеренная по F12 в каждом движке:

| HPL1, Penumbra: Overture | HPL2, Amnesia: The Dark Descent | HPL2, Amnesia: A Machine for Pigs |
|---|---|---|
| ![HPL1](_example/hpl1.png) | ![HPL2 TDD](_example/hpl2tdd.png) | ![HPL2 AMFP](_example/hpl2amfp.png) |
| прямой рендер, стенсильные теневые объёмы | отложенный рендер, карта теней солнца подогнана под кадр | то же, поздняя редакция рендера |

Тестовая сцена хранится в Git LFS (`resources/`, `*.blend`): перед клонированием выполните `git lfs install`,
или `git lfs pull` после него.

## Что умеет

- Аддон — расширение Blender 4.2+ с движком рендера **HPL (museum)**: и вьюпорт в режиме Rendered, и F12
  показывают кадры движка.
- Сцена: меши уходят из памяти (по материалам, касательные считает движок), Base Color и Normal узла Principled
  BSDF становятся `.mat` HPL с текстурами, точечные лампы и прожекторы — лампами HPL, area-лампы — box-светом HPL2,
  **Солнце** Blender — дальним прожектором с тенями (направленного света в HPL нет), цвет World — фоном и
  окружающим box-светом. Материал игры на материал — свойство `hpl_material` (например `wood_planks_01.mat`).
- Подставка: пустой мир со сценой Blender или любая карта игры (`maps/…`) плюс объекты сцены.
- Обновления точечные: сдвиг объекта — только матрица, правка меша — только этот объект, правка лампы — только лампы.
- Интерфейс на языке Blender: английский, русский, украинский, немецкий, французский, испанский, японский,
  китайский ([`i18n.py`](addon/hpl_bridge/i18n.py)).

## Раскладка

```
addon/hpl_bridge/    расширение Blender 4.2+ (RenderEngine «HPL (museum)»)
hosts/common/        сторона протокола на C++98: TCP-сервер, JSON, кадр в разделяемой памяти (Windows и POSIX)
hosts/hpl2/          hplBridge для HPL2 (CMake: движок статической библиотекой + хост), compat/, patches/
hosts/hpl1/          hplBridge для HPL1
build.bat, build.ps1 проверка окружения, исходники, сборка и раскладка runtime одной командой
test.bat, test.ps1   тесты аддона (модульные, протокол на C++, в Blender)
tests/               тесты
tools/fake_host.py   хост без движка (небо и сетка пола по камере)
tools/test_client.py проверка протокола без Blender
museum/              исходники движков — подмодули git (репозитории FrictionalGames);
                     museum/libs: AngelScript 2.7.1b, Newton 1.53 SDK, SDL_image 1.2 для HPL1
runtime/, build/     собранные хосты и деревья сборки (не в репозитории)
doc/                 протокол, заметки по экспонатам
```

## Проверка без движка

1. Установить аддон: Blender → Edit → Preferences → Get Extensions → Install from Disk… → zip из
   `addon/hpl_bridge` (`build.bat` делает `runtime\hpl_bridge.zip`).
2. `python tools\fake_host.py`
3. В настройках аддона: Host = Attach, порт 47011, Runtime folder — любая папка. Render Engine = HPL (museum),
   вьюпорт → Rendered. Появится сетка пола с красной осью X и зелёной Y, совпадающая с сеткой Blender.

## С Penumbra: Overture

`build.bat -Exhibit hpl1 -PenumbraGame "C:\...\Penumbra Overture"` — зависимости, без которых выложен HPL1,
собираются из подмодулей и DLL самой игры ([подробности](doc/hpl1.md)).

## С Amnesia

1. Нужны: git, Visual Studio 2022 или новее с C++ для Win32 и её «Средства CMake C++», установленная игра
   (Steam/GOG; используются её `resources.cfg`, шейдеры, текстуры и DLL, сама игра не меняется).
2. `git clone --recursive <этот репозиторий>`, затем `build.bat -TddGame "C:\...\Amnesia The Dark Descent"`
   (и/или `-Exhibit hpl2-amfp -AmfpGame "C:\...\Amnesia A Machine For Pigs"`). Скрипт проверяет окружение,
   обновляет подмодули, накладывает правки сборки, скачивает AngelScript нужной версии, собирает движок и хост и
   раскладывает `runtime\<экспонат>` ([подробности](doc/hpl2.md)).
3. Установить `runtime\hpl_bridge.zip`. В настройках аддона **Runtime folder** = `runtime`. Движок рендера
   **HPL (museum)**, экспонат — в Render → HPL, F12.

Журналы: `runtime\<экспонат>\hpb_addon.log` (аддон) и `runtime\<экспонат>\hpb_host.log` (движок).

## Тесты

`test.bat` — все тесты в Blender; `test.bat -Python python` — тесты, которым Blender не нужен (нужен numpy).
Код выхода 0 — всё прошло.

- `tests/unit`, без Blender: меш HPBM, TGA, `.mat` обоих семейств движка, перевод осей, клиент протокола (пачки,
  ошибки, команды во время ожидания кадра), сессия и командная строка хоста против поддельного хоста, переводы.
- `tests/native`: `hosts/common`, собранный системным компилятором C++, против клиента аддона (данные подряд,
  экранирование строк, кадры в разделяемой памяти). Пропускается на Windows и без компилятора.
- `tests/blender`, в Blender: сцена → команды хоста (первый проход, сдвиг — только матрица, удаление, обход
  треугольников, UV, цветные и картинные текстуры, карты нормалей, материалы игры, прожектор/area/солнце),
  выбор прохода синхронизации по `depsgraph.updates`, регистрация и F12 целиком против поддельного хоста.

## Лицензия

Аддон и хосты — GPL-3.0-or-later, как исходники HPL1/HPL2, которые они собирают. Данные игр (шейдеры, текстуры,
карты) не входят в репозиторий и берутся из установленных игр. Тестовая сцена в `resources/scenes/bistro` —
Amazon Lumberyard Bistro (NVIDIA ORCA), CC BY 4.0, см. её `LICENSE.txt`.
