#!/bin/bash
set -euo pipefail

# Make sure the script is being ran from the repository root
if [ ! -d .git ]; then
    echo "This script must be run from the root of the repository."
    exit 1
fi

# Build the podman image
echo '==> Building podman image'
podman build -t lsfg-vk_builder dist/podman

# Then build the project inside of it
echo '==> Building lsfg-vk inside of podman'
podman run -it --rm \
    -v .:/lsfg-vk:rw \
    lsfg-vk_builder \
    /bin/sh -c '
        cmake -B /tmp/build -S /lsfg-vk -G Ninja \
            -DCMAKE_BUILD_TYPE=Release \
            -DCMAKE_INTERPROCEDURAL_OPTIMIZATION=ON \
            -DCMAKE_CXX_COMPILER=clang++ \
            -DLSFGVK_LAYER_LIBRARY_PATH=../../../lib/liblsfg-vk-layer.so \
            -DLSFGVK_BUILD_LAYER=ON \
            -DLSFGVK_BUILD_UI=ON \
            -DLSFGVK_BUILD_CLI=ON \
            -DLSFGVK_INSTALL_LIBRARIES=OFF
        cmake --build /tmp/build
        cmake --install /tmp/build --prefix /lsfg-vk/build-podman

        cmake -B /tmp/build-x86 -S /lsfg-vk -G Ninja \
            -DCMAKE_BUILD_TYPE=Release \
            -DCMAKE_INTERPROCEDURAL_OPTIMIZATION=ON \
            -DCMAKE_CXX_COMPILER=clang++ \
            -DCMAKE_CXX_FLAGS=-m32 \
            -DLSFGVK_LAYER_LIBRARY_PATH=../../../lib/liblsfg-vk-layer.x86.so \
            -DLSFGVK_LAYER_MULTILIB_X86=ON \
            -DLSFGVK_BUILD_LAYER=ON \
            -DLSFGVK_BUILD_UI=OFF \
            -DLSFGVK_BUILD_CLI=OFF \
            -DLSFGVK_INSTALL_LIBRARIES=OFF
        cmake --build /tmp/build-x86
        cmake --install /tmp/build-x86 --prefix /lsfg-vk/build-podman
    '

# Archive the build
echo '==> Archiving build'
tar cf ./build-podman/lsfg-vk.tar.xz \
    --exclude=lsfg-vk.tar.xz \
    -C ./build-podman .

echo '==> Build complete.'
