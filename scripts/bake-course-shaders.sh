#!/usr/bin/env bash
# Compiles the course's GPU shaders (src/race/shaders) into the .qsb files the
# app loads, for every graphics API Qt may pick: Vulkan (SPIR-V), OpenGL and
# WebGL (GLSL), Direct3D (HLSL) and Metal (MSL). The .qsb files are committed,
# so building the app needs no shader tools; rerun this after editing a shader.
#
#   scripts/bake-course-shaders.sh [path/to/qsb] [extra qsb options]
#
# The Windows build bakes them again with --fxc: Direct3D bytecode in place of
# the HLSL, which took its driver half a minute to compile at every course load.
#
# qsb comes with Qt Shader Tools (Ubuntu: qt6-shader-baker).
set -euo pipefail
qsb=${1:-$(command -v qsb || echo /usr/lib/qt6/bin/qsb)}
options=("${@:2}")
dir=$(cd "$(dirname "$0")/../src/race/shaders" && pwd)
work=$(mktemp -d)
trap 'rm -r "$work"' EXIT
for shader in "$dir"/*.vert "$dir"/*.frag; do
    name=$(basename "$shader")
    # qsb has no #include: put the shared files (frame.glsl, ground.glsl) in
    # place, nested ones too; an included shader's own #version is dropped.
    awk -v dir="$dir" '
        function put(file, depth,    line, part) {
            while ((getline line < file) > 0) {
                if (line ~ /^#include "/) { split(line, part, "\""); put(dir "/" part[2], depth + 1) }
                else if (!(depth > 0 && line ~ /^#version/)) print line
            }
            close(file)
        }
        BEGIN { put(ARGV[1], 0); exit }' "$shader" > "$work/$name"
    "$qsb" --glsl "300 es,120,150" --hlsl 50 --msl 12 ${options[@]+"${options[@]}"} -o "$dir/$name.qsb" "$work/$name"
done
