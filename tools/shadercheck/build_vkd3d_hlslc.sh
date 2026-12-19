#!/usr/bin/env bash
# Builds "hlslc": a tiny HLSL -> DXBC (SM5.0) compiler around vkd3d-shader, Wine's fxc-compatible HLSL compiler.
# It is stricter than glslang and reports fxc-style errors (e.g. the reserved 'pass' keyword).
#
# Usage: tools/shadercheck/build_vkd3d_hlslc.sh <vkd3d-source-dir> [out-binary]
#   <vkd3d-source-dir>: a vkd3d 1.14 tree, e.g. wine-10.0/libs/vkd3d from "apt-get source wine" (Wine 10 bundles it)
# Needs: gcc, bison, flex, python3, and Wine's include/wine/{list,rbtree}.h (set WINE_INCLUDE if not at ../../include).
# Then:  python3 tools/shadercheck/check.py ./hlslc .
set -euo pipefail
V=$(cd "$1" && pwd)
OUT=$(realpath -m "${2:-$PWD/hlslc}")
WINE_INC=${WINE_INCLUDE:-$V/../../include}   # wine/list.h + wine/rbtree.h (Wine's include dir)
W=$(mktemp -d)
S=$V/libs/vkd3d-shader
cd "$W"

# fxc treats 'pass' case-insensitively ("cbuffer Pass" fails); make vkd3d do the same
sed 's/^pass                    {return KW_PASS;                }/(?i:pass)               {return KW_PASS;                }/' "$S/hlsl.l" > hlsl.l
bison -d -o hlsl.tab.c "$S/hlsl.y" 2>/dev/null
bison -d -o preproc.tab.c "$S/preproc.y" 2>/dev/null
flex -o hlsl.yy.c hlsl.l
flex -o preproc.yy.c "$S/preproc.l"

grep -v "PATH_MAX\|SONAME" "$V/config.h" > config.h
cat >> config.h <<'EOF'
#define HAVE_SYNC_ADD_AND_FETCH 1
#define HAVE_SYNC_BOOL_COMPARE_AND_SWAP 1
#define HAVE_SYNC_SUB_AND_FETCH 1
#define HAVE_SYNC_LOCK_TEST_AND_SET 1
EOF

# minimal Windows type stubs (vkd3d-shader itself is portable)
cat > windows.h <<'EOF'
#include <stdint.h>
#include <stddef.h>
typedef int32_t HRESULT; typedef uint16_t WCHAR; typedef unsigned int UINT; typedef uint32_t DWORD; typedef int BOOL;
typedef uint8_t BYTE; typedef const char* LPCSTR; typedef uint32_t ULONG; typedef int32_t LONG; typedef uint64_t UINT64;
typedef float FLOAT; typedef int INT;
#ifndef GUID_DEFINED
#define GUID_DEFINED
typedef struct _GUID { uint32_t Data1; uint16_t Data2, Data3; uint8_t Data4[8]; } GUID;
#endif
#define S_OK 0
#define S_FALSE 1
#define E_FAIL ((HRESULT)0x80004005)
#define E_OUTOFMEMORY ((HRESULT)0x8007000E)
#define E_INVALIDARG ((HRESULT)0x80070057)
#define E_NOTIMPL ((HRESULT)0x80004001)
#define E_NOINTERFACE ((HRESULT)0x80004002)
#define E_POINTER ((HRESULT)0x80004003)
#define E_ABORT ((HRESULT)0x80004004)
#define DXGI_ERROR_NOT_FOUND ((HRESULT)0x887A0002)
#define DXGI_ERROR_MORE_DATA ((HRESULT)0x887A0003)
#define DXGI_ERROR_UNSUPPORTED ((HRESULT)0x887A0004)
#define D3DERR_INVALIDCALL ((HRESULT)0x8876086C)
#define CONTAINING_RECORD(address, type, field) ((type *)((char *)(address) - offsetof(type, field)))
#ifndef max
#define max(a,b) (((a) > (b)) ? (a) : (b))
#define min(a,b) (((a) < (b)) ? (a) : (b))
#endif
EOF

# enums from d3dcommon.h / d3dx9shader.h (taken from the MinGW headers that zig/mingw ship)
HDR=$(dirname "$(find / -path /proc -prune -o -name d3dx9shader.h -print 2>/dev/null | head -1)")
python3 - "$HDR" <<'EOF'
import re, sys
h = sys.argv[1]
for name in ['d3dcommon.h', 'd3dx9shader.h']:
    src = open(f'{h}/{name}').read()
    enums = re.findall(r'typedef enum [A-Za-z_0-9]*\s*\{.*?\}[^;]*;', src, re.S)
    defs = re.findall(r'^#define D3D_[A-Z_0-9]+ .*$', src, re.M) if name == 'd3dcommon.h' else []
    open(name, 'w').write('#pragma once\n#include "windows.h"\n' + '\n'.join(defs) + '\n' + '\n\n'.join(enums) + '\n')
EOF

cat > hlslc.c <<'EOF'
#include <stdio.h>
#include <stdlib.h>
#include "vkd3d_shader.h"
const char *const vkd3d_dbg_env_name = "VKD3D_SHADER_DEBUG";
int main(int argc, char** argv) {
    if (argc < 4) { fprintf(stderr, "usage: hlslc file entry profile\n"); return 2; }
    FILE* f = fopen(argv[1], "rb"); if (!f) return 2;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char* buf = malloc(n + 1); if (fread(buf, 1, n, f) != (size_t)n) return 2; buf[n] = 0; fclose(f);
    struct vkd3d_shader_hlsl_source_info hlsl = {0};
    hlsl.type = VKD3D_SHADER_STRUCTURE_TYPE_HLSL_SOURCE_INFO;
    hlsl.entry_point = argv[2];
    hlsl.profile = argv[3];
    struct vkd3d_shader_compile_info info = {0};
    info.type = VKD3D_SHADER_STRUCTURE_TYPE_COMPILE_INFO;
    info.next = &hlsl;
    info.source.code = buf; info.source.size = n;
    info.source_type = VKD3D_SHADER_SOURCE_HLSL;
    info.target_type = VKD3D_SHADER_TARGET_DXBC_TPF;
    info.log_level = VKD3D_SHADER_LOG_WARNING;
    info.source_name = argv[1];
    struct vkd3d_shader_code out = {0};
    char* messages = NULL;
    int r;
    if (getenv("HLSLC_PP")) { r = vkd3d_shader_preprocess(&info, &out, &messages); if (r >= 0) fwrite(out.code, 1, out.size, stdout); }
    else r = vkd3d_shader_compile(&info, &out, &messages);
    if (messages && *messages) fprintf(stderr, "%s", messages);
    vkd3d_shader_free_messages(messages);
    vkd3d_shader_free_shader_code(&out);
    return r < 0 ? 1 : 0;
}
EOF

SRC="$(ls "$S"/*.c) $(ls "$V"/libs/vkd3d-common/*.c | grep -v error.c | grep -v blob.c) hlsl.tab.c hlsl.yy.c preproc.tab.c preproc.yy.c hlslc.c"
gcc -O1 -w -std=gnu11 -DVKD3D_NO_WIN32_TYPES -DLIBVKD3D_SHADER_SOURCE -I. -I"$V/include" -I"$V/include/private" -I"$S" -I"$WINE_INC" \
    -o "$OUT" $SRC -lm -lpthread
echo "built $OUT"
