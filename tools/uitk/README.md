# `pnes UI Toolkit`

This is an internal tool used to create UI for use with the pnes library.

### Building

```
cmake -B build -S tools/uitk
cmake --build build
```

* `uitk` -- the exporter. No Qt; built from `core/` (`uitk-core`), so it
  builds anywhere a C++23 compiler does. The root build runs it at configure
  time to regenerate `demo/gen/`.
* `uitk-qt` -- the designer. Needs Qt6 (or Qt5) Widgets, and exports through
  the same `uitk-core`, so both write identical code.

`-DUITK_GUI=` picks what gets built: `AUTO` (default) adds `uitk-qt` when Qt is
found, `ON` makes a missing Qt an error, `OFF` builds only `uitk`.

```
uitk -E -i <scene.uis> -o <dir> [-n <name>]               # every target
uitk -e -t <target> -i <scene.uis> -o <dir> [-n <name>]   # one target
```

### Components
