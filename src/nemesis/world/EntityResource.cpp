#include "world/EntityResource.h"

#include "base/Geometry.h"
#include "base/StandardContainers.h"
#include "base/TextParsing.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/Transportation.h"
#include "graphics/VXImage.h"
#include "resource/File.h"
#include "resource/IndexedHandlePool.h"
#include "resource/XmlParser.h"
#include "world/MapFileCodec.h"
#include "world/MapResourceData.h"
#include "world/SpatialCoverage.h"

#include "stl/algorithm.h"
#include "stl/map.h"
#include "stl/string.h"

namespace
{
enum
{
    EntityXmlBufferCapacity = 16384,
    AnimationTrailingDurationCount = 2
};

constexpr int EntityImageCapacity = 32;
constexpr int EntityLayerCapacity = 32;
constexpr int AnimationFrameCapacity = 64;

int ParseInteger(const char* escapedText)
{
    return ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(UnescapeXmlText(escapedText).c_str()));
}

// Walks the attributes of an element; attributes nobody takes are skipped.
class AnimationXmlAttributeCursor
{
public:
    explicit AnimationXmlAttributeCursor(const XmlElement& element) : element(element), index(0), taken(false)
    {
    }

    bool AtEnd() const
    {
        return index >= element.attributeCount;
    }

    // Returns the current attribute and moves past it, or nullptr if it has another name.
    const XmlAttribute* Take(const char* name)
    {
        if (AtEnd() || _stricmp(element.attributes[index].name, name) != 0)
        {
            return nullptr;
        }
        taken = true;
        return &element.attributes[index++];
    }

    void ReadInteger(const char* name, int& value)
    {
        if (const XmlAttribute* attribute = Take(name))
        {
            value = ParseInteger(attribute->value);
        }
    }

    void SkipUnknown()
    {
        if (!taken)
        {
            ++index;
        }
        taken = false;
    }

private:
    const XmlElement& element;
    unsigned int index;
    bool taken;
};

constexpr int EntityPointLimit = 64;

enum ImageDrawMode
{
    DrawIndex = 1,
    DrawPlayerColor = 2,
    DrawShadow = 4,
    DrawClouds = 5
};

enum ImageRemapMode
{
    RemapPingPong = 1,
    RemapReverse = 2
};

struct GridFileHeader
{
    unsigned int signature;
    unsigned int size;
    unsigned int version;
    unsigned int width;
    unsigned int height;
};

const char* GetImageDrawModeText(int mode)
{
    switch (mode)
    {
    case DrawShadow:
        return "shadow";
    case DrawIndex:
        return "index";
    case DrawPlayerColor:
        return "player_color";
    case DrawClouds:
        return "clouds";
    default:
        return "normal";
    }
}

const char* GetImageRemapModeText(int mode)
{
    switch (mode)
    {
    case RemapPingPong:
        return "pingpong";
    case RemapReverse:
        return "reverse";
    default:
        return "none";
    }
}

// The duration table starts with two entries that belong to no frame.
// The last two frames of an animation do not contribute to the image bounds.
const int TrailingFramesWithoutBounds = 2;

size_t GetDirectoryLength(const char* path)
{
    size_t length = strlen(path);
    while (length > 0 && path[length - 1] != '\\' && path[length - 1] != '/')
    {
        --length;
    }
    return length;
}

bool IsEmptyBounds(const Rect32& bounds)
{
    return bounds.left > bounds.right || bounds.top > bounds.bottom;
}

void IncludeBounds(Rect32& total, const Rect32& imageBounds, int offsetX, int offsetY)
{
    const Rect32 placed(imageBounds.left + offsetX, imageBounds.top + offsetY, imageBounds.right + offsetX,
                        imageBounds.bottom + offsetY);
    if (IsEmptyBounds(placed))
    {
        return;
    }
    if (IsEmptyBounds(total))
    {
        total = placed;
        return;
    }
    total.left = stl::min(total.left, placed.left);
    total.top = stl::min(total.top, placed.top);
    total.right = stl::max(total.right, placed.right);
    total.bottom = stl::max(total.bottom, placed.bottom);
}

int SumFrameDurations(const AnimationConfig& animation)
{
    int total = 0;
    for (int frame = 0; frame < animation.maxFrameIndex; ++frame)
    {
        total += animation.frameDurations[frame];
    }
    return total;
}

void IncludeLayerBounds(EntityResource& resource)
{
    for (int layerIndex = 0; layerIndex < resource.layerCount; ++layerIndex)
    {
        const EntityLayer& layer = resource.layers[layerIndex];
        CVXImage* image = resource.images[layer.imageIndex];
        for (int variation = 0; variation < resource.variationCount; ++variation)
        {
            Rect32 bounds;
            IncludeBounds(resource.imageBounds, *image->GetBounds(&bounds), layer.offsetX, layer.offsetY);
        }
    }
}

void IncludeFrameBounds(EntityResource& resource, CVXImage* image, int frameCount, short offsetX, short offsetY)
{
    for (int variation = 0; variation < resource.variationCount; ++variation)
    {
        for (int frame = 0; frame < frameCount && frame < image->GetCellHeight(); ++frame)
        {
            if (variation < image->GetCellWidth())
            {
                image->SetOffset(variation, frame);
                Rect32 bounds;
                IncludeBounds(resource.imageBounds, *image->GetBounds(&bounds), offsetX, offsetY);
            }
        }
    }
}

