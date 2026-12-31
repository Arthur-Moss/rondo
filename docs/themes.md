# Темы Now Playing

Тема — папка на microSD с manifest, JSON-сценами и ресурсами. Готовый пример находится в `native/assets/theme-examples/aurora` и в артефакте прошивки как `theme-examples/aurora`.

Скопируйте папку `aurora` в `Rondo/themes/` на карте. Должно получиться:

```text
Rondo/themes/aurora/
├── theme.json
├── now_playing.json
└── badge.png
```

Выберите **Settings → Theme → Now Playing theme → Aurora**. Вариант **standard** отключает пакет. При ошибке manifest или сцены открывается встроенный Now Playing.

## Manifest

```json
{
  "version": 1,
  "name": "Aurora",
  "scenes": {
    "nowPlaying": "now_playing.json"
  }
}
```

Путь к сцене относительный, без `..`. Изображения указываются относительно JSON-сцены: `"path": "badge.png"`.

## Сцена

Корень содержит `version: 1`, `id`, необязательные `menu`, `vars`, `palette` и массив `components`.

- `frame`: `x`, `y`, `w`, `h`, `right`, `bottom`; выражения используют `screen`, `parent`, `textScale`, переменные и геометрию по `id`.
- `group`: `children`, `padding`, `clip`, `layout` с `direction`, `gap`, `align`, `crossAlign`.
- Содержимое: `rect`, `gradient`, `text`, `icon`, `image`, `artwork`, `statusIcons`, `progress`, `button`, `list`.
- `visible` принимает flag-binding или условия `not`, `all`, `any`. Текст читается через `bind`; числа expressions — через number bindings.
- В playback-сцене экранные кнопки являются индикаторами. Колесо, ОК, долгий ОК, Back/Menu и транспортные кнопки используют поведение Now Playing.

`list` принимает статические `items` с `text`/`bind`, `icon`, `action` или `"bind": "queue"` и action с индексом пункта. Долгий ОК открывает список, чей `id` указан в корневом `menu`. Доступные действия меню: `startScrub`, `openQueue`, `toggleShuffle`, `cycleRepeat`, `openSleepTimer`, `openChapters`, `addBookmark`, `openBookmarks`, `openBookSpeed`, `backToMusic`; для очереди — `playQueueItem`.

## Движение

```json
"transition": {
  "on": "visible",
  "duration": 180,
  "distance": 12,
  "axis": "y",
  "easing": "easeOutCubic"
},
"animation": {
  "property": "opacity",
  "from": 0.55,
  "to": 1,
  "duration": 1200,
  "repeat": true,
  "alternate": true,
  "easing": "easeInOutCubic"
}
```

`transition.on` может быть `visible`; строки `track` и `chapter` сохраняют существующие переходы групп. `animation.property`: `opacity`, `x`, `y`. Easing: `linear`, `easeOutCubic`, `easeInOutCubic`. Время указывается в миллисекундах.

## PNG-превью на ПК

```bash
scene_preview <scene.json> <output.png> [textScale]
```

Результат — изображение 480×360 на основе общего расчёта `scene_check.h`. Предпросмотр использует bitmap-текст и обозначения вместо декодирования PNG-ресурсов и artwork.
