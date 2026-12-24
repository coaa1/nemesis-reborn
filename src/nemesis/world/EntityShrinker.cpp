#include "world/EntityShrinker.h"

#include "base/Geometry.h"
#include "base/HandlePool.h"
#include "base/Strings.h"
#include "editor/ConversationEditor.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "graphics/VXImage.h"
#include "platform/DirectoryEnumerator.h"
#include "ui/BasicGame.h"
#include "ui/ZoomMapView.h"
#include "world/EntityResource.h"

#include "stl/algorithm.h"
#include "stl/list.h"
#include "stl/string.h"

namespace
{
const int ImageSlotCount = 32;
const int ColorTableSize = 32;
const int ChannelMaximum = 255;
const unsigned int Rgb555ChannelMask = 31;
const int InitialShrinkScale = 8;
const unsigned int InitialDrawArgumentType = 0;
const unsigned int InitialDrawArgumentValue = 14;
const int BitmapOrientation = 1;
const int RenderSize = 1536;
const int ZoomLevelCount = 3;
const short Rgb555Format = 3;
const short ArgbFormat = 5;
const unsigned int ColorBackground = 0x7c1f;
const unsigned int CoverageBackground = 0x7fe0;
const unsigned int OpaqueAlpha = 0xff000000u;
const int FilteredImageKind = 4;
const unsigned short NoAnimation = 0xffff;

void ProcessDirectoryTree(const char* rootDirectory, EntityShrinkContext& context)
{
    stl::list<stl::string> pendingDirectories;
    pendingDirectories.push_back(rootDirectory);

    while (!pendingDirectories.empty())
    {
        const stl::string directory = pendingDirectories.front();
        pendingDirectories.pop_front();

        DialogFileSearch search;
        const char* error = g_findFirst(&search, directory.c_str());
        while (!error)
        {
            if (search.attributes & FILE_ATTRIBUTE_DIRECTORY)
            {
                pendingDirectories.push_back(directory + search.filename + "/");
            }
            else
            {
                context.ProcessEntityFile(directory + search.filename);
            }
            error = g_findNext(&search);
        }
    }
}

enum EntityFileLengthFlags
{
    EntityFileSuffixLengthInitialized = 1,
    EntityFileComparisonLengthInitialized = 2
};

enum
{
    EntityCanvasSize = 1536,
    EntityCanvasCenter = EntityCanvasSize / 2,
    FinestZoomScale = 8,
    ReducedBitmapFormat = 5,
    TopDownOrientation = 1
};

const unsigned int CoverageOnlyPixel = 0x80000000u;
const unsigned int MinimumColorAlpha = 0x10000000u;

struct ContentBounds
{
    int left;
    int top;
    int right;
    int bottom;