void IncludeAnimationBounds(EntityResource& resource, const AnimationConfig& animation)
{
    for (int layerIndex = 0; layerIndex < resource.layerCount; ++layerIndex)
    {
        const EntityLayer& layer = resource.layers[layerIndex];
        int imageIndex = layer.imageIndex;
        Point32 offset(layer.offsetX, layer.offsetY);
        if (animation.layerImageReplacements[layerIndex] > 0)
        {
            imageIndex = animation.layerImageReplacements[layerIndex];
            offset = animation.layerOffsets[layerIndex];
        }

        CVXImage* image = resource.images[imageIndex];
        if (image)
        {
            IncludeFrameBounds(resource, image, animation.maxFrameIndex - TrailingFramesWithoutBounds,
                               static_cast<short>(offset.x), static_cast<short>(offset.y));
        }
    }
}

enum
{
    EntityNameCapacity = 64,
    EntityPathCapacity = 512,
    AnimationCapacity = 28,
    AnimationLayerCapacity = 32,
    DefaultAnimationFrameDuration = 100,
    PassFilePathCapacity = 256,
    OpenFileForReading = 1
};

template<unsigned int Count, class Visitor>
static void VisitOrderedXmlAttributes(XmlElement& element, const char* const (&names)[Count], Visitor visitor)
{
    unsigned int attributeIndex = 0;
    while (attributeIndex < element.attributeCount)
    {
        bool consumed = false;
        for (unsigned int nameIndex = 0; nameIndex < Count; ++nameIndex)
        {
            if (_stricmp(element.attributes[attributeIndex].name, names[nameIndex]) == 0)
            {
                visitor(nameIndex, element.attributes[attributeIndex].value);
                ++attributeIndex;
                if (attributeIndex >= element.attributeCount)
                {
                    return;
                }
                consumed = true;
            }
        }
        if (!consumed)
        {
            ++attributeIndex;
        }
    }
}

enum EntityAttribute
{
    EntityNameAttribute,
    EntityTypeAttribute,
    EntityVariationsAttribute,
    EntityPassFileAttribute
};

enum AnimationAttribute
{
    AnimationIndexAttribute,
    AnimationNameAttribute,
    AnimationStartStateAttribute,
    AnimationEndStateAttribute,
    AnimationFramesAttribute,
    AnimationDurationAttribute,
    AnimationDefaultDurationAttribute,
    AnimationActionTimeAttribute,
    AnimationStepAttribute
};

void ParseEntityXml(XmlElement& element)
{
    g_parsingEntityResource = reinterpret_cast<EntityResource*>(new MapResourceData);
    char passFilename[EntityPathCapacity] = {};
    const char* const attributeNames[] = { "name", "type", "variations", "pass_file" };
    VisitOrderedXmlAttributes(element, attributeNames, [&](unsigned int kind, const char* encoded)
    {
        switch (kind)
        {
        case EntityNameAttribute:
            strncpy(g_parsingEntityResource->name, UnescapeXmlText(encoded).c_str(), EntityNameCapacity - 1);
            g_parsingEntityResource->name[EntityNameCapacity - 1] = '\0';
            break;
        case EntityTypeAttribute:
            strncpy(g_parsingEntityResource->type, UnescapeXmlText(encoded).c_str(), EntityNameCapacity - 1);
            g_parsingEntityResource->type[EntityNameCapacity - 1] = '\0';
            break;
        case EntityVariationsAttribute:
            g_parsingEntityResource->variationCount = ParseDecimalTextInteger(
                reinterpret_cast<const unsigned char*>(UnescapeXmlText(encoded).c_str()));
            break;
        case EntityPassFileAttribute:
            strncpy(passFilename, UnescapeXmlText(encoded).c_str(), EntityPathCapacity - 1);
            passFilename[EntityPathCapacity - 1] = '\0';
            break;
        }
    });
    if (!passFilename[0])
    {
        return;
    }

    g_parsingEntityResource->passFile = new SpatialBitGrid;
    char path[PassFilePathCapacity];
    strcpy(path, g_entityResourceDirectory);
    strcat(path, passFilename);
    SpatialBitGrid* pass = g_parsingEntityResource->passFile;
    const char* error;
    CFile* stream = g_openFile(path, OpenFileForReading, &error);
    if (!error)
    {
        error = pass->Load(stream);
    }
    delete stream;
    if (error && g_parsingEntityResource->passFile)
    {
        delete g_parsingEntityResource->passFile;
        g_parsingEntityResource->passFile = nullptr;
    }
    strncpy(g_parsingEntityResource->passFilename, passFilename, EntityPathCapacity - 1);
}

