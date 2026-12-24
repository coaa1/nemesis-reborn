#pragma once
#include "base/Geometry.h"
#include "graphics/Bitmap.h"

class CBitmap;
class PackedGrid32x8;
class Point32;
class TerrainView;

#pragma pack(push, 2)
// Projected coordinates and bitmap resource for one minimap image.
struct MiniMapImageRecord
{

    int centerX;
    int centerY;
    unsigned int resource;
};

// Temporary terrain tile renderer with scaling, destination image, and resource caches.
class TerrainTextureRenderer
{
public:
    void ReleaseCachedResources();
    void RenderTiles();
    void RenderTile(Point32* destination, Point32* tileOrigin, int pixelHeight);
    void CopyTerrainStrip(const Point32* position, const Point32* tileOrigin, int terrainIndex, int rowCount);
    void BlendTerrainTransition(Point32* position, Point32* tileOrigin, int terrainIndex, int height, int maskIndex);
    void LoadTerrainBitmaps();

    int scaleShift;
    int tilePixelWidth;
    int tilePixelHeight;
    CBitmap* destinationImage;
    CBitmap* cachedResources[256];
    CBitmap* additionalCachedResources[32];
};
#pragma pack(pop)

void ApplyTerrainHeightAndLighting(CBitmap* source, CBitmap* destination, int scaleShift);
void RenderTerrainTextures(CBitmap* destination, unsigned int scaleShift);
void InitializeRgb555ShadeTables();
void PrepareTerrainTransitionMask(CBitmap* bitmap);
void UpdateTerrainShadingInRect(PackedGrid32x8* heights, PackedGrid32x8* shading, unsigned int startX, unsigned int startY, int endX, int endY);
void CalculateTerrainPrelighting(PackedGrid32x8* heightMap, PackedGrid32x8* lightMap, unsigned int left, unsigned int top, int right, int bottom, int minimum, double lightX, double lightY, double lightZ);
void CalculateTerrainDirectionalLighting(TerrainView* terrain, unsigned int left, unsigned int top, unsigned int right, unsigned int bottom, int minimum, int lightX, int lightY, int lightZ);

extern const double kMaximumMaskIntensity;
extern const double kFloatingZero;
extern const float kLowerIntensityBandUpperBound;
extern const float kMiddleIntensityBandUpperBound;
extern const float kMiddleIntensityBandLowerBound;
extern const float kUpperIntensityBandUpperBound;
extern const float kUpperIntensityBandLowerBound;
extern const float kCenteredIntensityGain;
extern const double kLightKernelWeightNumerator;
extern const double kLightDirectionSectorsPerDegree;
extern const double kLightDirectionRoundingDegrees;
extern const double kTerrainNeutralLightIntensity;
extern const double kTerrainNormalVerticalComponentSquared;
extern const double kLightAzimuthFullTurnDegrees;
extern const double kLightAzimuthHalfTurnDegrees;
extern const double kLightAzimuthArctangentScale;
extern const float kVerticalLightAzimuthBaseDegrees;
extern const float kNegativeVerticalLightAzimuthOffsetDegrees;
extern const double kLightNearZeroLowerBound;
extern const double kMinimumLightIntensityNormalization;
extern int g_lastTerrainAnimationTick;
extern const unsigned short kNegativeKindBlendLaneIncrement[4];
extern const unsigned short kNegativeKindBlendRedMask[4];
extern const unsigned short kNegativeKindBlendGreenCenterBits[4];
extern const unsigned short kNegativeKindBlendBlueMask[4];
extern const unsigned short kNegativeKindBlendGreenMask[4];
extern const unsigned short kZeroKindBlendLaneIncrement[4];
extern const unsigned short kZeroKindBlendRedMask[4];
extern const unsigned short kZeroKindBlendGreenCenterBits[4];
extern const unsigned short kZeroKindBlendBlueMask[4];
extern const unsigned short kZeroKindBlendGreenMask[4];
extern const unsigned short kPositiveKindBlendLaneIncrement[4];
extern const unsigned short kPositiveKindBlendRedMask[4];
extern const unsigned short kPositiveKindBlendGreenCenterBits[4];
extern const unsigned short kPositiveKindBlendBlueMask[4];
extern const unsigned short kPositiveKindBlendGreenMask[4];
extern unsigned short g_rgb555RedShadeTable[32][32];
extern unsigned short g_rgb555GreenBlueShadeTable[32][32][32];
extern int g_terrainAnimationUpdateSuppression;
