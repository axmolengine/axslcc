# AGENTS.md

## Dependency Management

- **Do NOT use CMake `FetchContent`** in this repository.
  - `FetchContent` is slow and downloads third-party source trees into the `build/` directory (`build/_deps/`), which is explicitly unwanted.
- Keep third-party git dependencies (`SPIRV-Cross`, `SPIRV-Tools`, `SPIRV-Headers`) checked out unmodified under `3rdparty/` (`3rdparty/spirv-cross`, `3rdparty/spirv-tools`, `3rdparty/spirv-tools/external/spirv-headers`) using explicit `git` commands in `CMakeLists.txt` and `add_subdirectory(...)`.
- Do NOT maintain local `.patch` files against `SPIRV-Cross`; implement backend workarounds by subclassing `spirv_cross::CompilerGLSL` / `spirv_cross::CompilerMSL` in `src/cross_compiler.cpp`.

## Build & Test

- Prefer CMake scripts (`.cmake`) or PowerShell (`.ps1`) for tests and helper scripts; do **not** add Python (`.py`) scripts.

```bash
cmake -B build -DBUILD_TESTING=ON
cmake --build build --config Release --target axslcc --parallel
ctest --test-dir build -C Release --output-on-failure
```