const char* ParseAnimationXml(EntityResource& resource, XmlResultState& parser, XmlElement& element)
{
    char animationName[EntityNameCapacity] = {};
    int animationIndex = 0;
    int startState = 0;
    int endState = 0;
    int frames = 0;
    int duration = 0;
    int defaultDuration = DefaultAnimationFrameDuration;
    int actionTime = 0;
    int step = 1;
    if (!element.attributeCount)
    {
        return g_invalidCompressionArgumentError;
    }
    const char* const attributeNames[] =
    {
        "idx", "name", "startstate", "endstate", "frames",
        "duration", "default_duration", "action_time", "step"
    };
    VisitOrderedXmlAttributes(element, attributeNames, [&](unsigned int kind, const char* encoded)
    {
        switch (kind)
        {
        case AnimationIndexAttribute:
            animationIndex = ParseDecimalTextInteger(
                reinterpret_cast<const unsigned char*>(UnescapeXmlText(encoded).c_str()));
            break;
        case AnimationNameAttribute:
            strncpy(animationName, UnescapeXmlText(encoded).c_str(), EntityNameCapacity - 1);
            animationName[EntityNameCapacity - 1] = '\0';
            break;
        case AnimationStartStateAttribute:
            startState = ParseDecimalTextInteger(
                reinterpret_cast<const unsigned char*>(UnescapeXmlText(encoded).c_str()));
            break;
        case AnimationEndStateAttribute:
            endState = ParseDecimalTextInteger(
                reinterpret_cast<const unsigned char*>(UnescapeXmlText(encoded).c_str()));
            break;
        case AnimationFramesAttribute:
            frames = ParseDecimalTextInteger(
                reinterpret_cast<const unsigned char*>(UnescapeXmlText(encoded).c_str()));
            break;
        case AnimationDurationAttribute:
            duration = ParseDecimalTextInteger(
                reinterpret_cast<const unsigned char*>(UnescapeXmlText(encoded).c_str()));
            break;
        case AnimationDefaultDurationAttribute:
            defaultDuration = ParseDecimalTextInteger(
                reinterpret_cast<const unsigned char*>(UnescapeXmlText(encoded).c_str()));
            break;
        case AnimationActionTimeAttribute:
            actionTime = ParseDecimalTextInteger(
                reinterpret_cast<const unsigned char*>(UnescapeXmlText(encoded).c_str()));
            break;
        case AnimationStepAttribute:
            step = ParseDecimalTextInteger(
                reinterpret_cast<const unsigned char*>(UnescapeXmlText(encoded).c_str()));
            break;
        }
    });
    if (animationIndex == 0 || animationIndex > AnimationCapacity)
    {
        return g_invalidCompressionArgumentError;
    }
    resource.animationCount = stl::max(resource.animationCount, animationIndex);
    AnimationConfig* animation = new AnimationConfig;
    resource.animations[animationIndex - 1] = animation;
    strcpy(animation->name, animationName);
    animation->lastFrame = endState - 1;
    animation->firstFrame = startState - 1;
    animation->maxFrameIndex = stl::min(frames, int(AnimationFrameCapacity));
    animation->totalDuration = duration;
    animation->defaultFrameDuration = defaultDuration;
    animation->durationOverride = actionTime;
    animation->pathMovementTiming = step;
    g_animationConfig = animation;
    parser.SetResultAndDetach(reinterpret_cast<unsigned int>(DispatchAnimationConfigCommand));
    return nullptr;
}

constexpr int kEntityImageCapacity = 32;
constexpr int kEntityLayerCapacity = 32;
constexpr int kEntityPointCapacity = 64;
constexpr int kEntityPointKindCount = 16;
constexpr int kUnspecifiedPointKind = -1;
constexpr int kEntityNameCapacity = 64;
constexpr unsigned int kEntityFilenameCapacity = 512;
constexpr int kFullPercent = 100;

enum
{
    ImageDrawNormal = 0,
    ImageDrawIndexed = 1,
    ImageDrawPlayerColor = 2,
    ImageDrawShadow = 4,
    ImageDrawClouds = 5
};

enum
{
    ImageRemapNone = 0,
    ImageRemapPingPong = 1,
    ImageRemapReverse = 2
};

int ToInteger(const stl::string& text)
{
    return ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(text.c_str()));
}

// Walks the attributes of an element. An attribute is taken only if it has the expected name, so one pass over
// the expected names handles any run of attributes written in the usual order.
class ImagePointXmlAttributeCursor
{
public:
    explicit ImagePointXmlAttributeCursor(const XmlElement& element) : element(element), position(0), tookAny(false)
    {
    }

    bool AtEnd() const
    {
        return position >= element.attributeCount;
    }

    bool Take(const char* name)
    {
        if (AtEnd() || _stricmp(element.attributes[position].name, name) != 0)
        {
            return false;
        }
        ++position;
        tookAny = true;
        return true;
    }

    const char* TakenValue() const
    {
        return element.attributes[position - 1].value;
    }

    // Ends a pass: an attribute with none of the expected names is stepped over.
    void FinishPass()
    {
        if (!tookAny)
        {
            ++position;
        }
        tookAny = false;
    }

private:
    const XmlElement& element;
    unsigned int position;
    bool tookAny;
};

// Walks the attributes of an element. An attribute is taken only if it has the expected name, so one pass over
// the expected names handles any run of attributes written in the usual order.
class LayerXmlAttributeCursor
{
public:
    explicit LayerXmlAttributeCursor(const XmlElement& element) : element(element), position(0), tookAny(false)
    {
    }

    bool AtEnd() const
    {
        return position >= element.attributeCount;
    }

    bool Take(const char* name)
    {
        if (AtEnd() || _stricmp(element.attributes[position].name, name) != 0)
        {
            return false;
        }
        ++position;
        tookAny = true;
        return true;
    }

    const char* TakenValue() const
    {
        return element.attributes[position - 1].value;
    }

    // Ends a pass: an attribute with none of the expected names is stepped over.
    void FinishPass()
    {
        if (!tookAny)
        {
            ++position;
        }
        tookAny = false;
    }

private:
    const XmlElement& element;
    unsigned int position;
    bool tookAny;
};

constexpr int kEntityStateCapacity = 8;
constexpr int kStateNameCapacity = 64;
constexpr unsigned short kNoAnimation = 0xffff;

enum StateAttribute
{
    kStateNumber,
    kStateName,
    kStateImageNumber,
    kStateImageRow,
    kStateOffsetX,
    kStateOffsetY,
    kStateAnimationNumber,
    kStateAnimationFrame,
    kStateAttributeCount
};

// The attributes of a state element, in the order they are written.
const char* const kStateAttributeNames[kStateAttributeCount] = {
    "idx", "name", "image_idx", "image_row", "offsetx", "offsety", "anim_idx", "anim_frame"
};

// Walks the attributes of an element. An attribute is taken only if it has the expected name, so one pass over
// the expected names handles any run of attributes written in the usual order.
class StateXmlAttributeCursor
{
public:
    explicit StateXmlAttributeCursor(const XmlElement& element) : element(element), position(0), tookAny(false)
    {
    }

