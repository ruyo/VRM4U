# Assimp for the UE 5.9 Wasm target

This static library imports glTF/GLB with VRM metadata. It was built from [ruyo/assimp at 06c4e29](https://github.com/ruyo/assimp/commit/06c4e29a3c873648a107de9c1ac50f687b4d50d8) using Emscripten 6.0.10, the SDK used by this UE 5.9 project. The library uses 64-bit pointers and pthreads to match the engine. See the [Assimp license](../../LICENSE).

With the matching emsdk active and CMake and Ninja on PATH, the following commands rebuild the archive. Run them from a separate build directory.

```sh
git clone https://github.com/ruyo/assimp.git src
git -C src checkout 06c4e29a3c873648a107de9c1ac50f687b4d50d8
emcmake cmake -S src -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  "-DCMAKE_C_FLAGS=-m64 -pthread" "-DCMAKE_CXX_FLAGS=-m64 -pthread" \
  -DBUILD_SHARED_LIBS=OFF -DASSIMP_BUILD_TESTS=OFF -DASSIMP_BUILD_ASSIMP_TOOLS=OFF \
  -DASSIMP_INSTALL=OFF -DASSIMP_BUILD_ALL_IMPORTERS_BY_DEFAULT=OFF \
  -DASSIMP_BUILD_GLTF_IMPORTER=ON -DASSIMP_NO_EXPORT=ON -DASSIMP_BUILD_ZLIB=ON \
  -DASSIMP_WARNINGS_AS_ERRORS=OFF -DCMAKE_POLICY_VERSION_MINIMUM=3.5
cmake --build build --target assimp
```

Copy `build/lib/libassimp.a` alongside this file.
