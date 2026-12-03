#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"

if command -v glslc >/dev/null 2>&1; then
    glslc --target-env=vulkan1.3 -O uber.vert -o uber.vert.spv
    glslc --target-env=vulkan1.3 -O uber.frag -o uber.frag.spv
    glslc --target-env=vulkan1.3 -O post.vert -o post.vert.spv
    glslc --target-env=vulkan1.3 -O post.frag -o post.frag.spv
elif command -v glslangValidator >/dev/null 2>&1; then
    glslangValidator -V --target-env vulkan1.3 uber.vert -o uber.vert.spv
    glslangValidator -V --target-env vulkan1.3 uber.frag -o uber.frag.spv
    glslangValidator -V --target-env vulkan1.3 post.vert -o post.vert.spv
    glslangValidator -V --target-env vulkan1.3 post.frag -o post.frag.spv
elif command -v naga >/dev/null 2>&1; then
    naga --keep-coordinate-space --input-kind glsl --shader-stage vert uber.vert uber.vert.spv
    naga --keep-coordinate-space --input-kind glsl --shader-stage frag uber.frag uber.frag.spv
    naga --keep-coordinate-space --input-kind glsl --shader-stage vert post.vert post.vert.spv
    naga --keep-coordinate-space --input-kind glsl --shader-stage frag post.frag post.frag.spv
else
    echo "error: install glslc, glslangValidator, or naga-cli to compile SPIR-V" >&2
    exit 1
fi

ls -lh uber.vert.spv uber.frag.spv post.vert.spv post.frag.spv