    bool AtEnd() const
    {
        return position >= element.attributeCount;
    }

    bool Take(const char* name)
    {
        if (AtEnd() || _stricmp(element.attributes[position].name, name) != 0)
        {
            return false;
        }
        ++position;
        tookAny = true;
        return true;
    }

    const char* TakenValue() const
    {
        return element.attributes[position - 1].value;
    }

    // Ends a pass: an attribute with none of the expected names is stepped over.
    void FinishPass()
    {
        if (!tookAny)
        {
            ++position;
        }
        tookAny = false;
    }

private:
    const XmlElement& element;
    unsigned int position;
    bool tookAny;
};

constexpr int kEntityImageCount = 32;
constexpr int kEntityPointCount = 64;
constexpr int kEntityLayerCount = 32;
constexpr int kEntityStateCount = 8;
constexpr int kEntityAnimationCount = 28;
constexpr int kEntityXmlOpenMode = 15;
constexpr int kGridOpenMode = 14;
constexpr unsigned int kGridSignature = 0x47524944;
constexpr unsigned int kGridHeaderSize = 16;
constexpr unsigned int kGridVersion = 1;
constexpr unsigned int kGridHeightQuantizationShift = 4;
constexpr unsigned int kGridByteCountShift = 7;
constexpr int EntityAnimationLayerCount = 32;
constexpr int MaximumAnimationCount = 28;

void DestroyEntityResource(EntityResource* resource)
{
    if (resource)
    {
        resource->GetMapResource()->ReleaseResources();
        delete resource;
    }
}

constexpr int InvalidAnimationIndex = -1;
}

const char* DispatchAnimationConfigCommand(void* context, XmlElement* command, int enabled)
{
    if (!g_animationConfig || !enabled)
        return nullptr;

    if (_stricmp(command->name, "replace") == 0)
        return g_animationConfig->ParseLayerReplacement(command);
    if (_stricmp(command->name, "frame") == 0)
        return g_animationConfig->ParseFrameDuration(command);
    return nullptr;
}

const char* AnimationConfig::ParseLayerReplacement(XmlElement* element)
{
    int layer = 0;
    int image = 0;
    Point32 offset(0, 0);
    for (AnimationXmlAttributeCursor cursor(*element); !cursor.AtEnd(); cursor.SkipUnknown())
    {
        cursor.ReadInteger("layer", layer);
        cursor.ReadInteger("image", image);
        cursor.ReadInteger("offsetx", offset.x);
        cursor.ReadInteger("offsety", offset.y);
    }

    if (layer == 0 || layer > EntityLayerCapacity || image == 0 || image > EntityImageCapacity)
    {
        return g_invalidCompressionArgumentError;
    }

    layerImageReplacements[layer - 1] = image - 1;
    layerOffsets[layer - 1] = offset;
    return nullptr;
}

const char* AnimationConfig::ParseFrameDuration(void* arguments)
{
    int duration = defaultFrameDuration;
    int index = 0;
    for (AnimationXmlAttributeCursor cursor(*static_cast<XmlElement*>(arguments)); !cursor.AtEnd(); cursor.SkipUnknown())
    {
        cursor.ReadInteger("idx", index);
        cursor.ReadInteger("duration", duration);
    }

    if (static_cast<XmlElement*>(arguments)->attributeCount && index && index <= maxFrameIndex)
    {
        frameDurations[index - 1] = duration;     // frame numbers start at one
        return nullptr;
    }

    return g_invalidCompressionArgumentError;
}

int EntityResource::GetPointsByKind(int kind, Point32* output, int capacity)
{
    int copied = 0;
    for (int index = 0; index < EntityPointLimit && copied < capacity; ++index)
    {
        if (points[index].kind == kind)
        {
            output[copied++] = points[index].position;
        }
    }
    return copied;
}

const char* LoadEntityResource(const char* path, EntityResource** output)
{
    const stl::string key(path);
    const auto found = g_entityResourcesByPath.find(key);
    if (found != g_entityResourcesByPath.end())
    {
        *output = found->second;
        return nullptr;
    }

    EntityResource* resource;
    const char* error = LoadEntityResourceFile(path, &resource);
    if (error)
        return error;

    *output = resource;
    g_entityResourcesByPath[key] = resource;
    g_entityResourcePaths[resource] = key;
    return nullptr;
}

const char* GetEntityResourcePath(EntityResource* resource)
{
    const auto found = g_entityResourcePaths.find(resource);
    if (found == g_entityResourcePaths.end())
        return nullptr;
    return found->second.c_str();
}

const char* LoadEntityResourceFile(const char* path, EntityResource** output)
{
    XmlParseContext parser(reinterpret_cast<void*>(ParseEntityResourceElement), g_memoryPointerPool, 0);

    strncpy(g_entityResourceDirectory, path, sizeof(g_entityResourceDirectory) - 1);
    g_entityResourceDirectory[GetDirectoryLength(g_entityResourceDirectory)] = '\0';

    const char* error = static_cast<const char*>(parser.ParseFile(path, EntityXmlBufferCapacity));
    *output = g_parsingEntityResource;
    g_parsingEntityResource = nullptr;
    if (error)
    {
        if (*output)
        {
            (*output)->GetMapResource()->ReleaseResources();
            delete *output;
            *output = nullptr;
        }
        return error;
    }

    EntityResource& resource = **output;
    resource.imageBounds = Rect32(0, 0, -1, -1);

    for (int index = 0; index < resource.animationCount; ++index)
    {
        if (AnimationConfig* animation = resource.animations[index])
        {
            animation->totalDuration = SumFrameDurations(*animation);
        }
    }
    for (int state = 0; state < resource.stateCount; ++state)
    {
        IncludeLayerBounds(resource);
    }
    for (int index = 0; index < resource.animationCount; ++index)
    {
        if (const AnimationConfig* animation = resource.animations[index])
        {
            IncludeAnimationBounds(resource, *animation);
        }
    }

    strcpy(resource.filename, path + GetDirectoryLength(path));
    return nullptr;
}

