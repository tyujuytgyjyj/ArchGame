#!/usr/bin/env python3
"""Validate every HLSL entry point in ArchGame the way D3DCompile sees it.

Layer 1: vkd3d-shader 1.14 (Wine's fxc-compatible HLSL compiler) -> DXBC SM5.0,
         profiles vs_5_0 / ps_5_0 / cs_5_0. Built with 'pass' made case-insensitive
         like fxc. Usage: check.py <path-to-hlslc> [project-root]
Layer 2: a case-insensitive scan for fxc keywords / reserved words used as identifiers.
"""
import re, subprocess, sys, os, tempfile
hlslc = sys.argv[1] if len(sys.argv) > 1 else 'hlslc'
root = sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.path.dirname(__file__), '..', '..')
src = ''.join(open(os.path.join(root, 'src/render', f)).read() for f in ('Shaders.h', 'Shaders4.h', 'Shaders6.h'))
blocks = dict(re.findall(r'(?:static|inline) const char\* (k\w+) = R"HLSL\((.*?)\)HLSL";', src, re.S))
common = blocks['kCommon']
V, P, C = 'vs_5_0', 'ps_5_0', 'cs_5_0'
jobs = []
for b in ['kVoxel', 'kTerrain', 'kSky', 'kWater', 'kCube', 'kParticle', 'kLod', 'kUi']:
    jobs += [(b, 'VSMain', V), (b, 'PSMain', P)]
jobs += [('kTerrain', 'VSNear', V)]
jobs += [('kWater', 'VSMainDyn', V), ('kWater', 'PSMainDyn', P)]
jobs += [('kWeather', 'VSRain', V), ('kWeather', 'PSRain', P), ('kWeather', 'VSSplash', V), ('kWeather', 'PSSplash', P),
         ('kWeather', 'VSBolt', V), ('kWeather', 'PSBolt', P), ('kWeather', 'PSLens', P)]
jobs += [('kPost', 'VSFull', V)] + [('kPost', e, P) for e in ['PSTonemap', 'PSFxaa', 'PSCopy', 'PSLuminance', 'PSBloomPrefilter',
         'PSBloomDown', 'PSBloomUp', 'PSMotionBlur', 'PSAoApply', 'PSCloudComposite']]
jobs += [('kShadow', e, V) for e in ['VSVoxel', 'VSTerrain', 'VSCube', 'VSLod', 'VSMesh']]
jobs += [('kMesh', 'VSMain', V), ('kMesh', 'PSMain', P)]
jobs += [(k, 'CSMain', C) for k in ['kSkyLut', 'kClouds', 'kOceanSpectrum', 'kOceanFft', 'kOceanCombine', 'kGtao', 'kTaa', 'kAdapt', 'kCluster']]

