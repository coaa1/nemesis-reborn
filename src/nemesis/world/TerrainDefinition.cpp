#include "world/TerrainDefinition.h"

#include "base/HandlePool.h"
#include "base/Logger.h"
#include "base/Memory.h"
#include "base/Strings.h"
#include "base/TextParsing.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "graphics/Bitmap.h"
#include "graphics/BlockIndexedTexture.h"
#include "resource/File.h"
#include "resource/XmlParser.h"
#include "ui/GameControlLoader.h"
#include "world/EntityResource.h"
#include "world/MapFileCodec.h"

#include "stl/algorithm.h"
#include "stl/string.h"

namespace
{
const unsigned int kTerrainBlockSignature = 0x7671626d;
const unsigned int kTerrainPayloadPadding = 16;
const int kBitmapTerrainImage = 0;
const int kDefaultTerrainTransition = 2;
const int kNoTransitionTerrain = -1;
const int kUnspecifiedSeason = 0;
const unsigned int kSeasonTokenLength = 8;
const unsigned int kSeasonPrefixLength = 3;

struct TerrainBlockFileHeader
{
    unsigned int signature;
    unsigned int encodingKind;
    unsigned int indexSizeFactor;
    unsigned int payloadSizeFactor;
    unsigned int unusedHeaderWord;
    unsigned int indexColumnCount;
    unsigned int indexRowCount;
    unsigned int imageWidth;
    unsigned int imageHeight;
    unsigned int payloadColumnCount;
    unsigned int payloadRowCount;
};

Logger* GetTerrainLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

const char* FindSeasonToken(const char* begin, const char* end)
{
    for (const char* candidate = stl::find(begin, end, '%'); candidate != end;
         candidate = stl::find(candidate + 1, end, '%'))
    {
        if (_strnicmp(candidate, "%season%", kSeasonTokenLength) == 0)
        {
            return candidate;
        }
    }
    return end;
}

enum TerrainImageFormat
{
    kBitmapImage = 0,
    kVqImage = 1
};

bool IsAttribute(const XmlElement& tag, unsigned int index, const char* name)
{
    return index < tag.attributeCount && _stricmp(tag.attributes[index].name, name) == 0;
}

__forceinline int ParseInteger(const char* escapedText)
{
    return ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(UnescapeXmlText(escapedText).c_str()));
}

constexpr unsigned int TerrainXmlBufferCapacity = 2048;
}

const char* LoadTerrainBlockResourceFile(const char* filename, TerrainBlockResource** output)
{
    const char* error = filename;
    CFile* file = g_openFile(filename, 1, &error);
    if (!error)
    {
        ReadTerrainBlockResource(file, output);
    }
    delete file;
    return error;
}

const char* ReadTerrainBlockResource(CFile* stream, TerrainBlockResource** output)
{
    TerrainBlockFileHeader header;
    const char* error = stream->Read(&header, sizeof(header), nullptr);
    if (error)
    {
        return error;
    }
    if (header.signature != kTerrainBlockSignature || header.encodingKind > 1)
    {
        return g_iniInvalidIntegerError;
    }

    *output = new TerrainBlockResource;
    TerrainBlockResource& resource = **output;
    resource.indexSizeFactor = header.indexSizeFactor;
    resource.imageHeight = header.imageHeight;
    resource.payloadRowCount = header.payloadRowCount;
    resource.imageWidth = header.imageWidth;
    resource.payloadColumnCount = header.payloadColumnCount;
    resource.indexColumnCount = header.indexColumnCount;
    resource.indexRowCount = header.indexRowCount;
    resource.payloadSizeFactor = header.payloadSizeFactor;
    resource.encodingKind = header.encodingKind;

    unsigned int indexCount = resource.indexRowCount * resource.indexColumnCount * resource.indexSizeFactor;
    resource.blockIndices = new unsigned short[indexCount];
    error = stream->Read(resource.blockIndices, indexCount * sizeof(unsigned short), nullptr);
    if (error)
    {
        return error;
    }

    unsigned int payloadSize = resource.payloadSizeFactor * resource.payloadRowCount * resource.payloadColumnCount;
    resource.payloadBytes = new unsigned char[payloadSize + kTerrainPayloadPadding];
    memset(resource.payloadBytes + payloadSize, 0, kTerrainPayloadPadding);
    return stream->Read(resource.payloadBytes, payloadSize, nullptr);
}

