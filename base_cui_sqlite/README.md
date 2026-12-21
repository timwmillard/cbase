# base_cui_sqlite

A native desktop app template: a [CUI](https://github.com/yappologistic/CUI)
UI backed by a SQLite database. Combines `base_cui` and `base_sqlite`.

- `sql/schema.sql`: embedded into `src/schema.h` and applied on startup
- `sql/queries.sql`: compiled by `sql2c` into typed C functions in `src/queries.h`
- `src/main.c`: a people list (add, select, delete) over those queries

```sh
make run            # opens app.db in the per-user data folder (created if missing)
./build/app my.db   # use a different database file (build/app.app/Contents/MacOS/app on macOS)
```

The default database is `~/Library/Application Support/App/app.db` on macOS,
`$XDG_DATA_HOME/App/app.db` (or `~/.local/share/App/app.db`) on Linux and
`%APPDATA%\App\app.db` on Windows; rename the folder with `APP_DIR_NAME` in
`src/main.c`.

`src/queries.h` and `src/schema.h` are generated but committed: a native build
regenerates them when `sql/` changes, and a cross build (`make windows`) uses
them as they are, since it can't run tools built for Windows.

## Releases

```sh
make macos    # macOS universal app: build-release/<Name>-macOS.dmg
make windows  # MinGW-w64 cross build: build-windows/<Name>-Windows.zip
make linux    # build-release/<Name>-Linux.tar.gz (needs libx11-dev)
```

The binary is named by `project()` in `CMakeLists.txt` (keep `NAME` in the
`Makefile` in step); `APP_DISPLAY_NAME` and `APP_BUNDLE_ID` set the name people
see and the macOS bundle id. Add `VERSION=1.2.0` to stamp a version. Pushing a
`v*` tag runs `.github/workflows/release.yml`, which builds all three and
publishes them as a GitHub release (once this folder is its own repository).