int ClearEntityResourceCache()
{
    DeleteTreeValuesInRange(g_entityResourcesByPath.begin(), g_entityResourcesByPath.end(), 0);
    g_entityResourcesByPath.clear();
    return 0;
}

const char* ParseEntityResourceElement(XmlResultState* parser, XmlElement* element, int opening)
{
    if (!opening)
    {
        return nullptr;
    }
    if (_stricmp(element->name, "entity") == 0)
    {
        ParseEntityXml(*element);
        return nullptr;
    }
    EntityResource* resource = g_parsingEntityResource;
    if (!resource)
    {
        return nullptr;
    }
    if (_stricmp(element->name, "image") == 0)
    {
        return resource->ParseImageElement(element, g_entityResourceDirectory);
    }
    if (_stricmp(element->name, "point") == 0)
    {
        return resource->ParsePointXml(element);
    }
    if (_stricmp(element->name, "layer") == 0)
    {
        return resource->ParseLayerXml(element);
    }
    if (_stricmp(element->name, "state") == 0)
    {
        return resource->ParseStateXml(element);
    }
    if (_stricmp(element->name, "anim") == 0)
    {
        return ParseAnimationXml(*resource, *parser, *element);
    }
    const char* const groupNames[] = { "selection", "images", "points", "layers", "states", "anims" };
    for (const char* groupName : groupNames)
    {
        if (_stricmp(element->name, groupName) == 0)
        {
            return nullptr;
        }
    }
    return nullptr;
}

const char* EntityResource::ParseImageElement(XmlElement* element, const char* pathPrefix)
{
    int imageNumber = 0;
    int rows = 1;
    int columns = 1;
    int drawMode = ImageDrawNormal;
    int remapMode = ImageRemapNone;
    char filename[kEntityFilenameCapacity];
    strcpy(filename, pathPrefix);
    unsigned int prefixLength = strlen(pathPrefix);

    for (ImagePointXmlAttributeCursor cursor(*element); !cursor.AtEnd(); cursor.FinishPass())
    {
        if (cursor.Take("idx"))
        {
            imageNumber = ToInteger(UnescapeXmlText(cursor.TakenValue()));
        }
        if (cursor.Take("file"))
        {
            strncpy(filename + prefixLength, UnescapeXmlText(cursor.TakenValue()).c_str(),
                kEntityFilenameCapacity - 1 - prefixLength);
            filename[kEntityFilenameCapacity - 1] = 0;
        }
        if (cursor.Take("drawmode"))
        {
            if (strcmp("shadow", UnescapeXmlText(cursor.TakenValue()).c_str()) == 0)
                drawMode = ImageDrawShadow;
            if (strcmp("index", UnescapeXmlText(cursor.TakenValue()).c_str()) == 0)
                drawMode = ImageDrawIndexed;
            if (strcmp("player_color", UnescapeXmlText(cursor.TakenValue()).c_str()) == 0)
                drawMode = ImageDrawPlayerColor;
            if (strcmp("clouds", UnescapeXmlText(cursor.TakenValue()).c_str()) == 0)
                drawMode = ImageDrawClouds;
        }
        if (cursor.Take("remaping"))
        {
            if (strcmp("pingpong", UnescapeXmlText(cursor.TakenValue()).c_str()) == 0)
                remapMode = ImageRemapPingPong;
            if (strcmp("reverse", UnescapeXmlText(cursor.TakenValue()).c_str()) == 0)
                remapMode = ImageRemapReverse;
        }
        if (cursor.Take("rows"))
        {
            rows = ToInteger(UnescapeXmlText(cursor.TakenValue()));
        }
        if (cursor.Take("columns"))
        {
            columns = ToInteger(UnescapeXmlText(cursor.TakenValue()));
        }
    }

    if (!filename[0] || imageNumber == 0 || imageNumber > kEntityImageCapacity || images[imageNumber - 1])
    {
        return g_invalidCompressionArgumentError;
    }
    if (highestImageIndex <= imageNumber)
    {
        highestImageIndex = imageNumber;
    }

    // Numbers in the file start at one.
    int index = imageNumber - 1;
    const char* error;
    if (remapMode == ImageRemapPingPong || remapMode == ImageRemapReverse)
    {
        CVXImage* image;
        if (remapMode == ImageRemapPingPong)
            image = new CVXPingPongImage;
        else
            image = new CVXReverseImage;
        images[index] = image;
        error = image->LoadFromFile(filename, columns, rows, drawMode);
    }
    else
    {
        error = LoadImage(filename, columns, rows, drawMode, &images[index]);
    }
    if (error && images[index])
    {
        delete images[index];
        images[index] = nullptr;
    }

    EntityImageInfo& info = imageInfo[index];
    strcpy(info.filename, filename + prefixLength);
    info.rows = rows;
    info.columns = columns;
    info.drawMode = drawMode;
    info.remapMode = remapMode;
    return nullptr;
}

