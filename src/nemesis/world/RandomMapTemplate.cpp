#include "world/RandomMapTemplate.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/NoiseGenerator.h"
#include "base/Strings.h"
#include "base/TextParsing.h"
#include "editor/ConversationEditor.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "graphics/Palette.h"
#include "platform/CRuntime.h"
#include "platform/DirectoryEnumerator.h"
#include "resource/HPFileSystem.h"
#include "resource/IndexedHandlePool.h"
#include "resource/NativeFile.h"
#include "resource/XmlParser.h"
#include "ui/GameControlLoader.h"
#include "world/Fog.h"
#include "world/RandomMapGenerator.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/memory.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
const char* const kColorMeanings[] =
{
    "sea", "land", "player-stronghold", "ind-stronghold", "village", "mountain"
};

bool IsAttribute(const XmlElement& tag, unsigned int index, const char* name)
{
    return index < tag.attributeCount && _stricmp(tag.attributes[index].name, name) == 0;
}

__forceinline int ParseInteger(const char* escapedText)
{
    return ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(UnescapeXmlText(escapedText).c_str()));
}

__forceinline void ParseFloat(const char* escapedText, float* value)
{
    sscanf(UnescapeXmlText(escapedText).c_str(), "%f", value);
}

const int kTemplateSideLength = 512;
const int kTemplateCellCount = kTemplateSideLength * kTemplateSideLength;
const unsigned int kMirrorTransform = 1;
const unsigned int kRotationTransform = 6;
const unsigned int kQuarterTurn = 2;
const unsigned int kHalfTurn = 4;
const unsigned int kThreeQuarterTurn = 6;
const int kDisplacementSeedMaximum = 15;

void CenterDisplacementNoise(NoiseGenerator& noise)
{
    for (int row = 0; row < noise.sideLength; ++row)
    {
        for (int column = 0; column < noise.sideLength; ++column)
        {
            noise.samples[row * noise.sideLength + column] -= 0.5f;
        }
    }
}

void AttenuateDisplacementEdges(NoiseGenerator& noise, float edgeFraction, bool horizontal)
{
    const int sideLength = noise.sideLength;
    const float width = static_cast<float>(sideLength);
    const float band = static_cast<float>(sideLength) * edgeFraction;
    const float inverseBand = 1.0f / band;
    for (int row = 0; row < noise.sideLength; ++row)
    {
        for (int column = 0; column < noise.sideLength; ++column)
        {
            const int edgeCoordinate = horizontal ? column : row;
            const float coordinate = static_cast<float>(edgeCoordinate);
            float& value = noise.samples[row * noise.sideLength + column];
            if (coordinate < band)
            {
                value = coordinate * inverseBand * value;
            }
            if (static_cast<double>(coordinate) > static_cast<double>(width) - static_cast<double>(band))
            {
                value = static_cast<float>(sideLength - edgeCoordinate) * inverseBand * value;
            }
        }
    }
}

enum
{
    PlacementGroupCount = 16,
    UnassignedPlacementGroup = 0,
    UnusedPlacementSlot = -1,
    ClassificationCount = 6
};

enum
{
    kTemplateSide = 512,
    kTemplateLastCoordinate = 511,
    kClassificationCount = 6,
    kWaterCell = 0,
    kUnlabeledLandCell = 1,
    kFirstLandRegion = 2,
    kFeatureMarginScale = 614400,
    kMaximumColorDistance = 32767
};

struct TemplateCell
{
    unsigned short x;
    unsigned short y;
};

stl::vector<Point32>& FeatureCenters(RandomMapTemplate& map, unsigned int classification)
{
    switch (classification)
    {
    case 0: return map.waterCenters;
    case 1: return map.landCenters;
    case 2: return map.playerStrongholdCenters;
    case 3: return map.independentStrongholdCenters;
    case 4: return map.villageCenters;
    default: return map.mountainCenters;
    }
}

constexpr int kTemplateGridSide = 512;
constexpr int kCrossRegionPenaltyMapSize = 16384;
constexpr int kStartingLocationBoundaryScale = 524288;
constexpr int kStartingLocationSeparationScale = 1792000;
constexpr int kUnassignedPlacementGroup = -1;
constexpr unsigned int kNoWorstPlacement = static_cast<unsigned int>(-1);
constexpr float kInitialPlacementDistance = -1.0f;
constexpr float kInitialMinimumDistance = 1.0e12f;
const unsigned int kWorldUnitsPerTile = 32;
const int kStrongholdEdgeMargin = 1024;
const int kInactiveStrongholdSlot = -1;
const unsigned int kPlacementIterationsPerSlotPair = 3;
const unsigned int kInitialRandomPlacementCount = 128;
const unsigned int kReplacementPlacementCount = 24;
const unsigned int kReplacementAttemptLimit = 100;
const unsigned int kPlacementRetryLimit = 500;
const unsigned int kStagnantPlacementLimit = 25;
const int kStrongholdSeparationNumerator = 1792000;

unsigned int SquaredPointDistance(const Point32& first, const Point32& second)
{
    const unsigned int dx = static_cast<unsigned int>(first.x) - static_cast<unsigned int>(second.x);
    const unsigned int dy = static_cast<unsigned int>(first.y) - static_cast<unsigned int>(second.y);
    return dx * dx + dy * dy;
}