    bool IsEmpty() const
    {
        return left > right;
    }
};

void ClearCanvas(CMemoryDC& canvas, unsigned int color)
{
    Rect16 bounds;
    bounds.left = canvas.boundsLeft;
    bounds.top = canvas.boundsTop;
    bounds.right = canvas.boundsRight;
    bounds.bottom = canvas.boundsBottom;
    canvas.CMemoryDC::FillRect(&bounds, color);
}

void CenterOrigin(CMemoryDC& canvas)
{
    canvas.originX = EntityCanvasCenter;
    canvas.originY = EntityCanvasCenter;
}

ContentBounds ComposeArgbBitmap(EntityShrinker& shrinker)
{
    ContentBounds bounds = { EntityCanvasSize, EntityCanvasSize, 0, 0 };
    for (int y = 0; y < EntityCanvasSize; ++y)
    {
        const unsigned short* color =
            static_cast<unsigned short*>(shrinker.colorBitmap->GetPixelAddress(0, y));
        const unsigned short* coverage =
            static_cast<unsigned short*>(shrinker.coverageBitmap->GetPixelAddress(0, y));
        const unsigned short* silhouette =
            static_cast<unsigned short*>(shrinker.silhouetteBitmap->GetPixelAddress(0, y));
        unsigned int* destination = static_cast<unsigned int*>(shrinker.argbBitmap->GetPixelAddress(0, y));
        bool occupied = false;
        for (int x = 0; x < EntityCanvasSize; ++x)
        {
            unsigned int pixel;
            if (color[x] == ColorBackground && coverage[x] == CoverageBackground)
            {
                pixel = 0;
            }
            else if (silhouette[x] == CoverageBackground && coverage[x] != CoverageBackground)
            {
                pixel = CoverageOnlyPixel;
            }
            else
            {
                pixel = shrinker.redExpansionTable[(color[x] >> 10) & 31]
                    | shrinker.greenExpansionTable[(color[x] >> 5) & 31]
                    | shrinker.blueExpansionTable[color[x] & 31] | OpaqueAlpha;
            }
            destination[x] = pixel;
            if (pixel)
            {
                occupied = true;
                if (x < bounds.left)
                {
                    bounds.left = x;
                }
                if (x > bounds.right)
                {
                    bounds.right = x;
                }
            }
        }
        if (occupied)
        {
            if (y < bounds.top)
            {
                bounds.top = y;
            }
            if (y > bounds.bottom)
            {
                bounds.bottom = y;
            }
        }
    }
    return bounds;
}

CBitmap* CreateReducedBitmap(CBitmap* source, const ContentBounds& bounds, int scale)
{
    CBitmap* output = new CBitmap;
    int horizontalRadius = stl::max(bounds.right - EntityCanvasCenter, EntityCanvasCenter - bounds.left);
    horizontalRadius += scale - horizontalRadius % scale;
    int verticalRadius = stl::max(bounds.bottom - EntityCanvasCenter, EntityCanvasCenter - bounds.top);
    verticalRadius += scale - verticalRadius % scale;

    const int left = EntityCanvasCenter - horizontalRadius;
    const int top = EntityCanvasCenter - verticalRadius;
    const int width = (2 * horizontalRadius + 1) / scale;
    const int height = (2 * verticalRadius + 1) / scale;
    output->Create(width, height, ReducedBitmapFormat, 0, TopDownOrientation, 0);
    LockMemory(output->pixelsHandle);

    for (int y = 0; y < height; ++y)
    {
        for (int x = 0; x < width; ++x)
        {
            unsigned int alphaSum = 0;
            unsigned int redSum = 0;
            unsigned int greenSum = 0;
            unsigned int blueSum = 0;
            unsigned int colorCount = 0;
            for (int sampleY = 0; sampleY < scale; ++sampleY)
            {
                const unsigned int* pixels = static_cast<unsigned int*>(
                    source->GetPixelAddress(left + x * scale, top + y * scale + sampleY));
                for (int sampleX = 0; sampleX < scale; ++sampleX)
                {
                    const unsigned int pixel = pixels[sampleX];
                    alphaSum += pixel >> 24;
                    if ((pixel & OpaqueAlpha) > MinimumColorAlpha)
                    {
                        ++colorCount;
                        redSum += (pixel >> 16) & 255;
                        greenSum += (pixel >> 8) & 255;
                        blueSum += pixel & 255;
                    }
                }
            }
            unsigned int pixel = 0;
            if (colorCount)
            {
                pixel = (alphaSum / static_cast<unsigned int>(scale * scale) << 24)
                    | (redSum / colorCount << 16)
                    | (greenSum / colorCount << 8)
                    | blueSum / colorCount;
            }
            output->SetPixel(x, y, pixel);
        }
    }
    return output;
}

enum
{
    EntitySuffixLengthInitialized = 1,
    EntityComparisonLengthInitialized = 2,
    MinimapSuffixLengthInitialized = 1,
    MinimapPrefixLengthInitialized = 2,
    MaskFullWeight = 4096
};

void ProcessEntityDirectoryTree(const char* rootDirectory, EntityShrinkContext& context)
{
    stl::list<stl::string> directories;
    directories.push_back(rootDirectory);
    while (!directories.empty())
    {
        stl::string directory = directories.front();
        directories.pop_front();
        DialogFileSearch search;
        for (const char* error = g_findFirst(&search, directory.c_str()); !error; error = g_findNext(&search))
        {
            if ((search.attributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
            {
                directories.push_back(directory + search.filename + kDirectorySlashSuffix);
            }
            else
            {
                context.ProcessEntityFile(directory + search.filename);
            }
        }
    }
}
}

EntityShrinker::EntityShrinker()
    : drawArguments(), drawFlag(false), drawPercent(100), drawOption(0)
{

    colorBitmap = new CBitmap;
    colorBitmap->Create(RenderSize, RenderSize, Rgb555Format, 0, BitmapOrientation, 0);
    coverageBitmap = new CBitmap;
    coverageBitmap->Create(RenderSize, RenderSize, Rgb555Format, 0, BitmapOrientation, 0);
    silhouetteBitmap = new CBitmap;
    silhouetteBitmap->Create(RenderSize, RenderSize, Rgb555Format, 0, BitmapOrientation, 0);
    argbBitmap = new CBitmap;
    argbBitmap->Create(RenderSize, RenderSize, ArgbFormat, 0, BitmapOrientation, 0);

    for (int level = 0; level < ZoomLevelCount; ++level)
    {
        CBitmap* bitmap = new CBitmap;
        zoomBitmaps[level] = bitmap;
        int size = RenderSize / (InitialShrinkScale << level);
        bitmap->Create(size, size, ArgbFormat, 0, BitmapOrientation, 0);
    }

    drawArguments.Append(InitialDrawArgumentType, InitialDrawArgumentValue);

    for (unsigned int index = 0; index < ColorTableSize; ++index)
    {
        unsigned int intensity = index * ChannelMaximum / (ColorTableSize - 1);
        blueExpansionTable[index] = intensity;
        greenExpansionTable[index] = intensity << 8;
        redExpansionTable[index] = intensity << 16;
    }
}

EntityShrinker::~EntityShrinker()
{
    delete colorBitmap;
    delete coverageBitmap;
    delete silhouetteBitmap;
    delete argbBitmap;
    for (int level = 0; level < ZoomLevelCount; ++level)
    {
        delete zoomBitmaps[level];
    }
}

unsigned int ShrinkEntities()
{
    EntityShrinker shrinker;
    shrinker.entityNames.clear();
    shrinker.imageNames.clear();
    shrinker.savedBitmapCount = 0;

    EntityShrinkContext context;
    context.shrinker = &shrinker;
    ProcessDirectoryTree("Buildings/", context);
    const unsigned int result = ShrinkEntitiesInDirectoryTree("MapObjects/", &context);

    FormatSharedString("\nEntities shrinked: %d\n", shrinker.savedBitmapCount);
    return result;
}

int EntityShrinkContext::ProcessEntityFile(stl::string filename)
{
    if (!(g_entityFileStringLengthInitFlags & EntityFileSuffixLengthInitialized))
    {
        g_entityFileStringLengthInitFlags |= EntityFileSuffixLengthInitialized;
        g_entityFileSuffixLength = strlen(g_entitySuffixText);
    }
    const unsigned int suffixLength = g_entityFileSuffixLength;
    if (!(g_entityFileStringLengthInitFlags & EntityFileComparisonLengthInitialized))
    {
        g_entityFileStringLengthInitFlags |= EntityFileComparisonLengthInitialized;
        g_entityFileComparisonTextLength = strlen(kEmptyTextLiteral);
    }

    if (filename.size() > suffixLength &&
        _stricmp(filename.end() - suffixLength, g_entitySuffixText) == 0)
    {
        stl::string outputName = EntityNameNormalizer::MakeMinimapEntityName(filename);
        shrinker->ShrinkEntity(filename.c_str(), outputName.c_str());
    }
    return 0;
}

// Compiler gap: not proven equal to the original (different: 266 of 269 trials agree. First difference: call #0: the local passed by address starts with ' as.ent.xmlû%s (%d)\n' in the original, 0x10028000 in th). The game runs the original machine code for this function.
stl::string EntityNameNormalizer::Normalize(const char* filename)
{
    char name[512];
    strcpy(name, filename);
    StripSuffix(name, g_entitySpaceAsSuffixText);
    StripSuffix(name, g_entitySpaceWSuffixText);
    StripSuffix(name, g_entityUnderscoreAsSuffixText);
    StripSuffix(name, g_entityUnderscoreWSuffixText);
    StripSuffix(name, g_entityUnderscoreASuffixText);
    StripSuffix(name, g_entitySpaceASuffixText);
    StripSuffix(name, g_entitySuffixText);

    const unsigned int length = strlen(name);
    for (unsigned int index = 0; index < length; ++index)
    {
        if (name[index] == '/')
        {
            name[index] = '-';
        }
        if (name[index] >= 'A' && name[index] <= 'Z')
        {
            name[index] += 'a' - 'A';
        }
    }
    return stl::string(name, name + strlen(name));
}

void EntityShrinker::DrawEntity(CMemoryDC* target, EntityResource* resource, bool includeFilteredImages)
{
    EntityLayer* sortedLayers[ImageSlotCount];
    for (int layer = 0; layer < ImageSlotCount; ++layer)
    {
        sortedLayers[layer] = &resource->layers[layer];
    }

    const EntityState& state = resource->states[0];
    for (int layer = 0; layer < ImageSlotCount; ++layer)
    {
        EntityLayer* entry = sortedLayers[layer];
        if (entry->name[0] == 0 && resource->images[entry->imageIndex] == 0)
        {
            continue;
        }

        for (int candidate = layer + 1; candidate < ImageSlotCount; ++candidate)
        {
            if (sortedLayers[candidate]->hitPriority < sortedLayers[layer]->hitPriority)
            {
                stl::swap(sortedLayers[layer], sortedLayers[candidate]);
            }
        }

        CVXImage* image;
        if (state.animationIndex != NoAnimation)
        {
            int imageIndex = resource->animations[state.animationIndex]->layerImageReplacements[layer];
            if (imageIndex == -1)
            {
                continue;
            }
            image = resource->images[imageIndex];
            image->GetCellWidth();
            image->SetOffsetX(0);
            int frame = state.animationFrame;
            int frameCount = image->GetCellHeight();
            image->SetOffsetY(frame < frameCount ? frame : 0);
        }
        else if (state.imageIndex != -1)
        {
            image = resource->images[state.imageIndex];
            int frame = state.imageRow;
            image->GetCellWidth();
            image->SetOffsetX(0);
            int frameCount = image->GetCellHeight();
            image->SetOffsetY(frame < frameCount ? frame : 0);
        }
        else
        {
            entry = sortedLayers[layer];
            if (entry->name[0] == 0)
            {
                continue;
            }
            image = resource->images[entry->imageIndex];
            if (image && (image->imageKind != FilteredImageKind || includeFilteredImages))
            {
                image->DrawWithOptions(target, entry->offsetX, entry->offsetY, &drawArguments);
            }
            continue;
        }

        if (image->imageKind != FilteredImageKind || includeFilteredImages)
        {
            image->DrawWithOptions(target, state.offsetX, state.offsetY, &drawArguments);
        }
    }
}

void BlendZoomMapIconMask(CBitmap* destination, int left, int top, int right, int bottom,
    int centerX, int centerY, CBitmap* mask, unsigned int color)
{
    if (!mask)
    {
        return;
    }
    Rect16 clip;
    Rect16 sourceBounds;
    g_zoomMap->GetTargetBounds(&clip);
    g_zoomMap->GetSourceBounds(&sourceBounds);
    const int halfWidth = mask->width / 2;
    const int halfHeight = mask->height / 2;
    const short originX = static_cast<short>(centerX - halfWidth);
    const short originY = static_cast<short>(centerY - halfHeight);
    const short firstRow = centerY - halfHeight < clip.top
        ? static_cast<short>(halfHeight - centerY + clip.top) : 0;
    const short lastRow = halfHeight + centerY > clip.bottom
        ? static_cast<short>(halfHeight - centerY + 1 + clip.bottom) : mask->height;
    const short firstColumn = centerX - halfWidth < 0
        ? static_cast<short>(halfWidth - centerX) : 0;
    const int rightTrim = halfWidth + centerX > clip.right ? halfWidth - clip.right + centerX : 0;
    const int rowBegin = stl::max(static_cast<int>(firstRow), top - originY);
    const int rowEnd = stl::min(static_cast<int>(lastRow), bottom - originY + 1);
    const int columnBegin = stl::max(static_cast<int>(firstColumn), left - originX);
    const int columnEnd = stl::min(static_cast<int>(static_cast<short>(mask->width - rightTrim)),
        right - originX + 1);
    LockMemory(mask->pixelsHandle);
    for (int row = rowBegin; static_cast<short>(row) < static_cast<short>(rowEnd); ++row)
    {
        unsigned short* pixels = static_cast<unsigned short*>(destination->GetPixelAddress(
            static_cast<unsigned short>(originX) |
                (static_cast<unsigned int>(static_cast<unsigned short>(originY)) << 16),
            static_cast<unsigned short>(originY) + row));
        unsigned short* weights = static_cast<unsigned short*>(mask->GetPixelAddress(0, row));
        for (int column = static_cast<short>(columnBegin); column < static_cast<short>(columnEnd); ++column)
        {
            const unsigned int weight = stl::min(static_cast<unsigned int>(weights[column]),
                static_cast<unsigned int>(MaskFullWeight));
            if (!weight)
            {
                continue;
            }
            int red = (pixels[column] >> 10) & Rgb555ChannelMask;
            int green = (pixels[column] >> 5) & Rgb555ChannelMask;
            int blue = pixels[column] & Rgb555ChannelMask;
            red -= (red - static_cast<int>((color >> 3) & Rgb555ChannelMask)) * static_cast<int>(weight)
                / MaskFullWeight;
            green -= (green - static_cast<int>((color >> 11) & Rgb555ChannelMask)) * static_cast<int>(weight)
                / MaskFullWeight;
            blue -= (blue - static_cast<int>((color >> 19) & Rgb555ChannelMask)) * static_cast<int>(weight)
                / MaskFullWeight;
            pixels[column] = static_cast<unsigned short>(((static_cast<unsigned char>(red) * 32)
                + static_cast<unsigned char>(green)) * 32 + static_cast<unsigned char>(blue));
        }
    }
    UnlockMemory(mask->pixelsHandle);
}

int EntityShrinker::ShrinkEntity(const char* entityFilename, const char* outputName)
{
    FormatSharedString("Shrink: %s", EntityNameNormalizer::Normalize(entityFilename).c_str());

    CMemoryDC colorCanvas(colorBitmap);
    CMemoryDC coverageCanvas(coverageBitmap);
    CMemoryDC silhouetteCanvas(silhouetteBitmap);
    CMemoryDC argbCanvas(argbBitmap);

    ClearCanvas(colorCanvas, ColorBackground);
    CenterOrigin(colorCanvas);
    ClearCanvas(coverageCanvas, CoverageBackground);
    CenterOrigin(coverageCanvas);
    ClearCanvas(silhouetteCanvas, CoverageBackground);
    CenterOrigin(silhouetteCanvas);
    ClearCanvas(argbCanvas, 0);

    EntityResource* resource;
    LoadEntityResource(entityFilename, &resource);
    DrawEntity(&colorCanvas, resource, true);
    DrawEntity(&coverageCanvas, resource, true);
    DrawEntity(&silhouetteCanvas, resource, false);

    const ContentBounds bounds = ComposeArgbBitmap(*this);
    if (bounds.IsEmpty())
    {
        return 0;
    }
    for (int zoom = 0; zoom < ZoomLevelCount; ++zoom)
    {
        const int scale = FinestZoomScale << zoom;
        CBitmap* reduced = CreateReducedBitmap(argbBitmap, bounds, scale);
        char path[1024];
        sprintf(path, "minimap/zoom%d/entities/%s.bmp", scale, outputName);
        FormatSharedString("%s (%d)\n", path, savedBitmapCount + 1);
        UnlockMemory(reduced->pixelsHandle);
        SaveBitmapToFile(path, reduced, -1);
        ++savedBitmapCount;
        delete reduced;
    }
    return 0;
}

int ShrinkEntitiesInDirectoryTree(const char* directory, EntityShrinkContext* context)
{
    ProcessEntityDirectoryTree(directory, *context);
    return 0;
}