const char* EntityResource::ParsePointXml(XmlElement* element)
{
    int pointNumber = 0;
    int kind = kUnspecifiedPointKind;
    Point32 position(0, 0);

    for (ImagePointXmlAttributeCursor cursor(*element); !cursor.AtEnd(); cursor.FinishPass())
    {
        if (cursor.Take("idx"))
        {
            pointNumber = ToInteger(UnescapeXmlText(cursor.TakenValue()));
        }
        if (cursor.Take("type"))
        {
            kind = ToInteger(UnescapeXmlText(cursor.TakenValue()));
        }
        if (cursor.Take(kCoordinateXText))
        {
            position.x = ToInteger(UnescapeXmlText(cursor.TakenValue()));
        }
        if (cursor.Take(kCoordinateYText))
        {
            position.y = ToInteger(UnescapeXmlText(cursor.TakenValue()));
        }
    }

    if (pointNumber == 0 || pointNumber > kEntityPointCapacity || kind == 0)
    {
        return g_invalidCompressionArgumentError;
    }
    if (pointCount < pointNumber)
    {
        pointCount = pointNumber;
    }
    if (kind < 0 || kind >= kEntityPointKindCount)
    {
        kind = 0;
    }

    // Numbers in the file start at one.
    EntityPoint& point = points[pointNumber - 1];
    point.position = position;
    point.kind = kind;
    pointTypeMask |= 1u << kind;
    return nullptr;
}

const char* EntityResource::ParseLayerXml(XmlElement* element)
{
    char layerName[kEntityNameCapacity] = {kEmptyTextLiteral[0]};
    int layerNumber = 0;
    int imageNumber = 0;
    int percent = kFullPercent;
    int hitPriority = 0;
    int offsetX = 0;
    int offsetY = 0;
    int sortOffsetX = 0;
    int sortOffsetY = 0;
    int xray = 0;

    if (element->attributeCount == 0)
    {
        return g_invalidCompressionArgumentError;
    }
    for (LayerXmlAttributeCursor cursor(*element); !cursor.AtEnd(); cursor.FinishPass())
    {
        if (cursor.Take("idx"))
        {
            layerNumber = ToInteger(UnescapeXmlText(cursor.TakenValue()));
        }
        if (cursor.Take("name"))
        {
            strncpy(layerName, UnescapeXmlText(cursor.TakenValue()).c_str(), kEntityNameCapacity - 1);
            layerName[kEntityNameCapacity - 1] = '\0';
        }
        if (cursor.Take("image"))
        {
            imageNumber = ToInteger(UnescapeXmlText(cursor.TakenValue()));
        }
        if (cursor.Take("percent"))
        {
            percent = ToInteger(UnescapeXmlText(cursor.TakenValue()));
        }
        if (cursor.Take(kLayerZAttributeName))
        {
            hitPriority = ToInteger(UnescapeXmlText(cursor.TakenValue()));
        }
        if (cursor.Take("offsetx"))
        {
            offsetX = ToInteger(UnescapeXmlText(cursor.TakenValue()));
        }
        if (cursor.Take("offsety"))
        {
            offsetY = ToInteger(UnescapeXmlText(cursor.TakenValue()));
        }
        if (cursor.Take("sortoffsetx"))
        {
            sortOffsetX = ToInteger(UnescapeXmlText(cursor.TakenValue()));
        }
        if (cursor.Take("sortoffsety"))
        {
            sortOffsetY = ToInteger(UnescapeXmlText(cursor.TakenValue()));
        }
        if (cursor.Take("xray"))
        {
            xray = ToInteger(UnescapeXmlText(cursor.TakenValue()));
        }
    }

    if (layerNumber == 0 || layerNumber > kEntityLayerCapacity)
    {
        return g_invalidCompressionArgumentError;
    }
    if (layerCount < layerNumber)
    {
        layerCount = layerNumber;
    }

    // Numbers in the file start at one.
    EntityLayer& layer = layers[layerNumber - 1];
    strcpy(layer.name, layerName);
    layer.imageIndex = imageNumber - 1;
    layer.hitPriority = hitPriority;
    layer.offsetX = offsetX;
    layer.offsetY = offsetY;
    layer.sortOffsetX = sortOffsetX;
    layer.sortOffsetY = sortOffsetY;
    layer.percent = static_cast<unsigned char>(percent);
    layer.xray = static_cast<unsigned char>(xray);
    return nullptr;
}

const char* EntityResource::ParseStateXml(void* parameters)
{
    const XmlElement& element = *static_cast<XmlElement*>(parameters);
    int stateNumber = 0;
    int imageNumber = 0;
    int imageRow = 0;
    int offsetX = 0;
    int offsetY = 0;
    int animationNumber = 0;
    int animationFrame = 0;
    char stateName[kStateNameCapacity] = { kEmptyTextLiteral[0] };

    if (element.attributeCount == 0)
    {
        return g_invalidCompressionArgumentError;
    }

    for (StateXmlAttributeCursor cursor(element); !cursor.AtEnd(); cursor.FinishPass())
    {
        for (int attribute = 0; attribute < kStateAttributeCount; ++attribute)
        {
            if (!cursor.Take(kStateAttributeNames[attribute]))
            {
                continue;
            }
            switch (attribute)
            {
            case kStateNumber:
                stateNumber = ToInteger(UnescapeXmlText(cursor.TakenValue()));
                break;
            case kStateOffsetX:
                offsetX = ToInteger(UnescapeXmlText(cursor.TakenValue()));
                break;
            case kStateOffsetY:
                offsetY = ToInteger(UnescapeXmlText(cursor.TakenValue()));
                break;
            case kStateImageNumber:
                imageNumber = ToInteger(UnescapeXmlText(cursor.TakenValue()));
                break;
            case kStateName:
                strncpy(stateName, UnescapeXmlText(cursor.TakenValue()).c_str(), kStateNameCapacity - 1);
                stateName[kStateNameCapacity - 1] = '\0';
                break;
            case kStateImageRow:
                imageRow = ToInteger(UnescapeXmlText(cursor.TakenValue()));
                break;
            case kStateAnimationNumber:
                animationNumber = ToInteger(UnescapeXmlText(cursor.TakenValue()));
                break;
            case kStateAnimationFrame:
                animationFrame = ToInteger(UnescapeXmlText(cursor.TakenValue()));
                break;
            }
        }
    }

    if (stateNumber == 0 || stateNumber > kEntityStateCapacity)
    {
        return g_invalidCompressionArgumentError;
    }
    if (stateCount <= stateNumber)
    {
        stateCount = stateNumber;
    }

    // Numbers in the file start at one.
    EntityState& state = states[stateNumber - 1];
    strcpy(state.name, stateName);
    state.imageIndex = imageNumber - 1;
    state.imageRow = imageRow - 1;
    state.offsetX = offsetX;
    state.offsetY = offsetY;
    state.animationIndex = animationNumber == 0 ? kNoAnimation : static_cast<unsigned short>(animationNumber - 1);
    state.animationFrame = animationFrame == 0 ? 0 : static_cast<unsigned short>(animationFrame - 1);
    return nullptr;
}

