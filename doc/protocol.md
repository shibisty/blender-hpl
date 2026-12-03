# HPB — протокол Blender ↔ хост рендера HPL (версия 0)

Тот же протокол, что XRB у blender-xray (строки JSON по TCP + кадр в разделяемой памяти), со своим magic кадра,
своей системой координат и своим форматом мешей. Один хост = один процесс одной версии движка (`hpl1`, `hpl2-tdd`,
`hpl2-amfp`). Аддон запускает хост в папке игры, подключается к нему и запрашивает кадры.

## Транспорт

- TCP `127.0.0.1:<port>`; порт выбирает аддон и передаёт ключом `-hpb_port <port>`.
- Сообщение = одна строка JSON в UTF-8, конец — `\n`.
- Если в сообщении есть поле `"bytes": N`, сразу после `\n` идут N байт данных (меш `object.put`).
- На каждый запрос с полем `id` хост отвечает строкой `{"id": <id>, "ok": true|false, ...}`;
  при ошибке — `"error": "<текст>"`. Запросы без `id` — без ответа.
- Хост выполняет команды в главном потоке движка, между кадрами, в порядке прихода.

## Запуск хоста

```
hplBridge.exe -hpb_port 47011 -hpb_data <папка сцены> -hpb_w 1920 -hpb_h 1080 -hpb_log <файл>
              [-hpb_show] [-hpb_shadow_quality 0..2] [-hpb_parallax 0|1]          (HPL2)
              [-hpb_material_quality 0..4] [-hpb_shadow_quality 0..2]             (HPL1)
```

Рабочая папка — папка игры (там `resources.cfg`: шейдеры, текстуры, карты игры). `-hpb_data` — папка, куда аддон
пишет материалы и текстуры сцены; хост добавляет её в ресурсы движка. `-hpb_w/-hpb_h` — размер окна: буферы
рендера создаются этого размера, кадр больше окна хост уменьшает (аддон перезапускает хост побольше для F12).

## Система координат

Пространство HPL: Y вверх, правая система (OpenGL), метры. Из Blender (Z вверх, правая): `P = (x, z, -y)` —
поворот на −90° вокруг X, без отражения.

Матрицы — 16 чисел по строкам `hpl::cMatrixf` (векторы-столбцы, перенос в последнем столбце: `m[3], m[7], m[11]`).
Мировая матрица объекта = `P · M_blender`: локальные оси объекта остаются осями Blender. Поэтому вершины мешей
идут в локальных координатах Blender без перестановки, а прожектор светит по своей локальной −Z (как в Blender и
в HPL). Лицевые грани HPL — по часовой стрелке (`glFrontFace(GL_CW)`), аддон разворачивает треугольники Blender.
Текстурная `v` — сверху (`v_hpl = 1 − v_blender`).

## Кадр в разделяемой памяти

Имя отображения приходит в ответе `frame` (`"shm"`): Windows — `Local\hpb_<port>_<n>`; на Linux (проверочная
сборка, тесты) — файл `/dev/shm/hpb_<port>_<n>`. Если кадр не помещается, хост создаёт новое отображение
(номер растёт) — клиент переоткрывает по имени.

```
struct hpb_frame_header          // 64 байта, little-endian (как xrb_frame_header)
{
    u32 magic;        // 'HPBF' = 0x46425048
    u32 version;      // 0
    u32 header_size;  // 64
    u32 capacity;     // байт на один буфер
    u32 front;        // 0|1 — буфер с последним готовым кадром
    u32 seq[2]; u32 w[2], h[2];
    u32 format;       // 1 = RGBA32F
    float ms[2];      // время от запроса до готового кадра, мс
    u32 reserved[2];
};
// буфер i: смещение header_size + i*capacity
```

RGBA32F, строки **снизу вверх**, значения — пиксели экрана игры (HPL считает в гамма-пространстве). С `linear: 1`
хост переводит их в линейные (sRGB EOTF); аддон просит `linear: 1`, а для точного цвета нужен вид **Standard**.

## Команды

