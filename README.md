# lsfg-vk-dualgpu

Private fork of [lsfg-vk](https://lsfg-vk.dev) 2.0.0 (Lossless Scaling Frame
Generation on Linux) with **cross-GPU frame generation**: the game renders on
one GPU and Lossless Scaling frame generation runs on a second GPU.

> **License:** lsfg-vk is licensed **CC-BY-NC-ND 4.0** (see `LICENSE.txt`).
> NoDerivatives means this modified version must not be distributed. Keep this
> repository private. All credit for lsfg-vk goes to its upstream authors
> (PancakeTAS and contributors).

## What the fork adds

- `LSFGVK_FG_GPU=<pci id>`: run frame generation on another GPU than the one
  the game renders on, for example `LSFGVK_FG_GPU=0000:0a:00.0`. If it is
  unset, or names the render GPU, the layer behaves exactly like upstream.
- `LSFGVK_STATS=1`: log real, generated and total frames per second, and the
  time spent in the layer per real frame, every 2 s. A second line splits each
  real frame into game time, vkAcquireNextImageKHR time and driver present time.
- `LSFGVK_DUMP_DIR=<dir>`: in cross-GPU mode, write real frames 119 and 120
  and the generated frames between them as PPM images (debugging).

The layer logs `Cross-GPU mode: rendering on X, frame generation on Y` when
the mode is active.

## How it works

Changes are limited to `lsfg-vk-layer/src/wrapper.{cpp,hpp}` and
`lsfg-vk-layer/src/hooks.cpp`.

1. The game keeps rendering and presenting on its own GPU (the GPU that drives
   the displays).
2. The lsfg-vk frame generation instance is created on the GPU named by
   `LSFGVK_FG_GPU`.
3. A second Vulkan device ("bridge") on the frame generation GPU imports the
   lsfg-vk source/destination images and timeline semaphore (OPAQUE_FD, same
   physical device).
4. Frames move between the GPUs through host memory that is imported into both
   devices with `VK_EXT_external_memory_host`. The extension is enabled on the
   game's device only when `LSFGVK_FG_GPU` is set.
5. The GPUs wait for each other on the GPU, not on the CPU: each transfer
   signals a binary semaphore that is exported as a `SYNC_FD` on one device and
   imported (temporarily) on the other. Host buffers are used in rings (3 upload,
   8 download slots); a fence is only waited on when a slot is reused before its
   transfer has finished. The game's present thread spends about 0.6 ms per real
   frame in the layer (vkcube, 4x), against 0.3 ms upstream.
6. The render-GPU side of the transfers runs on a dedicated queue that the layer
   adds to the game's device (graphics family). Waits for the frame generation
   GPU therefore never stall the game's own graphics queue. If the family has no
   free queue, the layer falls back to the game's queue.

### Bandwidth

For each real frame at multiplier N, N frames of `width * height * 4` bytes
cross the frame generation GPU's PCIe link (1 upload, N-1 downloads). At
2560x1440 that is 14.7 MB per frame; a PCIe 3.0 x4 slot (~3.5 GB/s) limits the
output to roughly 240 fps. Check your links with:

```sh
nvidia-smi --query-gpu=index,pci.bus_id,pcie.link.gen.max,pcie.link.width.current --format=csv
```

## Requirements

- Two Vulkan GPUs that both support `VK_EXT_external_memory_host`,
  `VK_KHR_external_memory_fd`, `VK_KHR_external_semaphore_fd` (binary
  semaphores exportable/importable as `SYNC_FD`) and timeline semaphores
  (tested: 2x NVIDIA RTX 3090, driver 615.78.08).
- `lsfg-vk.dll` from your own purchased copy of Lossless Scaling (Steam beta
  branch `lsfg-vk`). It is not included and must never be committed.

## Build and install (Arch Linux)

The package replaces the AUR `lsfg-vk` package (same name, `pkgrel=6`):

```sh
cd packaging/arch
makepkg -f --nocheck
sudo pacman -U lsfg-vk-2.0.0-6-x86_64.pkg.tar.zst
# optional, for 32-bit games:
sudo pacman -U lib32-lsfg-vk-2.0.0-6-x86_64.pkg.tar.zst
```

`paru -Syu` replaces this build when the AUR package updates. Add
`IgnorePkg = lsfg-vk lib32-lsfg-vk` to `/etc/pacman.conf` to keep it.

Development build without installing:

```sh
cmake -B build -S . -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DLSFGVK_BUILD_UI=OFF -DLSFGVK_BUILD_CLI=ON \
  -DLSFGVK_LAYER_LIBRARY_PATH="$PWD/build/lsfg-vk-layer/liblsfg-vk-layer.so"
cmake --build build
# load only this layer (ignores the system one):
VK_IMPLICIT_LAYER_PATH="$PWD/build/lsfg-vk-layer" LSFGVK_PROFILE=4x \
  LSFGVK_FG_GPU=0000:0a:00.0 vkcube
```

## Usage

Configure lsfg-vk as upstream (`~/.config/lsfg-vk/conf.toml`), then set the
frame generation GPU per game. Steam launch options:

```
LSFGVK_PROFILE="4x" LSFGVK_FG_GPU=0000:0a:00.0 %command%
```

If the log says the game renders on the GPU you named, point `LSFGVK_FG_GPU`
at the other GPU instead.

## Testing

`test-vkcube.sh <profile> <fg-gpu-or-empty> <seconds>` runs vkcube through the
development build and prints the layer log and average utilisation per GPU.

Checks done on vkcube (2x/4x/8x):

- Khronos validation with synchronisation validation
  (`VK_LOADER_LAYERS_ENABLE='*validation' VK_VALIDATION_VALIDATE_SYNC=1`):
  0 errors.
- Frame generation GPU utilisation ~35% in cross-GPU mode, 0% upstream.
- Dumped frames: the generated frames lie in order between the two real frames
  (RMSE distance matrix).

Not tested yet: full-screen 1440p benchmarks. TLOU Part II Remastered runs
under Proton with cross-GPU mode active. Same spot, 4x: upstream single-GPU
37.8 real / 151 total fps (render GPU 94% busy); v1 ~25 / 100; v2 23.4 / 94
(render GPU ~60% busy, game queue stalled by cross-GPU waits).