const char* EntityResource::SaveToFile(const char* filename)
{
    const char* error;
    CFile* output = g_openFile(filename, kEntityXmlOpenMode, &error);
    if (output)
    {
        if (!error)
        {
            error = WriteXml(output);
        }
        delete output;
    }

    if (!passFilename[0] || !passFile)
    {
        return error;
    }

    SpatialBitGrid* grid = passFile;
    char path[256];
    strcpy(path, g_entityResourceDirectory);
    strcat(path, passFilename);
    const char* gridError;
    output = g_openFile(path, kGridOpenMode, &gridError);
    if (!gridError)
    {
        GridFileHeader header;
        header.signature = kGridSignature;
        header.size = kGridHeaderSize;
        header.version = kGridVersion;
        header.width = grid->width;
        header.height = grid->height;
        if (header.height == 0 && header.width != 0)
        {
            header.height = header.width;
        }
        if (!output->Write(&header, sizeof(header), nullptr))
        {
            output->Write(grid->words,
                ((grid->height >> kGridHeightQuantizationShift) * grid->width) >> kGridByteCountShift, nullptr);
        }
    }
    delete output;
    return error;
}

const char* EntityResource::WriteXml(CFile* output)
{
    if (!output)
    {
        return nullptr;
    }

    WriteFormattedText(output, "<?xml version=\"1.0\"?>\n");
    WriteFormattedText(output, "<?xml-stylesheet type=\"text/xsl\" href=\"../entity.xsl\"?>\n\n");
    WriteFormattedText(output, "<entity");
    WriteFormattedText(output, " %s=\"%s\"", "name", name);
    WriteFormattedText(output, " %s=\"%s\"", "type", type);
    WriteFormattedText(output, " %s=\"%d\"", "variations", variationCount);
    WriteFormattedText(output, " %s=\"%s\"", "pass_file", passFilename);
    WriteFormattedText(output, ">\n");

    WriteFormattedText(output, "<images>\n");
    for (int index = 0; index < kEntityImageCount; ++index)
    {
        if (imageInfo[index].filename[0])
        {
            WriteImageXml(output, index);
        }
    }
    WriteFormattedText(output, "</images>\n");

    WriteFormattedText(output, "<points>\n");
    for (int index = 0; index < kEntityPointCount; ++index)
    {
        const EntityPoint& point = points[index];
        if (!point.kind)
        {
            continue;
        }
        WriteFormattedText(output, "<point");
        WriteFormattedText(output, " %s=\"%d\"", "idx", index + 1);
        WriteFormattedText(output, " %s=\"%d\"", "type", point.kind);
        WriteFormattedText(output, " %s=\"%d\"", kCoordinateXText, point.position.x);
        WriteFormattedText(output, " %s=\"%d\"", kCoordinateYText, point.position.y);
        WriteFormattedText(output, "/>\n");
    }
    WriteFormattedText(output, "</points>\n");

    WriteFormattedText(output, "<layers>\n");
    for (int index = 0; index < kEntityLayerCount; ++index)
    {
        if (layers[index].name[0])
        {
            WriteLayerXml(output, index);
        }
    }
    WriteFormattedText(output, "</layers>\n");

    WriteFormattedText(output, "<states>\n");
    for (int index = 0; index < kEntityStateCount; ++index)
    {
        if (states[index].name[0])
        {
            WriteStateXml(output, index);
        }
    }
    WriteFormattedText(output, "</states>\n");

    WriteFormattedText(output, "<anims>\n");
    for (int index = 0; index < kEntityAnimationCount; ++index)
    {
        if (animations[index] && animations[index]->name[0])
        {
            WriteAnimationXml(output, index);
        }
    }
    WriteFormattedText(output, "</anims>\n");
    WriteFormattedText(output, "</entity>\n");
    return nullptr;
}

int EntityResource::WriteImageXml(CFile* output, int imageIndex)
{
    WriteFormattedText(output, "<image");
    WriteFormattedText(output, " %s=\"%d\"", "idx", imageIndex + 1);

    const EntityImageInfo& image = imageInfo[imageIndex];
    WriteFormattedText(output, " %s=\"%s\"", "file", image.filename);

    WriteFormattedText(output, " %s=\"%s\"", "drawmode", GetImageDrawModeText(image.drawMode));
    WriteFormattedText(output, " %s=\"%s\"", "remaping", GetImageRemapModeText(image.remapMode));
    WriteFormattedText(output, " %s=\"%d\"", "rows", image.rows);
    WriteFormattedText(output, " %s=\"%d\"", "columns", image.columns);
    WriteFormattedText(output, "/>\n");
    return 0;
}