void ScaleTemplatePoint(Point32& point, int scale)
{
    point.x = static_cast<int>(static_cast<unsigned int>(point.x) * static_cast<unsigned int>(scale));
    point.y = static_cast<int>(static_cast<unsigned int>(point.y) * static_cast<unsigned int>(scale));
}

const unsigned int kTemplateXmlBufferCapacity = 4096;
const unsigned int kTemplateSizeSlotCount = 8;
const unsigned int kTemplateSizeNameCapacity = 64;

Logger* GetTemplateLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

void AssignDecodedString(stl::string& destination, const char* first)
{
    destination.assign(first, first + strlen(first));
}

bool IsNamed(const char* name, const char* expected)
{
    return _stricmp(name, expected) == 0;
}
}

const char* RandomMapTemplate::ParseTag(unsigned int unused, void* node)
{
    const XmlElement& tag = *static_cast<const XmlElement*>(node);
    unsigned int index = 0;
    if (_stricmp(tag.name, "bitmap") == 0)
    {
        while (index < tag.attributeCount)
        {
            const unsigned int firstUnread = index;
            if (IsAttribute(tag, index, "file"))
                bitmapPath = UnescapeXmlText(tag.attributes[index++].value).c_str();
            if (index == firstUnread)
                ++index;
        }
    }
    else if (_stricmp(tag.name, "transform") == 0)
    {
        while (index < tag.attributeCount)
        {
            const unsigned int firstUnread = index;
            if (IsAttribute(tag, index, "allow-rotate"))
                allowRotation = ParseInteger(tag.attributes[index++].value);
            if (IsAttribute(tag, index, "allow-mirror"))
                allowMirror = ParseInteger(tag.attributes[index++].value);
            if (index == firstUnread)
                ++index;
        }
    }
    else if (_stricmp(tag.name, "distortion") == 0)
    {
        while (index < tag.attributeCount)
        {
            const unsigned int firstUnread = index;
            if (IsAttribute(tag, index, "amp"))
                ParseFloat(tag.attributes[index++].value, &distortionAmplitude);
            if (IsAttribute(tag, index, "first-oct"))
                firstDistortionOctave = ParseInteger(tag.attributes[index++].value);
            if (IsAttribute(tag, index, "number-octs"))
                distortionOctaveCount = ParseInteger(tag.attributes[index++].value);
            if (IsAttribute(tag, index, "persist"))
                ParseFloat(tag.attributes[index++].value, &distortionPersistence);
            if (index == firstUnread)
                ++index;
        }
    }
    else if (_stricmp(tag.name, "color-code") == 0)
    {
        stl::string meaning;
        while (index < tag.attributeCount)
        {
            const unsigned int firstUnread = index;
            if (IsAttribute(tag, index, "meaning"))
                meaning = UnescapeXmlText(tag.attributes[index++].value).c_str();
            if (index == firstUnread)
                ++index;
        }
        if (meaning.empty())
            return g_iniInvalidIntegerError;

        unsigned int kind;
        for (unsigned int candidate = 0; candidate < 6; ++candidate)
        {
            if (meaning == kColorMeanings[candidate])
                kind = candidate;
        }
        ParseColorAttributes(reinterpret_cast<XmlParseContext*>(unused), static_cast<XmlElement*>(node),
            reinterpret_cast<IniColor*>(&classificationColors[kind]));
    }
    return nullptr;
}

RandomMapTemplate::RandomMapTemplate()
    : horizontalDisplacement(kTemplateSideLength),
      verticalDisplacement(kTemplateSideLength),
      playerStrongholdPoints(&playerStrongholdCenters),
      independentStrongholdPoints(&independentStrongholdCenters),
      villagePoints(&villageCenters),
      mountainPoints(&mountainCenters)
{
    distortionAmplitude = 0.0f;
    firstDistortionOctave = 0;
    distortionOctaveCount = 0;
    landMask = new float[kTemplateCellCount];
    regionGrid = new unsigned char[kTemplateCellCount];
    allowMirror = 0;
    allowRotation = 0;
}

RandomMapTemplate::~RandomMapTemplate()
{
    if (landMask)
    {
        delete[] landMask;
    }
    if (regionGrid)
    {
        delete[] regionGrid;
    }
}