| cmd | поля | ответ |
|---|---|---|
| `hello` | `client`, `proto` | `engine` (экспонат), `proto`, `renderer` (`deferred`/`hpl1`), `level`, `levels` (карты игры), `screen` [w, h] |
| `stage` | `level` — путь карты (`maps/…map`, `.dae` для HPL1) или "" | ответ после загрузки; "" — пустой мир сцены Blender |
| `status` | — | `level`, `level_ready`, `frame`, `objects`, `lights`, `w`, `h`, `bbox` (min xyz, max xyz) |
| `camera` | `pos[3]`, `dir[3]`, `up[3]`, `fov` (верт., град.), `near`, `far` | без ответа, если нет `id` |
| `env` | `background[3]`, `ambient[3]`, `ssao`, `edge_smooth`, `shadows`, `bloom`, `reflection`, `fog`, `fog_range[2]`, `fog_color[3]` | `ok` |
| `frame` | `w`, `h`, `settle` (кадров дождаться), `linear` (0/1) | `shm`, `buf`, `w`, `h`, `seq`, `ms` |
| `object.put` | `oid`, `xform[16]`, `cast` (0 — не отбрасывает тень, по Ray Visibility > Shadow), `rescan` (1 — аддон записал новые файлы), `bytes` + меш HPBM | `ok` |
| `object.xform` | `oid`, `xform[16]` | без ответа, если нет `id` |
| `object.remove` | `oid` | `ok` |
| `light.put` | `lid`, `type` (`point`/`spot`/`box`), `xform[16]`, `color[4]` (rgb + доля блика), `radius`, `fov` (рад), `aspect`, `near`, `shadow`, `gobo`; box: `size[3]`, `blend_add` | `ok` |
| `light.remove` | `lid` | `ok` |
| `sun` | `dir[3]` (куда светит), `color[3]`, `shadow` (0 — без теней, Sun > Shadow в Blender); или `off: 1` | `ok` |
| `scene.clear` | — | `ok` |
| `rescan` | — | заново просмотреть папку сцены |
| `quit` | — | `ok`, затем выход |

`settle`: HPL2 копит освещение по кадрам меньше X-Ray, но у карт игры есть мерцающие лампы, туман, частицы —
для F12 по умолчанию 8 кадров, для вьюпорта 1.

### Солнце и окружающий свет

Направленного света в HPL нет. Солнце Blender — дальний прожектор с тенями, который накрывает габариты сцены
(центр габаритов − dir · 4R, угол по радиусу). Окружающий свет HPL2 — box-свет (`Add`) вокруг всего, как
ambient на картах Amnesia; в HPL1 — `cRenderer3D::SetAmbientColor`. Area-лампа Blender в HPL2 — box-свет своего
размера (в HPL1 их нет).

## Меш HPBM (`object.put`)

```
u32 magic 'HPBM' = 0x4D425048, u32 version = 1, u32 submeshes
на каждый submesh:
  u32 flags (1 — двусторонний), u32 n_name, char name[n_name] — файл материала (.mat) в ресурсах движка,
  u32 vertices, u32 indices,
  float pos[3·vertices], float normal[3·vertices], float uv[2·vertices], u32 index[indices]
```

Касательные считает движок (`eVertexCompileFlag_CreateTangents`), раскладка вершин — как у его загрузчиков
(.msh/.dae): позиция, нормаль, цвет, uv, касательная. HPL1 ещё строит рёбра и «двойной» буфер для стенсильных теней.

## Материалы и текстуры

Аддон пишет в папку сцены `.mat` движка (HPL2: `SolidDiffuse`/`Translucent`; HPL1: `Diffuse`/`Bump`/
`BumpSpecular`/`Alpha`) и текстуры: файл изображения как есть, если движок его читает (png, jpg, tga, dds, bmp),
иначе TGA из пикселей Blender. Имена — по содержимому (`hpb_m_<hash>.mat`, `hpb_t_<hash>.<ext>`,
`hpb_c_<rgb>.tga`), поэтому кэш движка по имени не мешает правкам. Свойство материала `hpl_material` — взять
`.mat` игры (например `wood_planks_01.mat`), сцена тогда рисуется материалами Amnesia/Penumbra.