# fxc keywords and reserved words (HLSL docs "Keywords" + "Reserved Words"), plus effect-framework
# words fxc treats case-insensitively. Any identifier matching one of these (case-insensitive) is flagged.
KEYWORDS = '''AppendStructuredBuffer asm asm_fragment BlendState bool break Buffer ByteAddressBuffer case cbuffer centroid class
column_major compile compile_fragment CompileShader const continue ComputeShader ConsumeStructuredBuffer default DepthStencilState
DepthStencilView discard do double DomainShader dword else export extern false float for fxgroup GeometryShader groupshared half
Hullshader if in inline inout InputPatch int interface line lineadj linear LineStream matrix min16float min10float min16int
min12int min16uint namespace nointerpolation noperspective NULL out OutputPatch packoffset pass pixelfragment PixelShader point
PointStream precise RasterizerState RenderTargetView return register row_major RWBuffer RWByteAddressBuffer RWStructuredBuffer
RWTexture1D RWTexture1DArray RWTexture2D RWTexture2DArray RWTexture3D sample sampler SamplerState SamplerComparisonState shared
snorm stateblock stateblock_state static string struct switch StructuredBuffer tbuffer technique technique10 technique11 texture
Texture1D Texture1DArray Texture2D Texture2DArray Texture2DMS Texture2DMSArray Texture3D TextureCube TextureCubeArray true typedef
triangle triangleadj TriangleStream uint uniform unorm unsigned vector vertexfragment VertexShader void volatile while
auto catch char const_cast delete dynamic_cast enum explicit friend goto long mutable new operator private protected public
reinterpret_cast short signed sizeof static_cast template this throw try typename union using virtual
sampler1D sampler2D sampler3D samplerCUBE sampler_state texture1D texture2D texture3D textureCUBE pixelshader vertexshader
compute_shader'''.split()
KW = {k.lower() for k in KEYWORDS}
DECL_ONLY = {'line', 'point', 'triangle', 'lineadj', 'triangleadj', 'linear', 'centroid', 'sample', 'precise', 'shared',
             'snorm', 'unorm', 'nointerpolation', 'noperspective', 'pass', 'technique', 'technique10', 'technique11', 'string',
             'texture', 'sampler', 'vector', 'matrix', 'half', 'double', 'dword', 'compile', 'export', 'interface', 'class',
             'namespace', 'stateblock', 'fxgroup', 'pixelshader', 'vertexshader', 'texture1d', 'texture2d', 'texture3d'}
decl_re = re.compile(r'\b(?:cbuffer|struct|groupshared|static|const|float[1-4]?(?:x[1-4])?|int[1-4]?|uint[1-4]?|bool[1-4]?|'
                     r'Texture\w*|RWTexture\w*|SamplerState|SamplerComparisonState|in|out|inout)\s+(\w+)\s*(?=[;=,:\[\)\{])')
fn_re = re.compile(r'\b\w+\s+(\w+)\s*\(')

bad = 0
tmp = tempfile.mkdtemp()
for name, entry, prof in jobs:
    fn = os.path.join(tmp, f'{name}.hlsl')
    body = blocks[name]
    # vkd3d 1.14 does not implement this SM5 intrinsic yet (fxc does); blank it out for the validator only
    body = body.replace('GroupMemoryBarrierWithGroupSync();', ';')
    # identical to Renderer::compile(): #line directives + kCommon + block
    open(fn, 'w').write('#line 1 "kCommon.hlsl"\n' + common + '\n#line 1 "' + name + '.hlsl"\n' + body)
    r = subprocess.run([hlslc, fn, entry, prof], capture_output=True, text=True,
                       env=dict(os.environ, VKD3D_SHADER_DEBUG='none', VKD3D_DEBUG='none'))
    msg = (r.stderr + r.stdout).strip()
    if r.returncode != 0:
        if r.returncode < 0: msg = f'(validator crashed with signal {-r.returncode}; simplify the construct it chokes on) ' + msg
        print(f'FAIL {name}:{entry} ({prof})\n  ' + msg.replace('\n', '\n  ')); bad += 1
    else:
        print(f'ok   {name}:{entry} ({prof})' + (('\n  warn: ' + msg.replace('\n', '\n  warn: ')) if msg else ''))

kw_hits = 0
for name, text in blocks.items():
    code = re.sub(r'//[^\n]*', '', text)
    for ln, line in enumerate(code.split('\n'), 1):
        for m in list(decl_re.finditer(line)) + list(fn_re.finditer(line)):
            ident = m.group(1)
            if ident.lower() in KW and ident not in ('return', 'in', 'out', 'inout'):
                if m.re is fn_re and ident.lower() not in DECL_ONLY: continue
                print(f'RESERVED {name}:{ln}: identifier "{ident}" is an fxc keyword/reserved word'); kw_hits += 1
        # cbuffer / struct names and members are covered by decl_re; also catch bare member names "float4 pass;"
print(f'\nvkd3d (fxc-compatible) compile: {len(jobs)} entries, {bad} failed; reserved-word scan: {kw_hits} hits')
sys.exit(1 if bad or kw_hits else 0)
