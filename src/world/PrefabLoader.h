// Loads external multi-scale voxel prefabs (.agvox) referenced by a map's
// explicit prefabs.json manifest into world::World propTemplates / props.
// Keeps static world voxels (0.125 m) independent from high-detail vehicles,
// containers, trains, cranes, and ships (0.03125 m / 0.0625 m / 0.125 m).
#pragma once

#include <string>
#include <vector>

#include "world/WorldData.h"

namespace world {

struct PrefabLoadStats {
    bool manifestFound = false;
    int templatesLoaded = 0;
    int instancesAdded = 0;
    int instancesSkipped = 0;
    std::vector<std::string> warnings;
};

// Reads <worldDir>/prefabs.json (if present). When clearExistingProps is true,
// wipes any legacy auto-generated props.bin data so ONLY explicit manifest
// instances spawn on pure_voxel_terrain dev maps.
bool loadMapPrefabs(const std::string& worldDir,
                    World& w,
                    bool clearExistingProps,
                    PrefabLoadStats& stats,
                    std::string& err);

// Reads a single standalone .agvox file (magic "AGVX", v1).
// Returns pivotY (voxel units) through outPivotY so callers can align
// waterline/ground planes accurately.
bool loadAgvoxFile(const std::string& filePath,
                   const std::string& assetId,
                   PropTemplate& outTmpl,
                   float& outPivotY,
                   std::string& err);

}  // namespace world
