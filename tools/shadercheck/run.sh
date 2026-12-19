#!/bin/sh
# Compiles every renderer entry point with glslang's HLSL front-end (Ubuntu package glslang-tools) and validates the
# resulting SPIR-V. This is an independent HLSL compiler, not Microsoft's FXC: a pass here means the HLSL is well formed
# and type-checks; it does not prove that D3DCompile on Windows accepts it or that a DX11 driver runs it.
# usage: tools/shadercheck/run.sh <shadercheck binary> <out_dir> [--dx10]
set -u
BIN=$1; OUT=$2; MODE=${3:-}
mkdir -p "$OUT"
"$BIN" "$OUT" $MODE || exit 2
pass=0; fail=0
: > "$OUT/results.txt"
while read -r file entry prof; do
  stage=vert
  case $prof in ps_*) stage=frag;; cs_*) stage=comp;; esac
  spv="$OUT/$(basename "$file" .hlsl)_$entry.spv"
  if glslangValidator -D -e "$entry" -S "$stage" --hlsl-dx9-compatible -V "$file" -o "$spv" > "$OUT/$(basename "$file" .hlsl)_$entry.log" 2>&1 \
     && spirv-val "$spv" >> "$OUT/$(basename "$file" .hlsl)_$entry.log" 2>&1; then
    pass=$((pass+1)); echo "PASS $(basename "$file") $entry $prof" >> "$OUT/results.txt"
  else
    fail=$((fail+1)); echo "FAIL $(basename "$file") $entry $prof" >> "$OUT/results.txt"
  fi
done < "$OUT/jobs.txt"
echo "glslang HLSL front-end: $pass passed, $fail failed" | tee -a "$OUT/results.txt"