const char* RandomMapTemplate::GenerateFromTemplates(TemplateGenerationOptions* options, NoiseGenerator* output)
{
    mapSize = options->mapSize;

    bool usedGroups[PlacementGroupCount] = {};
    for (unsigned int index = 0; index < options->placementGroups.size(); ++index)
    {
        int group = options->placementGroups[index];
        if (group > UnassignedPlacementGroup)
            usedGroups[group] = true;
    }

    int nextGroup = 0;
    while (nextGroup < PlacementGroupCount && usedGroups[nextGroup])
        ++nextGroup;

    placementGroups.resize(options->placementGroups.size(), 0);
    for (unsigned int index = 0; index < placementGroups.size(); ++index)
    {
        int group = options->placementGroups[index];
        if (group != UnassignedPlacementGroup)
        {
            placementGroups[index] = group;
            continue;
        }
        placementGroups[index] = nextGroup;
        do
        {
            ++nextGroup;
        } while (nextGroup < PlacementGroupCount && usedGroups[nextGroup]);
    }

    while (placementGroups.back() == UnusedPlacementSlot)
        placementGroups.pop_back();

    const char* error = GenerateDisplacementNoise();
    if (error)
        return error;

    stl::string current;
    stl::vector<stl::string> candidates;
    if (bitmapPath.back() == '/')
    {
        stl::string directory = bitmapPath;
        DialogFileSearch found;
        if (g_findFirst(&found, directory.c_str()))
            return g_errorPathNotFound;

        do
        {
            if ((found.attributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
                continue;

            stl::string lowercaseName = found.filename;
            for (unsigned int index = 0; index < lowercaseName.size(); ++index)
                lowercaseName[index] = static_cast<char>(tolower(lowercaseName[index]));

            if (lowercaseName.size() >= 3
                && strcmp(lowercaseName.c_str() + lowercaseName.size() - 3, "bmp") == 0)
                candidates.push_back(directory + found.filename);
        } while (g_findNext(&found) == nullptr);

        stl::sort(candidates.begin(), candidates.end());
        for (unsigned int index = 1; index < candidates.size(); ++index)
        {
            int otherIndex = g_game->randomGenerators[0].NextInt(0, index);
            stl::string saved = candidates[index];
            candidates[index] = candidates[otherIndex];
            candidates[otherIndex] = saved;
        }
    }
    else
    {
        candidates.push_back(bitmapPath);
    }

    for (unsigned int index = 0; index < candidates.size(); ++index)
    {
        current = candidates[index];
        FormatSharedString("\nAttempting generation based on template %s\n", current.c_str());
        error = LoadBitmapTemplate(current);
        if (error)
            return error;

        if (playerStrongholdPoints->size() < placementGroups.size() || OptimizeStrongholdPlacement())
            continue;

        BuildRegionPointChains();
        return ScaleCoordinatesAndResampleNoise(output);
    }
    return g_iniInvalidIntegerError;
}

const char* RandomMapTemplate::GenerateDisplacementNoise()
{
    horizontalDisplacement.SetGeometricOctaveAmplitudes(
        firstDistortionOctave, distortionOctaveCount, distortionPersistence);
    verticalDisplacement.SetGeometricOctaveAmplitudes(
        firstDistortionOctave, distortionOctaveCount, distortionPersistence);

    unsigned int seed = g_game->randomGenerators[0].NextInt(0, kDisplacementSeedMaximum);
    horizontalDisplacement.Generate(seed);
    horizontalDisplacement.Normalize();
    CenterDisplacementNoise(horizontalDisplacement);
    AttenuateDisplacementEdges(horizontalDisplacement, distortionAmplitude, true);

    seed = g_game->randomGenerators[0].NextInt(0, kDisplacementSeedMaximum);
    verticalDisplacement.Generate(seed);
    verticalDisplacement.Normalize();
    CenterDisplacementNoise(verticalDisplacement);
    AttenuateDisplacementEdges(verticalDisplacement, distortionAmplitude, false);
    return nullptr;
}

void RandomMapTemplate::ApplyRandomTransform()
{
    if (!allowRotation && !allowMirror)
    {
        return;
    }

    unsigned int transform = g_game->randomGenerators[0].NextInt(0, kMirrorTransform | kRotationTransform);
    if (!allowRotation)
    {
        transform &= kMirrorTransform;
    }
    if (!allowMirror)
    {
        transform &= kRotationTransform;
    }

    float* transformedLandMask = new float[kTemplateCellCount];
    unsigned char* transformedRegionGrid = new unsigned char[kTemplateCellCount];
    for (int y = 0; y < kTemplateSideLength; ++y)
    {
        for (int x = 0; x < kTemplateSideLength; ++x)
        {
            int sourceY = y;
            int sourceX = x;
            switch (transform & kRotationTransform)
            {
            case kQuarterTurn:
                sourceY = x;
                sourceX = kTemplateSideLength - 1 - y;
                break;
            case kHalfTurn:
                sourceY = kTemplateSideLength - 1 - y;
                sourceX = kTemplateSideLength - 1 - x;
                break;
            case kThreeQuarterTurn:
                sourceY = kTemplateSideLength - 1 - x;
                sourceX = y;
                break;
            }
            if (transform & kMirrorTransform)
            {
                sourceX = kTemplateSideLength - 1 - sourceX;
            }
            const int sourceIndex = sourceY * kTemplateSideLength + sourceX;
            const int destinationIndex = y * kTemplateSideLength + x;
            transformedLandMask[destinationIndex] = landMask[sourceIndex];
            transformedRegionGrid[destinationIndex] = regionGrid[sourceIndex];
        }
    }

    delete[] landMask;
    landMask = transformedLandMask;
    delete[] regionGrid;
    regionGrid = transformedRegionGrid;
}

const char* RandomMapTemplate::LoadBitmapTemplate(stl::string filename)
{
    const char* error;
    CBitmap* image = LoadBitmapFromFile(filename.c_str(), &error, 0);
    if (error)
    {
        return error;
    }
    if (image->width != kTemplateSide || image->height != kTemplateSide)
    {
        return g_iniInvalidIntegerError;
    }
    CMemoryDC* sampler = new CMemoryDC(image);
    for (int y = 0; y < kTemplateSide; ++y)
    {
        for (int x = 0; x < kTemplateSide; ++x)
        {
            float sampleX = horizontalDisplacement.samples[y * horizontalDisplacement.sideLength + x]
                * distortionAmplitude * kPlacementCoordinateScale + x;
            float sampleY = verticalDisplacement.samples[y * verticalDisplacement.sideLength + x]
                * distortionAmplitude * kPlacementCoordinateScale + static_cast<float>(y);
            if (sampleX < 0.0f)
            {
                sampleX = 0.0f;
            }
            if (sampleY < 0.0f)
            {
                sampleY = 0.0f;
            }
            if (sampleX > kDisplacementSampleUpperBound)
            {
                sampleX = kTemplateLastCoordinate;
            }
            if (sampleY > kDisplacementSampleUpperBound)
            {
                sampleY = kDisplacementSampleUpperBound;
            }
            unsigned int pixel = image->GetPixel(static_cast<short>(sampleX), static_cast<short>(sampleY));
            unsigned int color;
            sampler->SurfaceToLocal(&pixel, &color);
            int classification;
            short distance = kMaximumColorDistance;
            FindNearestColor(classificationColors, kClassificationCount, &color, &classification, &distance);
            const int index = y * kTemplateSide + x;
            regionGrid[index] = static_cast<unsigned char>(classification);
            landMask[index] = regionGrid[index] ? 1.0f : 0.0f;
        }
    }
    ApplyRandomTransform();
    ExtractFeatureCentersAndLabelLandRegions();
    delete sampler;
    delete image;
    return 0;
}

void RandomMapTemplate::FloodFillRegion(
    unsigned int x, unsigned int y, unsigned char oldValue, unsigned char newValue, Point32* center)
{
    center->x = 0;
    center->y = 0;
    int count = 0;
    stl::deque<TemplateCell> queue;
    TemplateCell seed = { static_cast<unsigned short>(x), static_cast<unsigned short>(y) };
    queue.push_back(seed);
    regionGrid[y * kTemplateSide + x] = newValue;
    while (!queue.empty())
    {
        const TemplateCell point = queue.front();
        const int px = point.x;
        const int py = point.y;
        center->x = static_cast<int>(static_cast<unsigned int>(center->x) + px);
        center->y = static_cast<int>(static_cast<unsigned int>(center->y) + py);
        queue.pop_front();
        ++count;
        if (py > 0 && regionGrid[(py - 1) * kTemplateSide + px] == oldValue)
        {
            regionGrid[(py - 1) * kTemplateSide + px] = newValue;
            TemplateCell above = { point.x, static_cast<unsigned short>(py - 1) };
            queue.push_back(above);
        }
        if (px > 0 && regionGrid[py * kTemplateSide + px - 1] == oldValue)
        {
            regionGrid[py * kTemplateSide + px - 1] = newValue;
            TemplateCell left = { static_cast<unsigned short>(px - 1), point.y };
            queue.push_back(left);
        }
        if (px < kTemplateLastCoordinate && regionGrid[py * kTemplateSide + px + 1] == oldValue)
        {
            regionGrid[py * kTemplateSide + px + 1] = newValue;
            TemplateCell right = { static_cast<unsigned short>(px + 1), point.y };
            queue.push_back(right);
        }
        if (py < kTemplateLastCoordinate && regionGrid[(py + 1) * kTemplateSide + px] == oldValue)
        {
            regionGrid[(py + 1) * kTemplateSide + px] = newValue;
            TemplateCell below = { point.x, static_cast<unsigned short>(py + 1) };
            queue.push_back(below);
        }
    }
    center->x /= count;
    center->y /= count;
}

void RandomMapTemplate::ExtractFeatureCentersAndLabelLandRegions()
{
    const int margin = kFeatureMarginScale / mapSize;
    const int maximum = kTemplateLastCoordinate - margin;
    for (unsigned int classification = 0; classification < kClassificationCount; ++classification)
    {
        FeatureCenters(*this, classification).clear();
    }
    Point32 center;
    for (unsigned int y = 0; y < kTemplateSide; ++y)
    {
        for (unsigned int x = 0; x < kTemplateSide; ++x)
        {
            const unsigned char classification = regionGrid[y * kTemplateSide + x];
            if (classification == kWaterCell || classification == kUnlabeledLandCell)
            {
                continue;
            }
            FloodFillRegion(x, y, classification, kUnlabeledLandCell, &center);
            if (center.x >= margin && center.x <= maximum && center.y >= margin && center.y <= maximum)
            {
                FeatureCenters(*this, classification).push_back(center);
            }
        }
    }
    unsigned char nextRegion = kFirstLandRegion;
    for (unsigned int y = 0; y < kTemplateSide; ++y)
    {
        for (unsigned int x = 0; x < kTemplateSide; ++x)
        {
            if (regionGrid[y * kTemplateSide + x] == kUnlabeledLandCell)
            {
                FloodFillRegion(x, y, kUnlabeledLandCell, nextRegion, &center);
                if (++nextRegion == 0)
                {
                    nextRegion = kFirstLandRegion;
                }
            }
        }
    }
    playerStrongholdRegionIds.resize(playerStrongholdPoints->size(), 0);
    for (unsigned int index = 0; index < playerStrongholdPoints->size(); ++index)
    {
        const Point32& point = (*playerStrongholdPoints)[index];
        playerStrongholdRegionIds[index] = regionGrid[point.y * kTemplateSide + point.x];
    }
}

double RandomMapTemplate::CalculatePlacementDistance(int firstLocation, int secondLocation)
{
    const Point32& first = (*playerStrongholdPoints)[firstLocation];
    const Point32& second = (*playerStrongholdPoints)[secondLocation];
    const unsigned char firstRegion = regionGrid[first.y * kTemplateGridSide + first.x];
    const unsigned char secondRegion = regionGrid[second.y * kTemplateGridSide + second.x];
    double distance = _hypot(static_cast<double>(first.x - second.x),
                             static_cast<double>(first.y - second.y));
    if (firstRegion != secondRegion && mapSize >= kCrossRegionPenaltyMapSize)
    {
        distance += g_crossRegionPlacementDistancePenalty;
    }
    return distance;
}

void RandomMapTemplate::EvaluateStrongholdPlacement(
    stl::vector<int>* locations, float* outDanger, unsigned int* outWorstIndex)
{
    const unsigned int count = locations->size();
    stl::vector<float> scores(count, 0.0f);
    stl::vector<float> sameGroupDistances;
    stl::vector<float> otherGroupDistances;
    sameGroupDistances.reserve(count);
    otherGroupDistances.reserve(count);
    stl::vector<float> distances(count * count, kInitialPlacementDistance);

    const int boundaryQuotient = -kStartingLocationBoundaryScale / mapSize;
    const int lowerBound = -boundaryQuotient;
    const int upperBound = boundaryQuotient + kTemplateGridSide - 1;
    float minimumDistance = kInitialMinimumDistance;

    for (unsigned int candidate = 0; candidate < count; ++candidate)
    {
        if (placementGroups[candidate] == kUnassignedPlacementGroup)
        {
            continue;
        }

        const Point32& point = (*playerStrongholdPoints)[(*locations)[candidate]];
        if (point.x < lowerBound || point.x > upperBound || point.y < lowerBound || point.y > upperBound)
        {
            *outWorstIndex = candidate;
            *outDanger = kInitialMinimumDistance;
            return;
        }
    }

    for (unsigned int candidate = 0; candidate < count; ++candidate)
    {
        if (placementGroups[candidate] == kUnassignedPlacementGroup)
        {
            continue;
        }

        for (unsigned int other = 0; other < count; ++other)
        {
            if (placementGroups[other] == kUnassignedPlacementGroup || candidate == other)
            {
                continue;
            }

            float distance = distances[other * count + candidate];
            if (!(distance < kInitialPlacementDistance) && !(distance > kInitialPlacementDistance))
            {
                const float calculated = CalculatePlacementDistance((*locations)[candidate], (*locations)[other]);
                distances[candidate * count + other] = calculated;
                distances[other * count + candidate] = calculated;
                distance = distances[other * count + candidate];
            }

            if (distance < minimumDistance)
            {
                minimumDistance = distance;
            }
        }
    }

    if (static_cast<double>(kStartingLocationSeparationScale / mapSize) >= minimumDistance)
    {
        *outWorstIndex = kNoWorstPlacement;
        *outDanger = kInitialMinimumDistance;
        return;
    }

    sameGroupDistances.reserve(count);
    otherGroupDistances.reserve(count);
    for (unsigned int candidate = 0; candidate < count; ++candidate)
    {
        if (placementGroups[candidate] == kUnassignedPlacementGroup)
        {
            continue;
        }

        float sameGroupSum = 0.0f;
        for (unsigned int other = 0; other < count; ++other)
        {
            if (placementGroups[other] != kUnassignedPlacementGroup && candidate != other &&
                placementGroups[other] == placementGroups[candidate])
            {
                const float distance = distances[candidate * count + other];
                sameGroupDistances.push_back(distance);
                sameGroupSum += distance;
            }
        }

        float otherGroupSum = 0.0f;
        for (unsigned int other = 0; other < count; ++other)
        {
            if (placementGroups[other] != kUnassignedPlacementGroup &&
                placementGroups[other] != placementGroups[candidate])
            {
                const float distance = distances[candidate * count + other];
                otherGroupDistances.push_back(distance);
                otherGroupSum += distance;
            }
        }

        // Earlier candidates' distances remain part of the minima and counts.
        float sameGroupMinimum = kInitialMinimumDistance;
        double otherGroupMinimum = kPlacementInfiniteDangerSentinel;
        for (float distance : sameGroupDistances)
        {
            if (!(distance >= sameGroupMinimum))
            {
                sameGroupMinimum = distance;
            }
        }
        for (float distance : otherGroupDistances)
        {
            if (otherGroupMinimum > distance)
            {
                otherGroupMinimum = distance;
            }
        }

        const unsigned int sameGroupCount = sameGroupDistances.size();
        const unsigned int otherGroupCount = otherGroupDistances.size();
        if (sameGroupCount == 0 && otherGroupCount == 0)
        {
            *outWorstIndex = 0;
            *outDanger = 0.0f;
            return;
        }

        if (sameGroupCount == 0)
        {
            scores[candidate] = static_cast<float>(kIntensityOffsetAndSeparationScale / otherGroupMinimum);
            continue;
        }
        if (otherGroupCount == 0)
        {
            scores[candidate] = 0.0f;
            continue;
        }

        scores[candidate] = static_cast<float>(
            ((sqrt((static_cast<double>(otherGroupCount) * sameGroupSum) /
                   (static_cast<double>(sameGroupCount) * otherGroupSum)) *
              (kPlacementCoordinateScale / otherGroupMinimum)) *
             (static_cast<double>(kPlacementCoordinateScale) / sameGroupMinimum)) *
            (static_cast<double>(kPlacementCoordinateScale) / minimumDistance));

        double threshold = static_cast<double>(kStartingLocationSeparationScale / mapSize);
        if (!(minimumDistance > threshold))
        {
            scores[candidate] = static_cast<float>((threshold / minimumDistance) * scores[candidate]);
        }
        threshold = static_cast<double>(kStartingLocationSeparationScale / mapSize);
        if (!(sameGroupMinimum > threshold))
        {
            scores[candidate] = static_cast<float>((threshold / sameGroupMinimum) * scores[candidate]);
        }
        const int doubledThreshold = (kStartingLocationSeparationScale / mapSize) * 2;
        if (static_cast<double>(doubledThreshold) >= sameGroupMinimum)
        {
            scores[candidate] += scores[candidate];
        }
    }

    unsigned int worstIndex = 0;
    for (unsigned int candidate = 1; candidate < count; ++candidate)
    {
        if (!(scores[worstIndex] >= scores[candidate]))
        {
            worstIndex = candidate;
        }
    }
    *outWorstIndex = worstIndex;
    *outDanger = scores[worstIndex];
}

const char* RandomMapTemplate::OptimizeStrongholdPlacement()
{
    const unsigned int ownerCount = placementGroups.size();
    const unsigned int iterationLimit = ownerCount * ownerCount * kPlacementIterationsPerSlotPair;
    unsigned int randomCount = kInitialRandomPlacementCount;
    stl::vector<int> current;
    stl::vector<stl::vector<int> > candidates;
    RandomizeStrongholdPlacement(&current);
    stl::vector<float> dangers;

    unsigned int stagnant = 0;
    unsigned int retries = kPlacementRetryLimit;
    unsigned int worstIndex;
    float currentDanger;

    for (unsigned int iteration = 0; iteration < iterationLimit; ++iteration)
    {
        EvaluateStrongholdPlacement(&current, &currentDanger, &worstIndex);
        candidates.clear();
        if (worstIndex != static_cast<unsigned int>(-1))
        {
            for (unsigned int index = 0; index < placementGroups.size(); ++index)
            {
                if (placementGroups[index] == placementGroups[worstIndex] ||
                    placementGroups[index] == kInactiveStrongholdSlot)
                {
                    continue;
                }

                candidates.push_back(current);
                stl::swap(candidates.back()[index], candidates.back()[worstIndex]);
            }

            for (unsigned int replacement = 0; replacement < kReplacementPlacementCount; ++replacement)
            {
                unsigned int attempts = 0;
                int location;
                do
                {
                    location = g_game->randomGenerators[0].NextInt(0, playerStrongholdPoints->size() - 1);
                    if (stl::find(current.begin(), current.end(), location) == current.end())
                    {
                        break;
                    }
                    ++attempts;
                } while (attempts < kReplacementAttemptLimit);

                if (attempts == kReplacementAttemptLimit)
                {
                    break;
                }
                candidates.push_back(current);
                candidates.back()[worstIndex] = location;
            }
        }

        for (unsigned int remaining = randomCount; remaining != 0; --remaining)
        {
            candidates.push_back(current);
            RandomizeStrongholdPlacement(&candidates.back());
        }

        dangers.resize(candidates.size(), 0.0f);
        for (unsigned int index = 0; index < candidates.size(); ++index)
        {
            EvaluateStrongholdPlacement(&candidates[index], &dangers[index], &worstIndex);
        }

        worstIndex = 0;
        for (unsigned int index = 1; index < dangers.size(); ++index)
        {
            if (!(dangers[index] >= dangers[worstIndex]))
            {
                worstIndex = index;
            }
        }

        if (dangers[worstIndex] >= kPlacementInfiniteDangerSentinel)
        {
            FormatSharedString("PLUSINF Maxdanger, attempt %d\n", retries);
            if (retries == 0)
            {
                break;
            }
            --iteration;
            --retries;
            randomCount += 2;
        }
        else if (!(dangers[worstIndex] >= currentDanger))
        {
            FormatSharedString("Improvement = Min of MaxDangers is %f\n", double(dangers[worstIndex]));
            current = candidates[worstIndex];
            stagnant = 0;
        }
        else
        {
            FormatSharedString("NO IMPROVEMENT = Min of MaxDangers is %f\n", double(dangers[worstIndex]));
            if (++stagnant == kStagnantPlacementLimit)
            {
                break;
            }
        }
    }

    if (retries == 0 ||
        (stagnant == kStagnantPlacementLimit && dangers[worstIndex] >= kPlacementInfiniteDangerSentinel))
    {
        return g_rleMappingError;
    }

    for (unsigned int index = 0; index < current.size(); ++index)
    {
        if (placementGroups[index] == kInactiveStrongholdSlot)
        {
            continue;
        }

        const Point32 origin = (*playerStrongholdPoints)[current[index]];
        FormatSharedString("Stronghold at %d, %d\n", origin.x, origin.y);
        for (unsigned int other = 0; other < current.size(); ++other)
        {
            if (placementGroups[other] == kInactiveStrongholdSlot || index == other)
            {
                continue;
            }

            Point32 position = (*playerStrongholdPoints)[current[other]];
            unsigned int distance = IntegerSquareRoot(SquaredPointDistance(position, origin));
            position = (*playerStrongholdPoints)[current[other]];
            FormatSharedString("-- Stronghold at %d, %d, distance = %d\n", position.x, position.y, distance);
            position = (*playerStrongholdPoints)[current[other]];
            distance = IntegerSquareRoot(SquaredPointDistance(position, origin));
            if (distance < static_cast<unsigned int>(kStrongholdSeparationNumerator / mapSize))
            {
                return g_rleMappingError;
            }
        }
    }

    strongholdLocations = current;
    return 0;
}

void RandomMapTemplate::RandomizeStrongholdPlacement(stl::vector<int>* result)
{
    result->resize(placementGroups.size(), 0);
    for (unsigned int index = 0; index < result->size(); ++index)
    {
        if (placementGroups[index] == kInactiveStrongholdSlot)
        {
            (*result)[index] = kInactiveStrongholdSlot;
            continue;
        }

        int candidate;
        unsigned int previous;
        do
        {
            candidate = g_game->randomGenerators[0].NextInt(0, playerStrongholdPoints->size() - 1);
            for (previous = 0; previous < index; ++previous)
            {
                if (placementGroups[previous] != kInactiveStrongholdSlot && (*result)[previous] == candidate)
                {
                    break;
                }
            }
        } while (previous != index);
        (*result)[index] = candidate;
    }
}

void RandomMapTemplate::BuildRegionPointChains()
{
    stl::vector<int> visited(mountainPoints->size(), 0);
    for (;;)
    {
        unsigned int current = stl::find(visited.begin(), visited.end(), 0) - visited.begin();
        if (current == visited.size())
        {
            break;
        }

        for (;;)
        {
            visited[current] = 1;
            float nearestDistance = kNearestPointInitialDistance;
            unsigned int nearest = static_cast<unsigned int>(-1);
            if (mountainPoints->empty())
            {
                break;
            }

            for (unsigned int candidate = 0; candidate < mountainPoints->size(); ++candidate)
            {
                if (visited[candidate] != 0)
                {
                    continue;
                }
                const Point32& candidatePoint = (*mountainPoints)[candidate];
                const Point32& currentPoint = (*mountainPoints)[current];
                if (regionGrid[candidatePoint.y * kTemplateGridSide + candidatePoint.x] !=
                    regionGrid[currentPoint.y * kTemplateGridSide + currentPoint.x])
                {
                    continue;
                }

                const double distance = sqrt(static_cast<double>(
                    static_cast<int>(SquaredPointDistance(currentPoint, candidatePoint))));
                if (!(distance >= nearestDistance))
                {
                    nearest = candidate;
                    nearestDistance = static_cast<float>(distance);
                }
            }

            if (nearestDistance >= kSharedDistanceAndIntensityStep)
            {
                break;
            }
            if (IntegerSquareRoot(SquaredPointDistance((*mountainPoints)[nearest], (*mountainPoints)[current])) != 0)
            {
                MountainSegment segment;
                segment.start = (*mountainPoints)[current];
                segment.end = (*mountainPoints)[nearest];
                mountainSegments.push_back(segment);
            }
            current = nearest;
        }
    }
}

const char* RandomMapTemplate::ScaleCoordinatesAndResampleNoise(NoiseGenerator* destination)
{
    const int scale = static_cast<int>(
        static_cast<unsigned int>(destination->sideLength) * kWorldUnitsPerTile) / kTemplateGridSide;
    stl::vector<Point32>* pointLists[] =
    {
        &waterCenters, &landCenters, &playerStrongholdCenters,
        &independentStrongholdCenters, &villageCenters, &mountainCenters
    };
    for (unsigned int list = 0; list < 6; ++list)
    {
        for (unsigned int index = 0; index < pointLists[list]->size(); ++index)
        {
            ScaleTemplatePoint((*pointLists[list])[index], scale);
        }
    }
    for (unsigned int index = 0; index < mountainSegments.size(); ++index)
    {
        ScaleTemplatePoint(mountainSegments[index].start, scale);
        ScaleTemplatePoint(mountainSegments[index].end, scale);
    }

    for (unsigned int index = 0; index < playerStrongholdPoints->size(); ++index)
    {
        Point32& point = (*playerStrongholdPoints)[index];
        if (point.x < kStrongholdEdgeMargin)
        {
            point.x = kStrongholdEdgeMargin;
        }
        if (point.y < kStrongholdEdgeMargin)
        {
            point.y = kStrongholdEdgeMargin;
        }
        const int maximum = static_cast<int>(
            (static_cast<unsigned int>(destination->sideLength) - kWorldUnitsPerTile) * kWorldUnitsPerTile);
        if (point.x > maximum)
        {
            point.x = maximum;
        }
        if (point.y > maximum)
        {
            point.y = maximum;
        }
    }

    if (destination->sideLength == kTemplateGridSide)
    {
        for (unsigned int y = 0; y < kTemplateGridSide; ++y)
        {
            stl::copy(landMask + y * kTemplateGridSide, landMask + (y + 1) * kTemplateGridSide,
                destination->samples + y * destination->sideLength);
        }
    }
    else if (destination->sideLength == kTemplateGridSide / 2)
    {
        for (unsigned int y = 0; y < kTemplateGridSide; y += 2)
        {
            for (unsigned int x = 0; x < kTemplateGridSide; x += 2)
            {
                destination->samples[(y / 2) * destination->sideLength + x / 2] =
                    (landMask[y * kTemplateGridSide + x] +
                     landMask[y * kTemplateGridSide + x + 1] +
                     landMask[(y + 1) * kTemplateGridSide + x] +
                     landMask[(y + 1) * kTemplateGridSide + x + 1]) * 0.25f;
            }
        }
    }
    else if (destination->sideLength == kTemplateGridSide * 2)
    {
        float amplitudes[16] = {};
        destination->SetOctaveAmplitudes(amplitudes, destination->sizeExponent - 1);
        const unsigned int sampleCount = kTemplateGridSide * kTemplateGridSide;
        float* source = stl::allocator<float>().allocate(sampleCount);
        stl::copy(landMask, landMask + sampleCount, source);
        destination->SetOctave(destination->sizeExponent - 1, 1.0f, source);
        destination->Generate(0);

        unsigned int index = 0;
        for (int y = 0; y < destination->sideLength; ++y)
        {
            for (int x = 0; x < destination->sideLength; ++x)
            {
                float& value = destination->samples[index++];
                if (!(value >= 0.0f))
                {
                    value = 0.0f;
                }
                else if (value > 1.0f)
                {
                    value = 1.0f;
                }
            }
        }
    }
    else
    {
        return g_invalidCompressionArgumentError;
    }
    return 0;
}

char* RandomMapTemplateMetadata::LoadXml(const char* filename)
{
    XmlParseContext parser(this, g_memoryPointerPool, 0);
    displayName = kEmptyTextLiteral;
    templatePath = filename;
    char* error = static_cast<char*>(parser.ParseFile(filename, kTemplateXmlBufferCapacity));
    if (!error && displayName == kEmptyTextLiteral)
    {
        error = const_cast<char*>(g_iniInvalidIntegerError);
    }
    if (error && GetTemplateLogger()->reportInvalidThread)
    {
        LogFormatted(GetTemplateLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetTemplateLogger(), "Could not parse random map xml %s", filename);
    }
    return error;
}

const char* RandomMapTemplateMetadata::ParseTag(unsigned int unused, void* node)
{
    XmlElement* element = static_cast<XmlElement*>(node);
    if (IsNamed(element->name, "map-template"))
    {
        for (unsigned int index = 0; index < element->attributeCount; ++index)
        {
            if (IsNamed(element->attributes[index].name, "name"))
            {
                AssignDecodedString(displayName, UnescapeXmlText(element->attributes[index].value).c_str());
            }
        }
        return 0;
    }
    if (!IsNamed(element->name, "limit") || !IsNamed(element->previous->name, "map-template"))
    {
        return 0;
    }

    stl::string mapSize;
    int maxPlayers;
    for (unsigned int index = 0; index < element->attributeCount;)
    {
        bool consumed = false;
        if (IsNamed(element->attributes[index].name, "map-size"))
        {
            AssignDecodedString(mapSize, UnescapeXmlText(element->attributes[index].value).c_str());
            if (++index >= element->attributeCount)
            {
                break;
            }
            consumed = true;
        }
        if (IsNamed(element->attributes[index].name, "max-players"))
        {
            maxPlayers = ParseDecimalTextInteger(
                reinterpret_cast<const unsigned char*>(UnescapeXmlText(element->attributes[index].value).c_str()));
            if (++index >= element->attributeCount)
            {
                break;
            }
            consumed = true;
        }
        if (!consumed)
        {
            ++index;
        }
    }
    if (displayName == kEmptyTextLiteral)
    {
        return g_iniInvalidIntegerError;
    }
    sizes[templatePath][mapSize] = maxPlayers;
    return 0;
}

void InitializeRandomMapTemplateMetadata()
{
    new (&g_randomMapTemplateMetadata) RandomMapTemplateMetadata();
    atexit(DestroyRandomMapTemplateMetadata);
}

void DestroyRandomMapTemplateMetadata()
{
    g_randomMapTemplateMetadata.~RandomMapTemplateMetadata();
}

unsigned int GetRandomMapTemplateSize(stl::string templatePath, int sizeIndex)
{
    const char sizeNames[kTemplateSizeSlotCount][kTemplateSizeNameCapacity] = { "small", "medium", "large" };
    if (g_randomMapTemplateMetadata.sizes.find(templatePath) == g_randomMapTemplateMetadata.sizes.end())
    {
        g_randomMapTemplateMetadata.LoadXml(templatePath.c_str());
    }
    stl::string sizeName(sizeNames[sizeIndex]);
    return g_randomMapTemplateMetadata.sizes[templatePath][sizeName];
}

stl::string RandomMapTemplateMetadata::GetDisplayName(stl::string templatePath)
{
    g_randomMapTemplateMetadata.LoadXml(templatePath.c_str());
    return g_randomMapTemplateMetadata.displayName;
}