int EntityResource::WriteLayerXml(CFile* output, int layerIndex)
{
    WriteFormattedText(output, "<layer");
    WriteFormattedText(output, " %s=\"%d\"", "idx", layerIndex + 1);

    const EntityLayer& layer = layers[layerIndex];
    WriteFormattedText(output, " %s=\"%s\"", "name", layer.name);
    WriteFormattedText(output, " %s=\"%d\"", "image", layer.imageIndex + 1);
    WriteFormattedText(output, " %s=\"%d\"", kLayerZAttributeName, layer.hitPriority);
    WriteFormattedText(output, " %s=\"%d\"", "offsetx", layer.offsetX);
    WriteFormattedText(output, " %s=\"%d\"", "offsety", layer.offsetY);
    WriteFormattedText(output, " %s=\"%d\"", "sortoffsetx", layer.sortOffsetX);
    WriteFormattedText(output, " %s=\"%d\"", "sortoffsety", layer.sortOffsetY);
    WriteFormattedText(output, " %s=\"%d\"", "xray", static_cast<int>(layer.xray));
    WriteFormattedText(output, "/>\n");
    return 0;
}

int EntityResource::WriteStateXml(CFile* output, int stateIndex)
{
    WriteFormattedText(output, "<state");
    WriteFormattedText(output, " %s=\"%d\"", "idx", stateIndex + 1);
    const EntityState& state = states[stateIndex];
    WriteFormattedText(output, " %s=\"%s\"", "name", state.name);
    WriteFormattedText(output, " %s=\"%d\"", "image_idx", state.imageIndex + 1);
    WriteFormattedText(output, " %s=\"%d\"", "image_row", state.imageRow + 1);
    WriteFormattedText(output, " %s=\"%d\"", "offsetx", state.offsetX);
    WriteFormattedText(output, " %s=\"%d\"", "offsety", state.offsetY);
    WriteFormattedText(output, " %s=\"%d\"", "anim_idx", state.animationIndex + 1);
    WriteFormattedText(output, " %s=\"%d\"", "anim_frame", state.animationFrame + 1);
    WriteFormattedText(output, "/>\n");
    return 0;
}

int EntityResource::WriteAnimationXml(CFile* output, int animationIndex)
{
    if (!output)
    {
        return 0;
    }

    WriteFormattedText(output, "<anim");
    WriteFormattedText(output, " %s=\"%d\"", "idx", animationIndex + 1);
    WriteFormattedText(output, " %s=\"%s\"", "name", animations[animationIndex]->name);
    WriteFormattedText(output, " %s=\"%d\"", "startstate", animations[animationIndex]->firstFrame + 1);
    WriteFormattedText(output, " %s=\"%d\"", "endstate", animations[animationIndex]->lastFrame + 1);
    WriteFormattedText(output, " %s=\"%d\"", "frames", animations[animationIndex]->maxFrameIndex);
    WriteFormattedText(output, " %s=\"%d\"", "duration", animations[animationIndex]->totalDuration);
    WriteFormattedText(output, " %s=\"%d\"", "default_duration", animations[animationIndex]->defaultFrameDuration);
    WriteFormattedText(output, " %s=\"%d\"", "action_time", animations[animationIndex]->durationOverride);
    WriteFormattedText(output, " %s=\"%d\"", "step", animations[animationIndex]->pathMovementTiming);
    WriteFormattedText(output, ">\n");

    for (int layer = 0; layer < EntityAnimationLayerCount; ++layer)
    {
        const AnimationConfig& animation = *animations[animationIndex];
        if (animation.layerImageReplacements[layer] != -1)
        {
            WriteFormattedText(output,
                "<replace layer=\"%d\" image=\"%d\" offsetx=\"%d\" offsety=\"%d\"/>\n",
                layer + 1, animation.layerImageReplacements[layer] + 1,
                animation.layerOffsets[layer].x, animation.layerOffsets[layer].y);
        }
    }

    for (int frame = 0; frame < animations[animationIndex]->maxFrameIndex; ++frame)
    {
        WriteFormattedText(output, "<frame idx=\"%d\" duration=\"%d\"/>\n",
            frame + 1, animations[animationIndex]->frameDurations[frame]);
    }

    WriteFormattedText(output, "</anim>\n");
    return 0;
}

void EraseStringTableEntry(const char* text)
{
    const stl::string key(text);
    const auto entry = g_entityResourcesByPath.find(key);
    if (entry != g_entityResourcesByPath.end())
    {
        g_entityResourcesByPath.erase(entry);
    }
}

unsigned char DeleteTreeValuesInRange(
    stl::map<stl::string, EntityResource*>::iterator first,
    stl::map<stl::string, EntityResource*>::iterator last,
    unsigned char result)
{
    for (; first != last; ++first)
    {
        DestroyEntityResource(first->second);
    }
    return result;
}

int FindAnimationEntryMatchingIntegerPair(EntityResource* resource, int firstFrame, int lastFrame)
{
    for (int index = 0; index < MaximumAnimationCount; ++index)
    {
        const AnimationConfig* animation = resource->animations[index];
        if (animation && animation->firstFrame == firstFrame && animation->lastFrame == lastFrame)
        {
            return index;
        }
    }
    return InvalidAnimationIndex;
}

int ChooseAnimationIndexFromPopulatedRun(void* state, int startIndex)
{
    const EntityResource* resource = static_cast<const EntityResource*>(state);
    int upperBound = 0;
    if (resource->animations[startIndex + 1])
    {
        upperBound = 1;
        if (resource->animations[startIndex + 2])
        {
            upperBound = resource->animations[startIndex + 3] ? 3 : 2;
        }
    }
    return g_game->randomGenerators[0].NextInt(0, upperBound) + startIndex;
}
