#!/bin/bash
set -euo pipefail

# Make sure the script is being ran from the repository root
if [ ! -d .git ]; then
    echo "This script must be run from the root of the repository."
    exit 1
fi

# Define function for building flatpaks
build_flatpak() {
    local manifest=$1

    flatpak-builder --force-clean \
        --user --install-deps-from=flathub \
        --state-dir=build-flatpak/builder \
        --repo=build-flatpak/repo build-flatpak/build "$manifest"

    FLATPAK_ID=$(grep 'id:' "$manifest" | awk '{print $2}' | tr -d "'")

    if grep -q '^build-extension:' "$manifest"; then
        RUNTIME_VERSION=$(grep 'runtime-version:' "$manifest" | awk '{print $2}' | tr -d "'")

        flatpak build-bundle --runtime build-flatpak/repo \
            build-flatpak/${FLATPAK_ID}_${RUNTIME_VERSION}.flatpak \
            $FLATPAK_ID $RUNTIME_VERSION
    else
        DEFAULT_BRANCH=$(grep 'default-branch:' "$manifest" | awk '{print $2}' | tr -d "'")

        flatpak build-bundle build-flatpak/repo \
            build-flatpak/${FLATPAK_ID}.flatpak \
            $FLATPAK_ID $DEFAULT_BRANCH
    fi
}

# Build lsfg-vk-layer
for manifest in dist/flatpak/lsfg-vk-layer/*.yml; do
    build_flatpak "$manifest"
done

# Build lsfg-vk-ui
build_flatpak "dist/flatpak/lsfg-vk-ui/gay.pancake.lsfg-vk-ui.yml"