TerrainDefinition::TerrainDefinition()
{
    frameCount = 1;
    passable = 1;
    animationFrame = 0;
    minimapColor = 0;
    dark = 0;
    passableWater = 0;
    animateTransition = 0;
    imageFormat = 0;
    bitmap = nullptr;
    vqImage = nullptr;
    transition = kDefaultTerrainTransition;
    transitionTerrain = kNoTransitionTerrain;
}

TerrainDefinition::~TerrainDefinition()
{
    if (imageFormat == kBitmapTerrainImage)
    {
        if (bitmap)
        {
            UnlockMemory(bitmap->pixelsHandle);
            delete bitmap;
        }
    }
    else
    {
        delete vqImage;
    }
}

const char* TerrainDefinition::LoadFromXml(unsigned int context, XmlElement* node, unsigned int layerIndex)
{
    const XmlElement& tag = *node;
    stl::string image;
    frameCount = 1;
    dark = 0;
    int type = 0;
    unsigned int index = 0;
    while (index < tag.attributeCount)
    {
        const unsigned int firstUnread = index;
        if (IsAttribute(tag, index, kLayerZAttributeName))
            ParseInteger(tag.attributes[index++].value);
        if (IsAttribute(tag, index, "image"))
            image = UnescapeXmlText(tag.attributes[index++].value).c_str();
        if (IsAttribute(tag, index, "display"))
            display = UnescapeXmlText(tag.attributes[index++].value).c_str();
        if (IsAttribute(tag, index, "minimap"))
            minimap = UnescapeXmlText(tag.attributes[index++].value).c_str();
        if (IsAttribute(tag, index, "passable"))
            passable = ParseInteger(tag.attributes[index++].value);
        if (IsAttribute(tag, index, "passable_water"))
            passableWater = ParseInteger(tag.attributes[index++].value);
        if (IsAttribute(tag, index, "dark"))
            dark = ParseInteger(tag.attributes[index++].value);
        if (IsAttribute(tag, index, "frames"))
            frameCount = ParseInteger(tag.attributes[index++].value);
        if (IsAttribute(tag, index, "transition"))
            transition = ParseInteger(tag.attributes[index++].value);
        if (IsAttribute(tag, index, "transition_terrain"))
            transitionTerrain = ParseInteger(tag.attributes[index++].value);
        if (IsAttribute(tag, index, "animate_transition"))
            animateTransition = ParseInteger(tag.attributes[index++].value);
        if (IsAttribute(tag, index, "type"))
            type = ParseInteger(tag.attributes[index++].value);
        if (index == firstUnread)
            ++index;
    }
    terrainType = type;

    if (const char* extension = FindLastStringCharacter(image.c_str(), '.'))
    {
        if (_stricmp(extension + 1, "vq") == 0)
            imageFormat = kVqImage;
        else if (_stricmp(extension + 1, "bmp") == 0)
            imageFormat = kBitmapImage;
    }

    char* path = g_game->GetTranslatedSeasonName(image.begin());
    const char* error;
    if (imageFormat == kBitmapImage)
    {
        bitmap = LoadRgb555Bitmap(path, &error);
        minimapColor = static_cast<unsigned short>(CalculateBitmapAverageColor(bitmap));
        frameHeight = static_cast<int>(bitmap->height) / frameCount;
        LockMemory(bitmap->pixelsHandle);
    }
    else if (imageFormat == kVqImage)
    {
        error = LoadTerrainBlockResourceFile(path, &vqImage);
        minimapColor = static_cast<unsigned short>(CalculateBlockIndexedTextureAverageColor(vqImage));
        frameHeight = vqImage->pixelHeight / frameCount;
    }
    if (path)
        GetMemoryPool()->Free(path);

    animationFrame = 0;
    name = image;
    return error;
}

