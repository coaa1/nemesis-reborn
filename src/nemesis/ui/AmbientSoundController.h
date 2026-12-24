#pragma once
#include "base/Geometry.h"
#include "game/ScriptClass.h"
#include "world/MapObject.h"

class CVXMapObj;
class Point32;
class ScriptClassDefinition;

#pragma pack(push, 2)
// Viewport-based ambient and environmental sound selection with owned suffix and category indices.
class AmbientSoundController
{
public:
    AmbientSoundController();
    ~AmbientSoundController();
    void SetSoundSuffix(const char* suffix);
    void ClassifyViewport();
    void UpdateViewport(int x, int y);
    void PlayAmbient();
    void PlayEnvironmentalSound();
    void InitializeViewportOnce();

    char* soundSuffix;
    int classificationPending;
    int viewportX;
    int viewportY;
    const char* customAmbientPrefix;
    const char* customSoundPrefix;
    int enabled;
    unsigned short ambientChannelIndex;
    unsigned short environmentalSoundChannelIndex;
    int primaryEnvironmentType;
    int secondaryEnvironmentType;
    int viewportInitialized;
};

// Spatial visitor retaining the nearest eligible custom ambient definition to a viewport center.
class AmbientSourceSearch
{
public:
    unsigned char VisitObject(CVXMapObj* object);

    unsigned int objectMask;
    ScriptClassDefinition* closestDefinition;
    int closestDistanceSquared;
    Point32 center;
};
#pragma pack(pop)

void BuildForestDecorFlags();

extern unsigned char g_forestDecorFlags[256];
