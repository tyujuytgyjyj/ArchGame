// The per-frame constant buffer (b0), shared by every shader (see kCommon in Shaders.h).
#pragma once

namespace ag {

struct FrameCB {
    float viewProj[16];
    float invViewProj[16];
    float camPos[4], camRight[4], camUp[4], sunDir[4], sunColor[4], ambSky[4], ambGround[4], fogColor[4];
    float skyZenith[4], skyHorizon[4], screen[4], misc[4];
    float lightPos[16][4];
    float lightCol[16][4];
    float shadowVP[4][16];
    float cascadeEnd[4], shadowParams[4], cloudParams[4], atmos[4], moonDir[4];
    float prevViewProj[16];
    float jitter[4], water[4], sand[4], post[4];
    float water2[4], waterMesh[4], terrainTex[4], terrainTex2[4], sand2[4], sandParams[4];
    float cluster[4], cluster2[4], night[4], cloud2[4];
};
static_assert(sizeof(FrameCB) == 1456, "FrameCB layout must match kCommon");

}  // namespace ag
