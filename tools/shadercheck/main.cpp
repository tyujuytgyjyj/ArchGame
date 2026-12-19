// shadercheck - writes every HLSL entry point of the renderer to disk the way Renderer::compile assembles it (kCommon + the
// block, with the same #line mapping) and a list of (file, entry, profile) jobs, so an offline HLSL compiler can check them.
// tools/shadercheck/run.sh drives glslang's HLSL front-end over the list. That is NOT Microsoft's FXC (D3DCompile) and not a
// DirectX 11 run: it catches syntax, type and declaration errors, not FXC-specific limits or driver behaviour.
//
// usage: shadercheck <out_dir> [--dx10]   (--dx10: the Dev Test Mode variant, SINK_DEV_DX10 defined, vs/ps 4_0)
#include <cstdio>
#include <cstring>
#include <regex>
#include <set>
#include <string>
#include <vector>

#include "render/Shaders.h"
#include "render/Shaders4.h"
#include "render/Shaders6.h"

using namespace ag;

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: shadercheck <out_dir> [--dx10]\n"); return 2; }
    const std::string out = argv[1];
    const bool dx10 = argc > 2 && std::strcmp(argv[2], "--dx10") == 0;
    struct B { const char* src; const char* name; bool common; };
    const B blocks[] = {
        {shaders::kVoxel, "kVoxel", true},   {shaders::kTerrain, "kTerrain", true}, {shaders::kSky, "kSky", true},
        {shaders::kWater, "kWater", true},   {shaders::kCube, "kCube", true},       {shaders::kParticle, "kParticle", true},
        {shaders::kLod, "kLod", true},       {shaders::kUi, "kUi", true},           {shaders::kPost, "kPost", true},
        {shaders::kResolveDepth, "kResolveDepth", true}, {shaders::kSmoke, "kSmoke", true}, {shaders::kShadow, "kShadow", true},
        {shaders::kMesh, "kMesh", true},     {shaders::kSkyLut, "kSkyLut", true},   {shaders::kClouds, "kClouds", true},
        {shaders::kOceanSpectrum, "kOceanSpectrum", true}, {shaders::kOceanFft, "kOceanFft", true}, {shaders::kOceanCombine, "kOceanCombine", true},
        {shaders::kGtao, "kGtao", true},     {shaders::kTaa, "kTaa", true},         {shaders::kAdapt, "kAdapt", true},
        {shaders::kCluster, "kCluster", true}, {shaders::kVolSmoke, "kVolSmoke", true}, {shaders::kWeather, "kWeather", true},
    };
    FILE* list = std::fopen((out + "/jobs.txt").c_str(), "w");
    if (!list) { std::perror("jobs.txt"); return 1; }
    // an entry point: a function whose name starts with VS / PS / CS followed by an upper-case letter or the end of the name
    const std::regex fn(R"(\b([A-Za-z_][A-Za-z0-9_]*)\s+((VS|PS|CS)[A-Z0-9][A-Za-z0-9_]*|VS|PS|CS)\s*\()");
    int jobs = 0;
    for (const B& b : blocks) {
        std::string full = std::string(dx10 ? "#define SINK_DEV_DX10 1\n" : "") + "#line 1 \"kCommon.hlsl\"\n" + shaders::kCommon + "\n#line 1 \"" + b.name + ".hlsl\"\n" + b.src;
        const std::string path = out + "/" + b.name + (dx10 ? "_dx10" : "") + ".hlsl";
        FILE* f = std::fopen(path.c_str(), "w");
        if (!f) { std::perror(path.c_str()); return 1; }
        std::fwrite(full.data(), 1, full.size(), f);
        std::fclose(f);
        std::set<std::string> seen;
        const std::string src = b.src;
        for (std::sregex_iterator it(src.begin(), src.end(), fn), end; it != end; ++it) {
            const std::string entry = (*it)[2].str();
            if (!seen.insert(entry).second) continue;
            std::string prof = entry.substr(0, 2) == "VS" ? "vs_5_0" : entry.substr(0, 2) == "PS" ? "ps_5_0" : "cs_5_0";
            if (dx10 && prof != "cs_5_0") prof[3] = '4';
            if (dx10 && prof == "cs_5_0") continue;   // Dev Test Mode skips the compute passes
            std::fprintf(list, "%s %s %s\n", path.c_str(), entry.c_str(), prof.c_str());
            ++jobs;
        }
    }
    std::fclose(list);
    std::printf("%d entry points written to %s/jobs.txt\n", jobs, out.c_str());
    return 0;
}
