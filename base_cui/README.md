# base_demo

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
