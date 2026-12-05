#!/usr/bin/env bash
# Compiles the course's GPU shaders (src/race/shaders) into the .qsb files the
# app loads, for every graphics API Qt may pick: Vulkan (SPIR-V), OpenGL and
# WebGL (GLSL), Direct3D (HLSL) and Metal (MSL). The .qsb files are committed,
# so building the app needs no shader tools; rerun this after editing a shader.
#
#   scripts/bake-course-shaders.sh [path/to/qsb]
#
# qsb comes with Qt Shader Tools (Ubuntu: qt6-shader-baker).
set -euo pipefail
qsb=${1:-$(command -v qsb || echo /usr/lib/qt6/bin/qsb)}
dir=$(cd "$(dirname "$0")/../src/race/shaders" && pwd)
work=$(mktemp -d)
trap 'rm -r "$work"' EXIT
for shader in "$dir"/*.vert "$dir"/*.frag; do
    name=$(basename "$shader")
    # qsb has no #include: put the shared files (frame.glsl, ground.glsl) in place.
    awk -v dir="$dir" '/^#include "/ { split($0, part, "\""); file = dir "/" part[2]; while ((getline line < file) > 0) print line; close(file); next } { print }' \
        "$shader" > "$work/$name"
    "$qsb" --glsl "300 es,120,150" --hlsl 50 --msl 12 -o "$dir/$name.qsb" "$work/$name"
done