const char* ParseTerrainLayer(unsigned int context, XmlElement* node, int enabled)
{
    if (!enabled || _stricmp(node->name, "layer") != 0)
    {
        return 0;
    }
    unsigned int layerIndex = g_game->terrainLayerCount;
    const char* error = g_game->terrainLayers[layerIndex].LoadFromXml(context, node, layerIndex);
    ++g_game->terrainLayerCount;
    return error;
}

void* __stdcall LoadTerrainLayers(const char* filename)
{
    g_game->terrainLayerCount = 0;
    XmlParseContext context(reinterpret_cast<void*>(ParseTerrainLayer), g_memoryPointerPool, 0);
    void* error = context.ParseFile(filename, TerrainXmlBufferCapacity);
    if (error && GetTerrainLogger()->reportInvalidThread)
    {
        LogFormatted(GetTerrainLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetTerrainLogger(), "Error loading terrain layers\n");
    }
    return error;
}

TerrainDefinition::TerrainDefinition(const TerrainDefinition& source)
    : imageFormat(source.imageFormat),
      bitmap(source.bitmap),
      vqImage(source.vqImage),
      animationFrame(source.animationFrame),
      frameCount(source.frameCount),
      frameHeight(source.frameHeight),
      terrainType(source.terrainType),
      transition(source.transition),
      transitionTerrain(source.transitionTerrain),
      animateTransition(source.animateTransition),
      minimapColor(source.minimapColor),
      passable(source.passable),
      passableWater(source.passableWater),
      dark(source.dark),
      name(source.name),
      display(source.display),
      minimap(source.minimap)
{
}

TerrainDefinition* TerrainDefinition::Assign(TerrainDefinition* source)
{
    imageFormat = source->imageFormat;
    bitmap = source->bitmap;
    vqImage = source->vqImage;
    animationFrame = source->animationFrame;
    frameCount = source->frameCount;
    frameHeight = source->frameHeight;
    terrainType = source->terrainType;
    transition = source->transition;
    transitionTerrain = source->transitionTerrain;
    animateTransition = source->animateTransition;
    minimapColor = source->minimapColor;
    passable = source->passable;
    passableWater = source->passableWater;
    dark = source->dark;
    name = source->name;
    display = source->display;
    minimap = source->minimap;
    return this;
}

char* TranslateSeason(const char* text, int season)
{
    if (!text)
    {
        return nullptr;
    }
    if (season == kUnspecifiedSeason)
    {
        if (GetTerrainLogger()->reportInvalidThread)
        {
            LogFormatted(GetTerrainLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetTerrainLogger(), "Invalid Season Used in TranslateSeason");
        }
        return nullptr;
    }

    const char* replacement = g_seasonNames[season];
    const unsigned int textLength = strlen(text);
    const char* textEnd = text + textLength;
    unsigned int matchCount = 0;
    for (const char* match = FindSeasonToken(text, textEnd); match != textEnd;
         match = FindSeasonToken(match + kSeasonTokenLength, textEnd))
    {
        ++matchCount;
    }

    const unsigned int replacementLength = strlen(replacement);
    const unsigned int outputLength = textLength + (replacementLength - kSeasonTokenLength) * matchCount;
    char* translated = static_cast<char*>(GetMemoryPool()->Allocate(outputLength + 1));
    translated[outputLength] = '\0';

    char* destination = translated;
    const char* remaining = text;
    for (const char* match = FindSeasonToken(text, textEnd); match != textEnd;
         match = FindSeasonToken(remaining, textEnd))
    {
        destination = stl::copy(remaining, match, destination);
        destination = stl::copy(replacement, replacement + replacementLength, destination);
        remaining = match + kSeasonTokenLength;
    }
    stl::copy(remaining, textEnd, destination);
    return translated;
}

const char* GetSeasonName(int season)
{
    return g_seasonNames[season];
}

int ParseSeason(const char* text)
{
    if (_strnicmp(text, kSeasonNamesFirstEntry, kSeasonPrefixLength) == 0)
    {
        return 1;
    }
    if (_strnicmp(text, kSeasonNamesSecondEntry, kSeasonPrefixLength) == 0)
    {
        return 2;
    }
    return _strnicmp(text, kSeasonNamesThirdEntry, kSeasonPrefixLength) == 0 ? 3 : kUnspecifiedSeason;
}
