# Build, Test & Benchmark Guide

## Prerequisites

- **C++23 Compiler:** GCC 13+ / Clang 17+ / MSVC 19.38+
- **CMake:** 3.25+
- **Ninja:** 1.11+
- **Qt 6:** 6.8+ (`Core`, `Gui`, `Widgets`, `Svg`) — required only for `CHRONOVAULT_BUILD_DESKTOP=ON`

## Windows (MinGW)

### Core Engine, CLI & Tests

```powershell
cmake --preset windows-mingw-core
cmake --build --preset windows-mingw-core
ctest --preset windows-mingw-core
```

### Full Desktop Build (with Qt 6.8.3)

```powershell
cmake --preset windows-mingw-desktop
cmake --build --preset windows-mingw-desktop
ctest --preset windows-mingw-desktop
```

## Linux (GCC / Clang + Sanitizers)

```bash
cmake --preset linux-asan-ubsan
cmake --build --preset linux-asan-ubsan
ctest --preset linux-asan-ubsan
```
