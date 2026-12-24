#pragma once
#include "stl/string.h"
#include "graphics/Bitmap.h"

class CBitmap;

#pragma pack(push, 2)
// Terrain strip renderer holding zoom selection, destination, textures, and transition masks.
class MinimapTerrainRenderer
{
public:

    unsigned int zoomLevel;
    int stripWidth;
    int stripHeight;
    CBitmap* destinationBitmap;
    CBitmap* terrainBitmaps[256];
    CBitmap* transitionMasksC[16];
    CBitmap* transitionMasksD[16];
};
#pragma pack(pop)

void BuildMiniMapFromScene(stl::string filename);
bool CompareMiniMapImagePositions(const void* left, const void* right);
void BuildMiniMapFromTerrainAndObjects(stl::string filename, void (__cdecl *progress)());

extern int g_mapOutputCompletionResetWord;
