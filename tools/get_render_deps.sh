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
# our NVRHI changes: the sampler LOD range and Vulkan logic ops (GX uses both)
P=$(cd "$(dirname "$0")/.." && pwd)/patches/nvrhi-swbf3.patch
git -C "$DEPS/nvrhi" apply --reverse --check "$P" 2>/dev/null || git -C "$DEPS/nvrhi" apply "$P"
