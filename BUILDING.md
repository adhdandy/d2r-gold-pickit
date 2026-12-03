# Building

## Requirements

- Windows x64.
- Visual Studio 2022 or newer with Desktop development with C++ and a Windows SDK.
- CMake 3.28+.

The D2RLoader PluginSDK is vendored in `third_party/PluginSDK`. No downloads are
needed.

## Build

Run `build.cmd`, or from an x64 Native Tools prompt:

```bat
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

Output:

```text
build/Release/d2rl-auto-pickup-gold.dll
```

There are no test targets in this gold-only fork. Runtime qualification requires
D2RLoader and the game.
