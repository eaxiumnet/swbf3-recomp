#!/bin/sh
# The renderer's third-party sources, at pinned commits, into deps/ (git-ignored).
#   NVRHI (MIT), glslang (BSD-3/MIT/Apache-2.0, see its LICENSE.txt), Vulkan-Headers (Apache-2.0/MIT)
set -e
DEPS=$(cd "$(dirname "$0")/.." && pwd)/deps
mkdir -p "$DEPS"
get() {  # dir url commit
    [ -d "$DEPS/$1/.git" ] || git clone -q "$2" "$DEPS/$1"
    git -C "$DEPS/$1" fetch -q --depth 1 origin "$3" 2>/dev/null || git -C "$DEPS/$1" fetch -q origin
    git -C "$DEPS/$1" checkout -q "$3"
    echo "$1 $(git -C "$DEPS/$1" rev-parse HEAD)"
}
get nvrhi https://github.com/NVIDIA-RTX/NVRHI 648f745142a929a1a61c91799a3be1f6969bbcf8
get glslang https://github.com/KhronosGroup/glslang eadc336415f50a628aba3a902f4aaf597931925c
get Vulkan-Headers https://github.com/KhronosGroup/Vulkan-Headers v1.4.352
# our NVRHI changes: the sampler LOD range and Vulkan logic ops (GX uses both), a pipeline cache that
# starts from a file; an older version of the patch is undone first
P=$(cd "$(dirname "$0")/.." && pwd)/patches/nvrhi-swbf3.patch
git -C "$DEPS/nvrhi" apply --reverse --check "$P" 2>/dev/null || { git -C "$DEPS/nvrhi" checkout -q -- . && git -C "$DEPS/nvrhi" apply "$P"; }
# AMD FidelityFX SDK 2.4.0 (FSR 2/3/4 upscalers, R3): only the ffx API headers (MIT) and the two signed
# Vulkan DLLs, which AMD's licence lets us redistribute in binary form (Kits/FidelityFX/docs/license.md).
# Sparse, without the samples (the full tree is about 1 GB)
F=$DEPS/FidelityFX-SDK
[ -d "$F/.git" ] || git clone -q --filter=blob:none --no-checkout https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK "$F"
# (MSYS_NO_PATHCONV: Git for Windows' shell would turn the leading slashes into paths)
(cd "$F" && MSYS_NO_PATHCONV=1 git sparse-checkout set --no-cone /Kits/FidelityFX/api/include/ /Kits/FidelityFX/upscalers/include/ \
    /Kits/FidelityFX/signedbin/amd_fidelityfx_loader_vk.dll /Kits/FidelityFX/signedbin/amd_fidelityfx_upscaler_vk.dll \
    /Kits/FidelityFX/docs/license.md /3rdpartynotice.md)
git -C "$F" checkout -q 7539ae8b6568ad29ed78a753404351daf3b5cca7   # v2.4.0
echo "FidelityFX-SDK $(git -C "$F" rev-parse HEAD)"
