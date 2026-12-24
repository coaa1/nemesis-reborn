#include "graphics/VXImage.h"

#include "base/Geometry.h"
#include "base/HandlePool.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "base/Strings.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ConversationEditor.h"
#include "game/NamedQuery.h"
#include "graphics/Bitmap.h"
#include "graphics/ColorQuantization.h"
#include "graphics/Image.h"
#include "graphics/MemoryDC.h"
#include "graphics/Palette.h"
#include "graphics/PaletteShaderCache.h"
#include "graphics/RLCache.h"
#include "graphics/TextImage.h"
#include "platform/DirectoryEnumerator.h"
#include "resource/CompressedFile.h"
#include "resource/File.h"
#include "resource/HPFileSystem.h"
#include "resource/IndexedHandlePool.h"
#include "resource/MappedFileAccessor.h"
#include "resource/NativeFile.h"
#include "ui/BasicGame.h"
#include "ui/GameControlLoader.h"
#include "world/MapFileCodec.h"

#include "stl/algorithm.h"
#include "stl/string.h"

namespace
{
constexpr short MaximumDrawExtent = 32000;

int PingPongSourceRowCount(int rowCount)
{
    return static_cast<int>(static_cast<unsigned int>(rowCount) + 1u) / 2;
}

constexpr int kUnavailableMapping = -1;

enum RleSourceFormat
{
    kEncodeBitmap = 0,
    kQuantizeBitmap = 1,
    kColorVariantBitmaps = 2,
    kEncodeBitmapDirectly = 4,
    kEncodeBitmapAlternate = 5
};

struct BitmapOwner
{
    explicit BitmapOwner(CBitmap* bitmap) : bitmap(bitmap) {}
    ~BitmapOwner()
    {
        delete bitmap;
    }

    CBitmap* bitmap;
};

const int kReadFileMode = 1;
const int kExtensionLength = 4;
const int kMaxPathLength = 1024;
const unsigned int kAllFileAttributes = 0xffffffff;

bool HasExtension(const char* filename, const char* extension)
{
    return memcmp(filename + strlen(filename) - kExtensionLength, extension, kExtensionLength) == 0;
}

void BuildPath(char* path, const char* filename, const char* extension)
{
    strcpy(path, filename);
    strcat(path, extension);
}

// Adds the RLE images below a directory to the memory map; one path buffer serves all directories.
struct ImageDirectoryConverter
{
    void ConvertImagesBelow(const char* root);

    DialogFileSearch search;
    char path[kMaxPathLength];
};

const int kRleExtensionLength = 4;
const int kConversionFileMode = 15;
const int kConversionSaveOption = 1;

CVXRLEImage* AsRleImage(CObject* object)
{
    return object ? static_cast<CVXRLEImage*>(object->CastTo(g_cvxRleImageClassName)) : nullptr;
}

const unsigned int kRleTableCount = 101;
const unsigned int kDirectoryAttribute = FILE_ATTRIBUTE_DIRECTORY;
const unsigned int kPathLimit = 1023;

bool AreColorComponentsClose(int first, int second)
{
    const int difference = first - second;
    const int distance = difference >= 0 ? difference / 8 : (-difference + 7) / 8;
    return distance <= 1;
}

void ConvertRleFileIfApplicable(const char* filename)
{
    const unsigned int length = strlen(filename);
    if (static_cast<int>(length) < 4 || _stricmp(filename + length - 4, ".rle") != 0)
    {
        return;
    }

    CVXImage* image = nullptr;
    if (LoadRLEImage(filename, &image))
    {
        FormatSharedString("RLE conversion failed for %s\n", filename);
        return;
    }

    CVXRLEImage* rle = image ? static_cast<CVXRLEImage*>(image->CastTo(g_cvxRleImageClassName)) : nullptr;
    if (!rle)
    {
        FormatSharedString("RLE is not a RLE - %s\n", filename);
        return;
    }

    strcpy(g_rleConversionOutputPath, filename);
    strcat(g_rleConversionOutputPath, ".mmp");
    const char* status;
    CFile* output = g_openFile(g_rleConversionOutputPath, kConversionFileMode, &status);
    if (output)
    {
        rle = image ? static_cast<CVXRLEImage*>(image->CastTo(g_cvxRleImageClassName)) : nullptr;
        status = rle ? rle->SaveToStream(output, 1) : g_iniInvalidIntegerError;
        delete output;
    }

    FormatSharedString("processing rle image %s...\n", filename);
    delete image;
}

enum BitmapEncodingFormat
{
    IndexedBitmapFormat = 1,
    Rgb555BitmapFormat = 3,
    TrueColorBitmapFormat = 4,
    Rgb565BitmapFormat = 6
};

const unsigned int PaletteCapacity = 256;
const unsigned int WeightedClusterSelection = 1;
const int ColorVariantImageKind = 2;
const unsigned int FirstSharedColor = 64;
const unsigned int SharedColorCapacity = PaletteCapacity - FirstSharedColor;
const unsigned int RgbColorMask = 0x00ffffff;
const unsigned char UnusedLookupByte = 0x66;

struct BgrColor
{
    unsigned char blue;
    unsigned char green;
    unsigned char red;
};

unsigned int PackBgrColor(const unsigned char* pixel)
{
    return pixel[0] | (static_cast<unsigned int>(pixel[1]) << 8) |
        (static_cast<unsigned int>(pixel[2]) << 16);
}

bool IsBackgroundPixel(const unsigned char* pixel, int bitsPerPixel, unsigned int background)
{
    switch (bitsPerPixel)
    {
    case 8:
        return pixel[0] == static_cast<unsigned char>(background);
    case 16:
        return (pixel[0] | (static_cast<unsigned int>(pixel[1]) << 8)) ==
            static_cast<unsigned short>(background);
    case 24:
        return PackBgrColor(pixel) == (background & RgbColorMask);
    case 32:
        return (PackBgrColor(pixel) | (static_cast<unsigned int>(pixel[3]) << 24)) == background;
    default:
        return false;
    }
}

Rect32 FindCellBounds(CBitmap* bitmap, int left, int top, int right, int bottom,
    unsigned int background, bool useFormatStride)
{
    Rect32 occupied(right, bottom, left, top);
    unsigned char* scanline = static_cast<unsigned char*>(bitmap->GetPixelAddress(left, top));
    for (int y = top; y < bottom; ++y)
    {
        unsigned char* pixel = scanline;
        for (int x = left; x < right; ++x)
        {
            if (!IsBackgroundPixel(pixel, bitmap->bitsPerPixel, background))
            {
                if (occupied.top >= y)
                    occupied.top = y;
                if (occupied.bottom <= y)
                    occupied.bottom = y;
                if (occupied.left >= x)
                    occupied.left = x;
                if (occupied.right <= x)
                    occupied.right = x;
            }
            if (!useFormatStride)
            {
                ++pixel;
                continue;
            }
            switch (bitmap->pixelFormat)
            {
            case IndexedBitmapFormat:
                ++pixel;
                break;
            case Rgb555BitmapFormat:
            case Rgb565BitmapFormat:
                pixel += 2;
                break;
            case TrueColorBitmapFormat:
                pixel += 3;
                break;
            }
        }
        scanline += bitmap->pitch;
    }
    return occupied;
}

CRunLengthImage* EncodeCell(CBitmap* bitmap, unsigned int background, const Rect32& occupied)
{
    CRunLengthImage* image = new CRunLengthImage();
    if (occupied.left > occupied.right || occupied.top > occupied.bottom)
    {
        delete image;
        return nullptr;
    }
    image->Encode(bitmap, background, &occupied, 0);
    return image;
}

void ReleaseWeightedColors(WeightedColor*& colors)
{
    if (colors)
    {
        GetMemoryPool()->Free(colors);
        colors = nullptr;
    }
}

enum CellPixelFormat
{
    IndexedCellPixels = 1,
    Rgb555CellPixels = 3,
    BgrCellPixels = 4,
    Rgb565CellPixels = 6
};

const unsigned int kQuantizedPaletteSize = 256;

void FreeWeightedColors(WeightedColor* colors)
{
    if (colors)
    {
        GetMemoryPool()->Free(colors);
    }
}

bool IsTransparentPixel(const unsigned char* pixel, int bitsPerPixel, unsigned int transparentColor)
{
    switch (bitsPerPixel)
    {
    case 8:
        return *pixel == static_cast<unsigned char>(transparentColor);
    case 16:
        return *reinterpret_cast<const unsigned short*>(pixel) == static_cast<unsigned short>(transparentColor);
    case 24:
        return pixel[0] == static_cast<unsigned char>(transparentColor) &&
            *reinterpret_cast<const unsigned short*>(pixel + 1) == static_cast<unsigned short>(transparentColor >> 8);
    case 32:
        return *reinterpret_cast<const unsigned int*>(pixel) == transparentColor;
    default:
        return false;
    }
}

int GetPixelStride(unsigned short pixelFormat)
{
    switch (pixelFormat)
    {
    case IndexedCellPixels:
        return 1;
    case Rgb555CellPixels:
    case Rgb565CellPixels:
        return 2;
    case BgrCellPixels:
        return 3;
    default:
        return 0;
    }
}

// Shrinks a cell to its opaque pixels; a fully transparent cell yields inverted bounds.
Rect32 FindOpaqueBounds(CBitmap* bitmap, const Rect32& cell, unsigned int transparentColor)
{
    Rect32 opaque(cell.right, cell.bottom, cell.left, cell.top);
    const unsigned char* scanline = static_cast<const unsigned char*>(bitmap->GetPixelAddress(cell.left, cell.top));
    for (int y = cell.top; y < cell.bottom; ++y)
    {
        const unsigned char* pixel = scanline;
        for (int x = cell.left; x < cell.right; ++x)
        {
            if (!IsTransparentPixel(pixel, bitmap->bitsPerPixel, transparentColor))
            {
                opaque.left = stl::min(opaque.left, x);
                opaque.top = stl::min(opaque.top, y);
                opaque.right = stl::max(opaque.right, x);
                opaque.bottom = stl::max(opaque.bottom, y);
            }
            pixel += GetPixelStride(bitmap->pixelFormat);
        }
        scanline += bitmap->pitch;
    }
    return opaque;
}

RleImageCell EncodeCroppedCell(CBitmap* bitmap, const Rect32& cell, unsigned int transparentColor)
{
    const Rect32 opaque = FindOpaqueBounds(bitmap, cell, transparentColor);
    CRunLengthImage* image = new CRunLengthImage();
    if (opaque.left > opaque.right || opaque.top > opaque.bottom)
    {
        delete image;
        image = nullptr;
    }
    else
    {
        image->Encode(bitmap, transparentColor, &opaque, 0);
    }

    RleImageCell encodedCell;
    encodedCell.image = image;
    encodedCell.bounds = Rect32(opaque.left - cell.left, opaque.top - cell.top, opaque.right - cell.left,
        opaque.bottom - cell.top);
    return encodedCell;
}

void EncodeCroppedCells(CVXRLEImage& target, CBitmap* bitmap, int columns, int rows)
{
    const int cellWidth = bitmap->width / columns;
    const int cellHeight = bitmap->height / rows;
    const unsigned int transparentColor = bitmap->GetPixel(0, 0);
    LockMemory(bitmap->pixelsHandle);
    for (int column = 0; column < columns; ++column)
    {
        for (int row = 0; row < rows; ++row)
        {
            const Rect32 cell(column * cellWidth, row * cellHeight, (column + 1) * cellWidth, (row + 1) * cellHeight);
            const RleImageCell encodedCell = EncodeCroppedCell(bitmap, cell, transparentColor);
            target.transparentColor[row * columns + column] = encodedCell;
        }
    }
    UnlockMemory(bitmap->pixelsHandle);
}

const char* CreateQuantizedPalette(CBitmap* source, CPalette** palette)
{
    WeightedColor* colors;
    unsigned int colorCount;
    const char* error = source->pixelFormat == BgrCellPixels
        ? BuildWeightedTrueColorHistogram(&colors, &colorCount, source, nullptr)
        : BuildWeightedRgb555Histogram(&colors, &colorCount, source, nullptr);
    if (error)
    {
        FreeWeightedColors(colors);
        return error;
    }

    WeightedColor* paletteColors;
    unsigned int paletteColorCount;
    error = ClusterWeightedPoints(&paletteColors, &paletteColorCount, colors, colorCount, kQuantizedPaletteSize,
        SelectEntryByMaximumNonzeroScore, 1);
    FreeWeightedColors(colors);
    if (error)
    {
        FreeWeightedColors(paletteColors);
        return error;
    }

    error = CreatePaletteFromQuantizedEntries(palette, paletteColors, stl::min(colorCount, kQuantizedPaletteSize));
    FreeWeightedColors(paletteColors);
    if (error)
    {
        return error;
    }
    return (*palette)->BuildRgb555Colors();
}

void MapPixelsToPalette(CBitmap* source, CBitmap* indexed, CPalette* palette)
{
    const unsigned char* sourceRow = static_cast<const unsigned char*>(source->GetPixelAddress(0, 0));
    unsigned char* indexedRow = static_cast<unsigned char*>(indexed->GetPixelAddress(0, 0));
    unsigned char color[4];
    for (int y = 0; y < indexed->height; ++y)
    {
        const unsigned char* input = sourceRow;
        for (int x = 0; x < indexed->width; ++x)
        {
            if (source->pixelFormat == Rgb555CellPixels)
            {
                const unsigned short pixel = *reinterpret_cast<const unsigned short*>(input);
                color[2] = static_cast<unsigned char>((pixel >> 10) << 3);
                color[1] = static_cast<unsigned char>((pixel >> 5) << 3);
                color[0] = static_cast<unsigned char>(pixel << 3);
                input += 2;
            }
            else if (source->pixelFormat == BgrCellPixels)
            {
                color[2] = input[2];
                color[1] = input[1];
                color[0] = input[0];
                input += 3;
            }

            unsigned int paletteIndex;
            palette->FindNearestColor(color, &paletteIndex);
            indexedRow[x] = static_cast<unsigned char>(paletteIndex);
        }
        indexedRow += indexed->pitch;
        sourceRow += source->pitch;
    }
}

enum RleImageKind
{
    kUnpalettedImage = 0,
    kShadedPaletteImage = 1,
    kPresetShadedPaletteImage = 2,
    kFixedPaletteImage = 4,
    kBrightnessImage = 5
};

// Larger than any cell, so that the whole cell is drawn.
const int kWholeCell = 32000;

const int kChannelLevels = 32;
const unsigned int kChannelTableBytes = kChannelLevels * kChannelLevels;
const unsigned int kFullPercentage = 100;
const unsigned int kDarkenFlag = 0x80;
const unsigned int kBrightnessPercentageMask = 0x7f;

struct RleDrawOptions
{
    PaletteEffects paletteEffects;
    unsigned char brightness;
    unsigned char blendPercentage;
};

// Routes run-length drawing through the effect blitters for the lifetime of the object.
class EffectBlitterScope
{
public:
    EffectBlitterScope()
    {
        g_activeRleBlitters = reinterpret_cast<decltype(g_activeRleBlitters)>(&g_effectRleBlitters);
    }

    ~EffectBlitterScope()
    {
        g_activeRleBlitters = g_rleBlitters;
    }
};

// The effect blitters receive their blend description in place of the color table.
const unsigned short* AsColorTable(const RlePaletteBlend& blend)
{
    return reinterpret_cast<const unsigned short*>(&blend);
}

void DrawCell(const RleImageCell& cell, CDC* target, int x, int y, const unsigned short* colorTable)
{
    cell.image->Draw(target, x + cell.bounds.left, y + cell.bounds.top, kWholeCell, kWholeCell, 0, 0, colorTable);
}

void DrawCell(const RleImageCell& cell, CBitmap* target, int x, int y, const unsigned short* colorTable)
{
    cell.image->DrawToBitmap(
        target, x + cell.bounds.left, y + cell.bounds.top, kWholeCell, kWholeCell, 0, 0, colorTable);
}

unsigned char* AllocateChannelTable()
{
    return static_cast<unsigned char*>(GetMemoryPool()->Allocate(kChannelTableBytes));
}

// Mixes two channel values by percentage; fully opaque images need no table.
const unsigned char* GetBlendTable(unsigned int percentage)
{
    if (percentage >= kFullPercentage)
    {
        return nullptr;
    }

    unsigned char*& table = g_blendTables[percentage];
    if (!table)
    {
        table = AllocateChannelTable();
        unsigned char* entry = table;
        for (int source = 0; source < kChannelLevels; ++source)
        {
            for (int background = 0; background < kChannelLevels; ++background)
            {
                const double mixed = background * (kPercentageFullScale - percentage) + source * double(percentage);
                *entry++ = static_cast<unsigned char>(static_cast<int>(mixed * kHundredthScale));
            }
        }
    }
    return table;
}

const unsigned char* GetDarkeningTable(unsigned int percentage)
{
    unsigned char*& table = g_darkeningTables[percentage];
    if (!table)
    {
        table = AllocateChannelTable();
        unsigned char* entry = table;
        for (int light = 0; light < kChannelLevels; ++light)
        {
            for (int channel = 0; channel < kChannelLevels; ++channel)
            {
                *entry++ = static_cast<unsigned char>(static_cast<int>(
                    channel - channel * double(percentage) * (kPaletteChannelMaximum - light)
                        * kPaletteIntensityNormalization));
            }
        }
    }
    return table;
}

const unsigned char* GetBrighteningTable(unsigned int percentage)
{
    unsigned char*& table = g_brighteningTables[percentage];
    if (!table)
    {
        table = AllocateChannelTable();
        unsigned char* entry = table;
        for (int light = 0; light < kChannelLevels; ++light)
        {
            for (int channel = 0; channel < kChannelLevels; ++channel)
            {
                *entry++ = static_cast<unsigned char>(static_cast<int>(
                    (kPaletteChannelMaximum - channel) * (light * double(percentage))
                        * kPaletteIntensityNormalization + channel));
            }
        }
    }
    return table;
}

const unsigned char* GetBrightnessTable(const RleDrawOptions* options)
{
    const unsigned int brightness = options ? options->brightness : kFullPercentage;
    const unsigned int percentage = brightness & kBrightnessPercentageMask;
    return (brightness & kDarkenFlag) ? GetDarkeningTable(percentage) : GetBrighteningTable(percentage);
}

template <class Target>
static void DrawCellWithBrightness(
    const RleImageCell& cell, Target* target, int x, int y, CPalette* palette, const RleDrawOptions* options)
{
    RlePaletteBlend blend = { GetBrightnessTable(options), nullptr };
    EffectBlitterScope effectBlitters;
    if (!palette)
    {
        DrawCell(cell, target, x, y, AsColorTable(blend));
        return;
    }

    blend.palette = static_cast<const unsigned short*>(LockMemory(palette->rgb555ColorsHandle));
    DrawCell(cell, target, x, y, AsColorTable(blend));
    UnlockMemory(palette->rgb555ColorsHandle);
}

template <class Target>
static void DrawCellWithPalette(const RleImageCell& cell, Target* target, int x, int y, CPalette* palette)
{
    if (!palette)
    {
        DrawCell(cell, target, x, y, nullptr);
        return;
    }

    DrawCell(cell, target, x, y, static_cast<const unsigned short*>(LockMemory(palette->rgb555ColorsHandle)));
    UnlockMemory(palette->rgb555ColorsHandle);
}

const int PalettedRgb555Image = 2;

enum
{
    kRleGeneratedRgb555Palette = 1,
    kRleStoredRgb555Palette = 2,
    kRleEncodedBitmapCells = 4
};

enum BitmapPixelLayout
{
    kOneBytePixels = 1,
    kTwoBytePixelsFirst = 3,
    kThreeBytePixels = 4,
    kTwoBytePixelsSecond = 6
};

bool HasPixels(const Rect32& rectangle)
{
    return rectangle.left <= rectangle.right && rectangle.top <= rectangle.bottom;
}

void IncludeRectangle(Rect32& bounds, const Rect32& rectangle)
{
    if (!HasPixels(rectangle))
    {
        return;
    }
    if (!HasPixels(bounds))
    {
        bounds = rectangle;
        return;
    }
    bounds.left = stl::min(bounds.left, rectangle.left);
    bounds.top = stl::min(bounds.top, rectangle.top);
    bounds.right = stl::max(bounds.right, rectangle.right);
    bounds.bottom = stl::max(bounds.bottom, rectangle.bottom);
}

bool IsTransparentPixelBytewise(const unsigned char* pixel, int bitsPerPixel, unsigned int transparent)
{
    switch (bitsPerPixel)
    {
    case 8:
        return pixel[0] == static_cast<unsigned char>(transparent);
    case 16:
        return (pixel[0] | (static_cast<unsigned int>(pixel[1]) << 8)) ==
            static_cast<unsigned short>(transparent);
    case 24:
        return pixel[0] == static_cast<unsigned char>(transparent) &&
            (pixel[1] | (static_cast<unsigned int>(pixel[2]) << 8)) ==
                static_cast<unsigned short>(transparent >> 8);
    case 32:
        return (pixel[0] | (static_cast<unsigned int>(pixel[1]) << 8) |
            (static_cast<unsigned int>(pixel[2]) << 16) | (static_cast<unsigned int>(pixel[3]) << 24)) ==
            transparent;
    default:
        return false;
    }
}

enum
{
    BitmapStreamDefaultMode = -1,
    RequiredBitmapPixelFormat = 3
};

// Attribute filter that lets every file through.
constexpr unsigned int kAnyAttributes = 0xffffffff;

constexpr unsigned int kMaxStreamPathLength = 1024;
constexpr char kBitmapSignature[] = {'I', 'M', 'G', 'B', 'M', 'P'};
constexpr char kRleSignature[] = {'I', 'M', 'G', 'R', 'L', 'E'};

// Stops the program on the spot when a caller broke the contract.
void CrashDeliberately()
{
    *static_cast<volatile int*>(nullptr) = 3;
}

// Converts the images directly in a directory and, recursively, those in its subdirectories.
void ConvertImagesBelow(const char* directory, RleImageConverter& converter)
{
    char path[kMaxStreamPathLength];
    unsigned int prefixLength = StringLength(directory);
    if (prefixLength >= kMaxStreamPathLength - 1)
    {
        return;
    }
    if (prefixLength != 0)
    {
        CopyMemory(path, directory, prefixLength);
        if (path[prefixLength - 1] != '/')
        {
            path[prefixLength++] = '/';
        }
    }

    DialogFileSearch search;
    for (const char* error = g_findFirst(&search, directory); !error; error = g_findNext(&search))
    {
        const unsigned int nameSize = StringLength(search.filename) + 1;
        if (prefixLength + nameSize >= kMaxStreamPathLength - 1)
        {
            break;
        }
        CopyMemory(path + prefixLength, search.filename, nameSize);
        if (converter.ConvertImage(path, search.attributes))
        {
            break;
        }
        if (search.attributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            ConvertRleImagesInDirectory(path, 0, true, kAnyAttributes);
        }
    }
    g_findClose(&search);
}

const int kFilenameExtensionLength = 4;
const unsigned int kImagePathLimit = 1023;

void ConvertImagesBelow(const char* root)
{
    char path[1024];
    unsigned int prefixLength = StringLength(root);
    if (prefixLength >= kImagePathLimit)
    {
        return;
    }
    if (prefixLength != 0)
    {
        CopyMemory(path, root, prefixLength);
        if (path[prefixLength - 1] != '/')
        {
            path[prefixLength++] = '/';
        }
    }

    DialogFileSearch entry;
    const char* error = g_findFirst(&entry, root);
    while (!error)
    {
        unsigned int nameLength = StringLength(entry.filename);
        if (prefixLength + nameLength + 1 >= kImagePathLimit)
        {
            break;
        }
        CopyMemory(path + prefixLength, entry.filename, nameLength + 1);
        if (RleImageConverter::ConvertImage(path, entry.attributes))
        {
            break;
        }
        if (entry.attributes & kDirectoryAttribute)
        {
            ConvertRleImagesInDirectory(path, 0, true, kAllFileAttributes);
        }
        error = g_findNext(&entry);
    }
    g_findClose(&entry);
}

CRunLengthImage* CopyEncodedImage(CRunLengthImage* source)
{
    CObject* object = source;
    CRunLengthImage* encoded = object
        ? static_cast<CRunLengthImage*>(object->CastTo(g_cObjectClassName))
        : nullptr;

    CRunLengthImage* copy = new CRunLengthImage;
    copy->ownsData = 1;
    copy->dataSize = encoded->dataSize;
    copy->data = new unsigned char[copy->dataSize];
    CopyMemory(copy->data, encoded->data, copy->dataSize);
    copy->wideOffsets = encoded->wideOffsets;
    copy->encodingParameter = encoded->encodingParameter;
    copy->width = encoded->width;
    copy->height = encoded->height;
    copy->bitsPerPixel = encoded->bitsPerPixel;
    copy->format = encoded->format;
    return copy;
}
}

void ImageDirectoryConverter::ConvertImagesBelow(const char* root)
{
    unsigned int prefixLength = strlen(root);
    if (prefixLength >= kMaxPathLength - 1)
    {
        return;
    }
    if (prefixLength != 0)
    {
        CopyMemory(path, root, prefixLength);
        if (path[prefixLength - 1] != '/')
        {
            path[prefixLength++] = '/';
        }
    }

    for (const char* error = g_findFirst(&search, root); !error; error = g_findNext(&search))
    {
        const unsigned int nameLength = StringLength(search.filename);
        if (prefixLength + nameLength + 1 >= kMaxPathLength - 1)
        {
            break;
        }
        CopyMemory(path + prefixLength, search.filename, nameLength + 1);
        if (RleImageConverter::ConvertImage(path, search.attributes))
        {
            break;
        }
        if (search.attributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            ConvertRleImagesInDirectory(path, 0, true, kAllFileAttributes);
        }
    }
    g_findClose(&search);
}

CVXImage::~CVXImage()
{
}

unsigned short CVXImage::GetWidth()
{
    return 0;
}

const char* CVXRemapImage::SetOffset(int x, int y)
{
    offsetX = x;
    offsetY = y;
    return sourceImage->SetOffset(MapColumn(x), MapRow(y));
}

Rect32* CVXRemapImage::GetBounds(Rect32* bounds)
{
    sourceImage->GetBounds(bounds);
    return bounds;
}

Rect32* CVXRemapImage::GetFrameBounds(Rect32* bounds)
{
    sourceImage->GetFrameBounds(bounds);
    return bounds;
}

int CVXRLEImage::GetOffsetX()
{
    return ownsBitmap;
}

int CVXRLEImage::GetOffsetY()
{
    return column;
}

int CVXRLEImage::GetCellWidth()
{
    return row;
}

void CVXRemapImage::DrawWithOptions(void* target, int x, int y, void* options)
{
    sourceImage->DrawWithOptions(target, x, y, options);
}

void CVXRemapImage::DrawToBitmapWithOptions(void* target, int x, int y, void* options)
{
    sourceImage->DrawToBitmapWithOptions(target, x, y, options);
}

unsigned int CVXRemapImage::IsPixelTransparent(unsigned int x, unsigned int y)
{
    return sourceImage->IsPixelTransparent(x, y);
}

int CVXPingPongImage::GetRowMappingExtent()
{
    return PingPongSourceRowCount(mappingRows);
}

const char* CVXPingPongImage::LoadFromFile(const char* filename, int columns, int rows, int format)
{
    mappingRows = rows;
    mappingColumns = columns;
    // The file holds only the forward half; the backward half mirrors it.
    const char* error = LoadImage(filename, columns, (rows + 1) / 2, format, &sourceImage);
    if (!error)
    {
        SetOffset(0, 0);
    }
    return error;
}

const char* CVXPingPongImage::SetCellSize(int cellWidth, int cellHeight)
{
    mappingRows = cellHeight;
    mappingColumns = cellWidth;
    sourceImage->SetCellSize(cellWidth, PingPongSourceRowCount(cellHeight));
    return nullptr;
}

int CVXPingPongImage::MapRow(int row)
{
    if (row >= PingPongSourceRowCount(mappingRows))
    {
        return static_cast<int>(static_cast<unsigned int>(mappingRows) - static_cast<unsigned int>(row) - 1u);
    }
    return row;
}

const char* CVXRemapImage::LoadFromFile(const char* filename, int columns, int rows, int format)
{
    return g_missingScriptValueSerializerError;
}

int CVXRemapImage::MapColumn(int column)
{
    return kUnavailableMapping;
}

const char* CVXRemapImage::SetCellSize(int cellWidth, int cellHeight)
{
    return g_missingScriptValueSerializerError;
}

int CVXRemapImage::GetColumnMappingExtent()
{
    return kUnavailableMapping;
}

const char* CVXReverseImage::LoadFromFile(const char* filename, int columns, int rows, int format)
{
    mappingColumns = columns;
    mappingRows = rows;

    const char* error = LoadImage(filename, columns, rows, format, &sourceImage);
    if (error)
    {
        return error;
    }

    SetOffset(0, 0);
    return nullptr;
}

const char* CVXReverseImage::SetCellSize(int cellWidth, int cellHeight)
{
    mappingColumns = cellWidth;
    mappingRows = cellHeight;
    sourceImage->SetCellSize(cellWidth, cellHeight);
    return nullptr;
}

int CVXReverseImage::MapRow(int row)
{
    return static_cast<int>(static_cast<unsigned int>(mappingRows) - static_cast<unsigned int>(row) - 1u);
}

const char* CVXImage::GetClassName()
{
    return g_cvxImageClassName;
}

void* CVXImage::CastTo(const char* className)
{
    if (className == g_cvxImageClassName)
    {
        return this;
    }
    return CImage::CastTo(className);
}

const char* CVXBmpImage::GetClassName()
{
    return g_cvxBmpImageClassName;
}

void* CVXBmpImage::CastTo(const char* className)
{
    if (className == g_cvxBmpImageClassName || className == g_cvxImageClassName)
    {
        return this;
    }
    return CImage::CastTo(className);
}

const char* CVXRemapImage::GetClassName()
{
    return g_cvxRemapImageClassName;
}

void* CVXRemapImage::CastTo(const char* className)
{
    if (className == g_cvxRemapImageClassName || className == g_cvxImageClassName)
    {
        return this;
    }

    return CImage::CastTo(className);
}

const char* CVXRLEImage::GetClassName()
{
    return g_cvxRleImageClassName;
}

void* CVXRLEImage::CastTo(const char* className)
{
    if (className == g_cvxRleImageClassName || className == g_cvxImageClassName)
        return this;
    return CImage::CastTo(className);
}

const char* CVXPingPongImage::GetClassName()
{
    return g_cvxPingPongImageClassName;
}

void* CVXPingPongImage::CastTo(const char* className)
{
    if (className == g_cvxPingPongImageClassName ||
        className == g_cvxRemapImageClassName ||
        className == g_cvxImageClassName)
    {
        return this;
    }
    return CImage::CastTo(className);
}

const char* CVXReverseImage::GetClassName()
{
    return g_cvxReverseImageClassName;
}

void* CVXReverseImage::CastTo(const char* className)
{
    if (className == g_cvxReverseImageClassName ||
        className == g_cvxRemapImageClassName ||
        className == g_cvxImageClassName)
    {
        return this;
    }
    return CImage::CastTo(className);
}

const char* CVXRLEImage::LoadFromFile(const char* filename, int columns, int rows, int format)
{
    imageKind = format;
    switch (format)
    {
    case kEncodeBitmap:
    case kEncodeBitmapAlternate:
        return LoadAndEncodeBitmapCells(filename, columns, rows);
    case kQuantizeBitmap:
    {
        CBitmap* bitmap = LoadBitmapFromFile(filename, nullptr, 0);
        if (!bitmap)
            return g_iniKeyNotFoundError;
        return QuantizeAndEncodeBitmapCells(bitmap, columns, rows);
    }
    case kColorVariantBitmaps:
        return LoadColorVariantFiles(filename, columns, rows);
    case kEncodeBitmapDirectly:
    {
        CBitmap* bitmap = LoadBitmapFromFile(filename, nullptr, 0);
        if (!bitmap)
            return g_iniKeyNotFoundError;
        EncodeBitmapCells(bitmap, columns, rows);
        return nullptr;
    }
    default:
        return g_rleMappingError;
    }
}

bool AreThreeColorsSimilar(const void* first, const void* second, const void* third)
{
    const RGBTRIPLE& firstColor = *static_cast<const RGBTRIPLE*>(first);
    const RGBTRIPLE& secondColor = *static_cast<const RGBTRIPLE*>(second);
    const RGBTRIPLE& thirdColor = *static_cast<const RGBTRIPLE*>(third);
    return AreColorComponentsClose(firstColor.rgbtRed, secondColor.rgbtRed)
        && AreColorComponentsClose(firstColor.rgbtRed, thirdColor.rgbtRed)
        && AreColorComponentsClose(thirdColor.rgbtRed, secondColor.rgbtRed)
        && AreColorComponentsClose(firstColor.rgbtGreen, secondColor.rgbtGreen)
        && AreColorComponentsClose(firstColor.rgbtGreen, thirdColor.rgbtGreen)
        && AreColorComponentsClose(thirdColor.rgbtGreen, secondColor.rgbtGreen)
        && AreColorComponentsClose(firstColor.rgbtBlue, secondColor.rgbtBlue)
        && AreColorComponentsClose(firstColor.rgbtBlue, thirdColor.rgbtBlue)
        && AreColorComponentsClose(thirdColor.rgbtBlue, secondColor.rgbtBlue);
}

const char* CVXRLEImage::LoadColorVariantFiles(const char* filename, int columns, int rows)
{
    stl::string original(filename);
    stl::string redFilename(original);
    stl::string::size_type dot = redFilename.rfind(".");
    if (dot == stl::string::npos)
        return g_iniKeyNotFoundError;
    redFilename.replace(dot, 1, ".red.");

    stl::string blueFilename(original);
    dot = blueFilename.rfind(".");
    if (dot == stl::string::npos)
        return g_iniKeyNotFoundError;
    blueFilename.replace(dot, 1, ".blue.");

    stl::string greenFilename(original);
    dot = greenFilename.rfind(".");
    if (dot == stl::string::npos)
        return g_iniKeyNotFoundError;
    greenFilename.replace(dot, 1, ".green.");

    const char* redStatus;
    const char* greenStatus;
    const char* blueStatus;
    BitmapOwner red(LoadBitmapFromFile(redFilename.c_str(), &redStatus, 0));
    BitmapOwner green(LoadBitmapFromFile(greenFilename.c_str(), &greenStatus, 0));
    BitmapOwner blue(LoadBitmapFromFile(blueFilename.c_str(), &blueStatus, 0));
    if (redStatus || greenStatus || blueStatus)
        return g_iniKeyNotFoundError;

    return EncodeColorVariantBitmapCells(blue.bitmap, green.bitmap, blue.bitmap, columns, rows);
}

const char* CVXRLEImage::EncodeColorVariantBitmapCells(CBitmap* first, CBitmap* second, CBitmap* third,
    int columns, int rows)
{
    if (first->pixelFormat != TrueColorBitmapFormat || second->pixelFormat != TrueColorBitmapFormat ||
        third->pixelFormat != TrueColorBitmapFormat)
        return g_invalidCompressionArgumentError;

    short width = first->width;
    short height = first->height;
    if (width != second->width || height != second->height ||
        second->width != third->width || second->height != third->height ||
        width != third->width || height != third->height)
        return g_invalidCompressionArgumentError;

    imageKind = ColorVariantImageKind;
    CBitmap* rgb = new CBitmap;
    CBitmap* indexed = new CBitmap;
    rgb->Create(width, height, TrueColorBitmapFormat, nullptr, 1, 0);
    indexed->Create(width, height, IndexedBitmapFormat, nullptr, 1, 0);
    LockMemory(indexed->pixelsHandle);
    LockMemory(rgb->pixelsHandle);
    LockMemory(first->pixelsHandle);
    LockMemory(second->pixelsHandle);
    LockMemory(third->pixelsHandle);
    unsigned int firstBackground = first->GetPixel(0, 0);
    unsigned int secondBackground = second->GetPixel(0, 0);
    unsigned int thirdBackground = third->GetPixel(0, 0);

    for (int y = 0; y < height; ++y)
    {
        unsigned char* indices = static_cast<unsigned char*>(indexed->GetPixelAddress(0, y));
        unsigned char* colors = static_cast<unsigned char*>(rgb->GetPixelAddress(0, y));
        unsigned char* firstPixel = static_cast<unsigned char*>(first->GetPixelAddress(0, y));
        unsigned char* secondPixel = static_cast<unsigned char*>(second->GetPixelAddress(0, y));
        unsigned char* thirdPixel = static_cast<unsigned char*>(third->GetPixelAddress(0, y));
        for (int x = 0; x < width; ++x)
        {
            BgrColor firstColor = {firstPixel[0], firstPixel[1], firstPixel[2]};
            BgrColor secondColor = {secondPixel[0], secondPixel[1], secondPixel[2]};
            BgrColor thirdColor = {thirdPixel[0], thirdPixel[1], thirdPixel[2]};
            bool isBackground = firstBackground == PackBgrColor(firstPixel) &&
                secondBackground == PackBgrColor(secondPixel) && thirdBackground == PackBgrColor(thirdPixel);
            if (isBackground || AreThreeColorsSimilar(&firstColor, &secondColor, &thirdColor))
            {
                *indices = FirstSharedColor;
                colors[0] = firstColor.blue;
                colors[1] = firstColor.green;
                colors[2] = firstColor.red;
            }
            else
            {
                HsvComponents firstHsv;
                HsvComponents secondHsv;
                HsvComponents thirdHsv;
                HsvComponents average;
                ConvertBgrToHsv(&firstHsv, &firstColor);
                ConvertBgrToHsv(&secondHsv, &secondColor);
                ConvertBgrToHsv(&thirdHsv, &thirdColor);
                average.value = static_cast<unsigned short>(
                    (static_cast<int>(firstHsv.value) + secondHsv.value + thirdHsv.value) / 3);
                average.saturation = static_cast<unsigned short>(
                    (static_cast<int>(firstHsv.saturation) + secondHsv.saturation + thirdHsv.saturation) / 3);
                *indices = QuantizeHsvSaturationValue(&average);
                colors[0] = static_cast<unsigned char>(firstBackground);
                colors[1] = static_cast<unsigned char>(firstBackground >> 8);
                colors[2] = static_cast<unsigned char>(firstBackground >> 16);
            }
            firstPixel += 3;
            secondPixel += 3;
            thirdPixel += 3;
            ++indices;
            colors += 3;
        }
    }

    UnlockMemory(first->pixelsHandle);
    UnlockMemory(second->pixelsHandle);
    UnlockMemory(third->pixelsHandle);
    WeightedColor* histogram;
    unsigned int colorCount;
    const char* error = BuildWeightedTrueColorHistogram(&histogram, &colorCount, rgb, nullptr);
    if (error)
    {
        ReleaseWeightedColors(histogram);
        delete indexed;
        delete rgb;
        return error;
    }

    WeightedColor* reduced;
    unsigned int reducedCount;
    error = ClusterWeightedPoints(&reduced, &reducedCount, histogram, colorCount, SharedColorCapacity,
        SelectEntryByMaximumNonzeroScore, WeightedClusterSelection);
    ReleaseWeightedColors(histogram);
    if (error)
    {
        ReleaseWeightedColors(reduced);
        delete indexed;
        delete rgb;
        return error;
    }

    CPalette* quantizer;
    error = CreatePaletteFromQuantizedEntries(&quantizer, reduced, stl::min(colorCount, SharedColorCapacity));
    ReleaseWeightedColors(reduced);
    if (error)
    {
        delete indexed;
        delete rgb;
        return error;
    }
    error = quantizer->BuildRgb555Colors();
    if (error)
    {
        delete indexed;
        delete rgb;
        return error;
    }

    if (palette)
    {
        delete palette;
        palette = nullptr;
    }
    palette = new CPalette;
    palette->Resize(PaletteCapacity);
    palette->BuildRgb555Colors();
    unsigned short* sourceLookup = static_cast<unsigned short*>(LockMemory(quantizer->rgb555ColorsHandle));
    unsigned short* destinationLookup = static_cast<unsigned short*>(LockMemory(palette->rgb555ColorsHandle));
    FillMemory(destinationLookup, UnusedLookupByte, PaletteCapacity * sizeof(unsigned short));
    unsigned int usedColors = stl::min(quantizer->colorCount, SharedColorCapacity);
    CopyMemory(destinationLookup + FirstSharedColor, sourceLookup, usedColors * sizeof(unsigned short));
    UnlockMemory(quantizer->rgb555ColorsHandle);
    UnlockMemory(palette->rgb555ColorsHandle);
    unsigned int* sourceColors = static_cast<unsigned int*>(LockMemory(quantizer->colorsHandle));
    unsigned int* destinationColors = static_cast<unsigned int*>(LockMemory(palette->colorsHandle));
    CopyMemory(destinationColors + FirstSharedColor, sourceColors, SharedColorCapacity * sizeof(unsigned int));
    CopyMemory(destinationColors, sourceColors, FirstSharedColor * sizeof(unsigned int));
    UnlockMemory(quantizer->colorsHandle);
    UnlockMemory(palette->colorsHandle);

    indexed->palette = palette;
    quantizer->BuildColorCandidateBuckets();
    for (int y = 0; y < indexed->height; ++y)
    {
        unsigned char* indices = static_cast<unsigned char*>(indexed->GetPixelAddress(0, y));
        unsigned char* colors = static_cast<unsigned char*>(rgb->GetPixelAddress(0, y));
        for (int x = 0; x < indexed->width; ++x)
        {
            if (*indices >= FirstSharedColor)
            {
                unsigned char color[] = {colors[0], colors[1], colors[2]};
                unsigned int mapped;
                quantizer->FindNearestColor(color, &mapped);
                *indices = static_cast<unsigned char>(static_cast<unsigned char>(mapped) + FirstSharedColor);
            }
            ++indices;
            colors += 3;
        }
    }
    UnlockMemory(rgb->pixelsHandle);
    row = columns;
    columnCount = rows;
    transparentColor = static_cast<RleImageCell*>(
        GetMemoryPool()->Allocate(columns * rows * sizeof(RleImageCell)));
    int cellWidth = indexed->width / columns;
    int cellHeight = indexed->height / rows;
    unsigned int background = indexed->GetPixel(0, 0);
    for (int columnIndex = 0; columnIndex < columns; ++columnIndex)
    {
        int left = columnIndex * cellWidth;
        int right = (columnIndex + 1) * cellWidth;
        int top = 0;
        for (int rowIndex = 0; rowIndex < rows; ++rowIndex)
        {
            Rect32 occupied = FindCellBounds(indexed, left, top, right, top + cellHeight, background, false);
            CRunLengthImage* image = EncodeCell(indexed, background, occupied);
            RleImageCell& cell = transparentColor[rowIndex * columns + columnIndex];
            cell.image = image;
            cell.bounds = Rect32(occupied.left - left, occupied.top - top,
                occupied.right - left, occupied.bottom - top);
            top += cellHeight;
        }
    }

    UnlockMemory(indexed->pixelsHandle);
    indexed->palette = nullptr;
    delete quantizer;
    delete indexed;
    delete rgb;
    return nullptr;
}

const char* CVXRLEImage::QuantizeAndEncodeBitmapCells(CBitmap* source, int columns, int rows)
{
    row = columns;
    columnCount = rows;
    transparentColor = static_cast<RleImageCell*>(GetMemoryPool()->Allocate(columns * rows * sizeof(RleImageCell)));

    if (source->pixelFormat == BgrCellPixels || source->pixelFormat == Rgb555CellPixels)
    {
        const char* error = CreateQuantizedPalette(source, &palette);
        if (error)
        {
            return error;
        }
    }

    CBitmap* indexed = new CBitmap;
    indexed->Create(static_cast<unsigned short>(source->width), static_cast<unsigned short>(source->height),
        IndexedCellPixels, palette, 1, 0);
    LockMemory(source->pixelsHandle);
    LockMemory(indexed->pixelsHandle);
    palette->BuildColorCandidateBuckets();
    MapPixelsToPalette(source, indexed, palette);
    UnlockMemory(indexed->pixelsHandle);
    UnlockMemory(source->pixelsHandle);

    EncodeCroppedCells(*this, indexed, columns, rows);
    return nullptr;
}

const char* CVXRLEImage::LoadAndEncodeBitmapCells(const char* filename, int columns, int rows)
{
    row = columns;
    columnCount = rows;
    transparentColor = static_cast<RleImageCell*>(GetMemoryPool()->Allocate(columns * rows * sizeof(RleImageCell)));

    CBitmap* bitmap = LoadBitmapFromFile(filename, nullptr, 0);
    if (!bitmap)
    {
        return g_iniKeyNotFoundError;
    }

    EncodeCroppedCells(*this, bitmap, columns, rows);
    return nullptr;
}

void CVXRLEImage::DrawFrameWithOptions(
    CDC* target, int x, int y, int frameIndex, const unsigned short* colorTable, const unsigned char* blendTable)
{
    const RleImageCell& cell = GetCell(frameIndex);
    if (!blendTable)
    {
        DrawCell(cell, target, x, y, colorTable);
        return;
    }

    const RlePaletteBlend blend = { blendTable, colorTable };
    EffectBlitterScope effectBlitters;
    DrawCell(cell, target, x, y, AsColorTable(blend));
}

void CVXRLEImage::DrawFrameToBitmapWithOptions(
    CBitmap* target, int x, int y, int frameIndex, const unsigned short* colorTable, const unsigned char* blendTable)
{
    const RleImageCell& cell = GetCell(frameIndex);
    if (!blendTable)
    {
        DrawCell(cell, target, x, y, colorTable);
        return;
    }

    const RlePaletteBlend blend = { blendTable, colorTable };
    EffectBlitterScope effectBlitters;
    DrawCell(cell, target, x, y, AsColorTable(blend));
}

void CVXRLEImage::GetCurrentFrame(CRunLengthImage** frame, Rect32* frameBounds)
{
    const RleImageCell& cell = transparentColor[row * column + ownsBitmap];
    *frame = cell.image;
    *frameBounds = cell.bounds;
}

void CVXRLEImage::DrawWithOptions(void* target, int x, int y, void* options)
{
    const int frameIndex = GetCurrentFrameIndex();
    const RleImageCell& cell = GetCell(frameIndex);
    if (!cell.image)
    {
        return;
    }

    CDC* const context = static_cast<CDC*>(target);
    const RleDrawOptions* const drawOptions = static_cast<const RleDrawOptions*>(options);
    switch (imageKind)
    {
    case kUnpalettedImage:
        DrawCell(cell, context, x, y, nullptr);
        break;

    case kShadedPaletteImage:
    case kPresetShadedPaletteImage:
    {
        if (!palette)
        {
            DrawCell(cell, context, x, y, nullptr);
            break;
        }

        const bool useShaderCache = drawOptions && g_paletteShaderCache;
        const unsigned char* const blendTable = GetBlendTable(drawOptions->blendPercentage);
        if (useShaderCache)
        {
            const unsigned short* const shadedColors = g_paletteShaderCache->GetShadedPalette(
                &drawOptions->paletteEffects, palette, imageKind == kPresetShadedPaletteImage);
            DrawFrameWithOptions(context, x, y, frameIndex, shadedColors, blendTable);
            break;
        }

        const void* const colors = LockMemory(palette->rgb555ColorsHandle);
        DrawFrameWithOptions(context, x, y, frameIndex, static_cast<const unsigned short*>(colors), blendTable);
        UnlockMemory(palette->rgb555ColorsHandle);
        break;
    }

    case kFixedPaletteImage:
        DrawCellWithPalette(cell, context, x, y, palette);
        break;

    case kBrightnessImage:
        DrawCellWithBrightness(cell, context, x, y, palette, drawOptions);
        break;
    }
}

void CVXRLEImage::DrawToBitmapWithOptions(void* target, int x, int y, void* options)
{
    const int frameIndex = GetCurrentFrameIndex();
    const RleImageCell& cell = GetCell(frameIndex);
    if (!cell.image)
    {
        return;
    }

    CBitmap* const bitmap = static_cast<CBitmap*>(target);
    const RleDrawOptions* const drawOptions = static_cast<const RleDrawOptions*>(options);
    switch (imageKind)
    {
    case kUnpalettedImage:
        DrawCell(cell, bitmap, x, y, nullptr);
        break;

    case kShadedPaletteImage:
    case kPresetShadedPaletteImage:
    {
        if (!palette)
        {
            DrawCell(cell, bitmap, x, y, nullptr);
            break;
        }

        const bool useShaderCache = drawOptions && g_paletteShaderCache;
        const unsigned char* const blendTable = GetBlendTable(drawOptions->blendPercentage);
        if (useShaderCache)
        {
            const unsigned short* const shadedColors = g_paletteShaderCache->GetShadedPalette(
                &drawOptions->paletteEffects, palette, imageKind == kPresetShadedPaletteImage);
            DrawFrameToBitmapWithOptions(bitmap, x, y, frameIndex, shadedColors, blendTable);
            break;
        }

        const void* const colors = LockMemory(palette->rgb555ColorsHandle);
        DrawFrameToBitmapWithOptions(
            bitmap, x, y, frameIndex, static_cast<const unsigned short*>(colors), blendTable);
        UnlockMemory(palette->rgb555ColorsHandle);
        break;
    }

    case kFixedPaletteImage:
        DrawCellWithPalette(cell, bitmap, x, y, palette);
        break;

    case kBrightnessImage:
        DrawCellWithBrightness(cell, bitmap, x, y, palette, drawOptions);
        break;
    }
}

const char* CVXRLEImage::SaveToStream(void* stream, int option)
{
    CFile* output = static_cast<CFile*>(stream);
    const char signature[] = {'I', 'M', 'G', 'R', 'L', 'E'};
    output->Write(signature, sizeof(signature), nullptr);
    unsigned int value = imageKind;
    output->Write(&value, sizeof(value), nullptr);
    value = ownsBitmap;
    const char* error = output->Write(&value, sizeof(value), nullptr);
    if (error)
    {
        return error;
    }
    value = column;
    error = output->Write(&value, sizeof(value), nullptr);
    if (error)
    {
        return error;
    }
    value = row;
    error = output->Write(&value, sizeof(value), nullptr);
    if (error)
    {
        return error;
    }
    value = columnCount;
    error = output->Write(&value, sizeof(value), nullptr);
    if (error)
    {
        return error;
    }
    for (int index = 0; index < row * columnCount; ++index)
    {
        error = output->Write(&transparentColor[index].bounds, sizeof(Rect32), nullptr);
        if (error)
        {
            return error;
        }
        if (transparentColor[index].image)
        {
            error = SaveRLECache(output, transparentColor[index].image, option == 0, InvokeRleMemoryMapWriter);
            if (error)
            {
                return error;
            }
        }
    }
    value = palette ? palette->colorCount : 0;
    output->Write(&value, sizeof(value), nullptr);
    if (!palette || !palette->colorCount)
    {
        return nullptr;
    }
    void* colors = LockMemory(palette->colorsHandle);
    if (!colors)
    {
        return g_errorHandleLockFailed;
    }
    error = output->Write(colors, palette->colorCount * sizeof(unsigned int), nullptr);
    UnlockMemory(palette->colorsHandle);
    if (error)
    {
        return error;
    }
    if (imageKind == PalettedRgb555Image)
    {
        void* colors = LockMemory(palette->rgb555ColorsHandle);
        if (!colors)
        {
            return g_errorHandleLockFailed;
        }
        error = output->Write(colors, palette->colorCount * sizeof(unsigned short), nullptr);
        UnlockMemory(palette->rgb555ColorsHandle);
        if (error)
        {
            return error;
        }
    }
    return nullptr;
}

const char* CVXRLEImage::LoadFromStream(void* stream, int option)
{
    CFile* file = static_cast<CFile*>(stream);
    if (transparentColor)
    {
        for (int columnIndex = 0; columnIndex < row; ++columnIndex)
        {
            for (int rowIndex = 0; rowIndex < columnCount; ++rowIndex)
            {
                RleImageCell& cell = transparentColor[rowIndex * row + columnIndex];
                if (cell.image)
                {
                    delete cell.image;
                    cell.image = nullptr;
                }
            }
        }
        if (transparentColor)
        {
            GetMemoryPool()->Free(transparentColor);
            transparentColor = nullptr;
        }
    }
    if (palette)
    {
        delete palette;
        palette = nullptr;
    }

    int value;
    int loadedKind;
    const char* error = file->Read(&loadedKind, sizeof(loadedKind), nullptr);
    imageKind = loadedKind;
    error = file->Read(&value, sizeof(value), nullptr);
    ownsBitmap = value;
    error = file->Read(&value, sizeof(value), nullptr);
    column = value;
    error = file->Read(&value, sizeof(value), nullptr);
    row = value;
    error = file->Read(&value, sizeof(value), nullptr);
    columnCount = value;

    transparentColor = static_cast<RleImageCell*>(
        GetMemoryPool()->Allocate(columnCount * row * sizeof(RleImageCell)));
    bounds = Rect32(0, 0, -1, -1);
    for (int cellIndex = 0; cellIndex < row * columnCount; ++cellIndex)
    {
        RleImageCell& cell = transparentColor[cellIndex];
        file->Read(&cell.bounds, sizeof(cell.bounds), nullptr);
        IncludeRectangle(bounds, cell.bounds);
        cell.image = nullptr;
        if (!HasPixels(cell.bounds))
        {
            continue;
        }
        cell.image = LoadRLECache(file, &error, option == 0, InvokeRleMemoryMapReader);
        if (error)
        {
            if (transparentColor)
            {
                GetMemoryPool()->Free(transparentColor);
                transparentColor = nullptr;
            }
            return error;
        }
    }

    file->Read(&value, sizeof(value), nullptr);
    const int colorCount = value;
    if (colorCount)
    {
        palette = new CPalette;
        palette->Resize(colorCount);
        void* colors = LockMemory(palette->colorsHandle);
        error = file->Read(colors, colorCount * sizeof(unsigned int), nullptr);
        UnlockMemory(palette->colorsHandle);
        if (error)
        {
            return error;
        }
        if (imageKind == kRleStoredRgb555Palette)
        {
            palette->BuildRgb555Colors();
            void* colorsRgb555 = LockMemory(palette->rgb555ColorsHandle);
            error = file->Read(colorsRgb555, colorCount * sizeof(unsigned short), nullptr);
            UnlockMemory(palette->rgb555ColorsHandle);
            if (error)
            {
                return error;
            }
        }
    }
    if (imageKind == kRleGeneratedRgb555Palette)
    {
        error = palette->BuildRgb555Colors();
        if (error)
        {
            return error;
        }
    }
    return nullptr;
}

const char* CVXBmpImage::SaveToStream(void* stream, int option)
{
    CFile* file = static_cast<CFile*>(stream);
    char signature[] = "IMGBMP";
    const char* error = file->Write(signature, 6, nullptr);
    if (error)
    {
        return error;
    }
    error = SaveBitmapToStream(file, bitmapImage.imageKind, BitmapStreamDefaultMode);
    if (error)
    {
        return error;
    }
    unsigned int value = bitmapImage.transparentColor;
    error = file->Write(&value, sizeof(value), nullptr);
    if (error)
    {
        return error;
    }
    value = bitmapImage.columnCount;
    error = file->Write(&value, sizeof(value), nullptr);
    if (error)
    {
        return error;
    }
    value = bitmapImage.rowCount;
    error = file->Write(&value, sizeof(value), nullptr);
    if (error)
    {
        return error;
    }
    value = bitmapImage.ownsBitmap;
    return file->Write(&value, sizeof(value), nullptr);
}

const char* CVXBmpImage::LoadFromStream(void* stream, int option)
{
    CFile* file = static_cast<CFile*>(stream);
    const char* error = static_cast<const char*>(stream);
    CBitmap* imageKind = LoadBitmapFromStream(file, &error, 0);
    if (error)
    {
        return error;
    }
    int value;
    error = file->Read(&value, sizeof(value), nullptr);
    if (error)
    {
        return error;
    }
    bitmapImage.transparentColor = value;
    error = file->Read(&value, sizeof(value), nullptr);
    if (error)
    {
        return error;
    }
    int columns = value;
    error = file->Read(&value, sizeof(value), nullptr);
    if (error)
    {
        return error;
    }
    int rows = value;
    int ownership;
    error = file->Read(&ownership, sizeof(ownership), nullptr);
    if (error)
    {
        return error;
    }
    error = bitmapImage.SetBitmap(imageKind, columns, rows, ownership);
    bitmapImage.row = 0;
    bitmapImage.column = 0;
    return error;
}

const char* LoadVXImageFromStream(void* stream, CVXImage** output, int option)
{
    char signature[sizeof(kBitmapSignature)];
    static_cast<CFile*>(stream)->Read(signature, sizeof(signature), nullptr);

    if (memcmp(signature, kBitmapSignature, sizeof(signature)) == 0)
    {
        CVXBmpImage* image = new CVXBmpImage;
        if (option)
        {
            *output = nullptr;
            CrashDeliberately();
            return g_iniInvalidIntegerError;
        }
        const char* error = image->LoadFromStream(stream, 0);
        *output = image;
        return error;
    }

    if (memcmp(signature, kRleSignature, sizeof(signature)) == 0)
    {
        CVXRLEImage* image = new CVXRLEImage;
        const char* error = image->LoadFromStream(stream, option);
        *output = image;
        return error;
    }

    return g_rleMappingError;
}

Rect32* CVXBmpImage::GetBounds(Rect32* bounds)
{
    int bottom = static_cast<short>(bitmapImage.GetRows()) - 1;
    int right = static_cast<short>(bitmapImage.GetWidth()) - 1;
    *bounds = Rect32(0, 0, right, bottom);
    return bounds;
}

const char* CVXBmpImage::SetOffset(int x, int y)
{
    return bitmapImage.SetOffset(x, y);
}

int CVXBmpImage::GetOffsetX()
{
    return bitmapImage.GetOffsetX();
}

int CVXBmpImage::GetOffsetY()
{
    return bitmapImage.GetOffsetY();
}

const char* CVXBmpImage::SetCellSize(int cellWidth, int cellHeight)
{
    return bitmapImage.SetCellSize(cellWidth, cellHeight);
}

int CVXBmpImage::GetCellWidth()
{
    return bitmapImage.GetCellWidth();
}

int CVXBmpImage::GetCellHeight()
{
    return bitmapImage.GetCellHeight();
}

const char* CVXBmpImage::SetProperty(unsigned int property, unsigned int value)
{
    return bitmapImage.SetProperty(property, value);
}

int CVXBmpImage::GetProperty(int property)
{
    return bitmapImage.GetProperty(property);
}

int CVXBmpImage::HasTransparency()
{
    return bitmapImage.HasTransparency();
}

unsigned int CVXBmpImage::IsPixelTransparent(unsigned int x, unsigned int y)
{
    if (!HasTransparency())
    {
        return 0;
    }
    unsigned int bitmapX = static_cast<unsigned int>(bitmapImage.cellWidth) * bitmapImage.column + x;
    unsigned int bitmapY = static_cast<unsigned int>(bitmapImage.cellHeight) * bitmapImage.row + y;
    return bitmapImage.imageKind->GetPixel(bitmapX, bitmapY) == static_cast<unsigned int>(bitmapImage.transparentColor);
}

const char* CVXBmpImage::LoadFromFile(const char* filename, int columns, int rows, int format)
{
    const char* error = bitmapImage.LoadFromFile(filename, columns, rows);
    if (error)
    {
        return error;
    }
    if (bitmapImage.imageKind->pixelFormat != RequiredBitmapPixelFormat)
    {
        return g_invalidCompressionArgumentError;
    }
    imageKind = format;
    if (bitmapImage.imageKind)
    {
        bitmapImage.transparentColor = bitmapImage.imageKind->GetPixel(0, 0);
    }
    bitmapImage.SetOffset(0, 0);
    return nullptr;
}

void CVXBmpImage::DrawToBitmapWithOptions(void* target, int x, int y, void* options)
{
}

void CVXBmpImage::DrawWithOptions(void* target, int x, int y, void* options)
{
    bitmapImage.Draw(target, x, y, MaximumDrawExtent, MaximumDrawExtent, 0, 0);
}

Rect32* CVXRLEImage::GetBounds(Rect32* output)
{
    *output = transparentColor[row * column + ownsBitmap].bounds;
    return output;
}

Rect32* CVXRLEImage::GetFrameBounds(Rect32* output)
{
    *output = bounds;
    return output;
}

const char* CVXRLEImage::SetOffset(int x, int y)
{
    SetOffsetX(x);
    SetOffsetY(y);
    return nullptr;
}

const char* CVXRLEImage::SetOffsetX(unsigned int x)
{
    ownsBitmap = x;
    return nullptr;
}

const char* CVXRLEImage::SetOffsetY(unsigned int y)
{
    column = y;
    return nullptr;
}

unsigned int CVXRLEImage::IsPixelTransparent(unsigned int x, unsigned int y)
{
    const RleImageCell& cell = transparentColor[row * column + ownsBitmap];
    return cell.image->IsTransparent(x - cell.bounds.left, y - cell.bounds.top);
}

const char* LoadRLEImage(const char* filename, CVXImage** output)
{
    const char* error = filename;
    bool useMemoryMap = false;
    if (g_rleMemoryMapReader)
    {
        int length = strlen(filename);
        if (length <= kFilenameExtensionLength)
        {
            return g_fileNotFoundError;
        }
        if (_stricmp(filename + length - strlen(kRleFilenameSuffix), kRleFilenameSuffix) == 0)
        {
            stl::copy(filename, filename + strlen(filename) + 1, g_rleAlternateFilename);
            char* appendPosition = g_rleAlternateFilename + strlen(g_rleAlternateFilename);
            stl::copy(kMemoryMapFilenameSuffix,
                kMemoryMapFilenameSuffix + strlen(kMemoryMapFilenameSuffix) + 1, appendPosition);
            if (g_fileExists(g_rleAlternateFilename))
            {
                useMemoryMap = true;
                filename = g_rleAlternateFilename;
            }
        }
    }
    CFile* file = g_openFile(filename, kReadFileMode, &error);
    if (file)
    {
        error = LoadVXImageFromStream(file, output, useMemoryMap);
        delete file;
    }
    return error;
}

const char* LoadImage(const char* filename, int columns, int rows, int format, CVXImage** output)
{
    if (g_fileExists(filename))
    {
        if (HasExtension(filename, ".bmp"))
        {
            *output = new CVXBmpImage;
            const char* error = (*output)->LoadFromFile(filename, columns, rows, format);
            if (error)
            {
                delete *output;
                *output = nullptr;
            }
            return error;
        }
        if (HasExtension(filename, ".rle"))
        {
            *output = new CVXRLEImage;
            return LoadRLEImage(filename, output);
        }
    }

    char path[kMaxPathLength];
    BuildPath(path, filename, ".rle");
    if (g_fileExists(path))
    {
        return LoadRLEImage(path, output);
    }
    if (g_rleMemoryMapReader)
    {
        strcat(path, ".mmp");
        if (g_fileExists(path))
        {
            BuildPath(path, filename, ".rle");
            return LoadRLEImage(path, output);
        }
        BuildPath(path, filename, ".mmp");
        if (g_fileExists(path))
        {
            strcpy(path, filename);
            return LoadRLEImage(path, output);
        }
    }

    BuildPath(path, filename, ".bmp");
    CVXImage* image = new CVXBmpImage;
    const char* error = image->LoadFromFile(path, columns, rows, format);
    *output = image;
    return error;
}

void InitializeRLEImageSystem()
{
    InitializeRLEBlitters();
    g_effectRleBlitters = {};
    for (unsigned int index = 0; index < kRleTableCount; ++index)
    {
        g_brighteningTables[index] = nullptr;
    }
    g_effectRleBlitters.blendRgb555 = BlendRleSpriteRGB555;
    g_effectRleBlitters.blendPalettedRgb555 = BlendPalettedRleSpriteRGB555;
    for (unsigned int index = 0; index < kRleTableCount; ++index)
    {
        g_blendTables[index] = nullptr;
    }
    g_rleMemoryMapReader = OpenMappedFileAccessor("rle.mmp");
}

void ReleaseRLEImageCaches()
{
    for (unsigned int index = 0; index < kRleTableCount; ++index)
    {
        if (g_brighteningTables[index])
        {
            GetMemoryPool()->Free(g_brighteningTables[index]);
            g_brighteningTables[index] = nullptr;
        }
        if (g_blendTables[index])
        {
            GetMemoryPool()->Free(g_blendTables[index]);
            g_blendTables[index] = nullptr;
        }
    }
}

int InvokeRleMemoryMapWriter(void* buffer, unsigned int count)
{
    return g_rleMemoryMapWriter ? static_cast<int>(g_rleMemoryMapWriter->Read(buffer, count)) : -1;
}

void* InvokeRleMemoryMapReader(int offset)
{
    return g_rleMemoryMapReader ? g_rleMemoryMapReader->GetAddress(offset) : nullptr;
}

// Compiler gap: not proven equal to the original (different: 170 of 269 trials agree. First difference: call #1 to 0041f1a0: stack argument 3 is 0x7 in the original, 0x6 in the rebuilt). The game runs the original machine code for this function.
int BuildRLEMemoryMap()
{
    g_rleMemoryMapWriter = OpenFileReadCursor("rle.mmp");

    DialogFileSearch entry;
    char path[1024];
    for (int directory = 0; directory != 3; ++directory)
    {
        const char* root;
        switch (directory)
        {
        case 0:
            root = "Units/";
            break;
        case 1:
            root = "Buildings/";
            break;
        default:
            root = "MapObjects/";
            break;
        }

        unsigned int prefixLength = StringLength(root);
        if (prefixLength >= kImagePathLimit)
        {
            continue;
        }
        if (prefixLength != 0)
        {
            CopyMemory(path, root, prefixLength);
            if (path[prefixLength - 1] != '/')
            {
                path[prefixLength++] = '/';
            }
        }

        const char* error = g_findFirst(&entry, root);
        while (!error)
        {
            unsigned int nameLength = StringLength(entry.filename);
            if (prefixLength + nameLength + 1 >= kImagePathLimit)
            {
                break;
            }
            CopyMemory(path + prefixLength, entry.filename, nameLength + 1);
            if (RleImageConverter::ConvertImage(path, entry.attributes))
            {
                break;
            }
            if (entry.attributes & kDirectoryAttribute)
            {
                ConvertRleImagesInDirectory(path, 0, true, kAllFileAttributes);
            }
            error = g_findNext(&entry);
        }
        g_findClose(&entry);
    }

    ConvertRleImagesInDirectory("Visuals/", 0, true, kAllFileAttributes);
    delete g_rleMemoryMapWriter;
    g_rleMemoryMapWriter = nullptr;
    return 0;
}

int RleImageConverter::ConvertImage(const char* filename, int attributes)
{
    const int length = static_cast<int>(strlen(filename));
    if (length < kRleExtensionLength || _stricmp(filename + length - kRleExtensionLength, ".rle") != 0)
    {
        return 0;
    }

    CVXImage* image = nullptr;
    if (LoadRLEImage(filename, &image))
    {
        FormatSharedString("RLE conversion failed for %s\n", filename);
        return 0;
    }

    if (!AsRleImage(image))
    {
        FormatSharedString("RLE is not a RLE - %s\n", filename);
        return 0;
    }

    strcpy(g_rleConversionOutputPath, filename);
    strcat(g_rleConversionOutputPath, ".mmp");

    const char* openError;
    CFile* output = g_openFile(g_rleConversionOutputPath, kConversionFileMode, &openError);
    if (output)
    {
        CVXRLEImage* rleImage = AsRleImage(image);
        if (rleImage)
        {
            rleImage->SaveToStream(output, kConversionSaveOption);
        }
        delete output;
    }

    FormatSharedString("processing rle image %s...\n", filename);
    delete image;
    return 0;
}

int CVXRLEImage::EncodeBitmapCells(CBitmap* bitmap, int columns, int rows)
{
    row = columns;
    columnCount = rows;
    transparentColor = static_cast<RleImageCell*>(
        GetMemoryPool()->Allocate(columns * rows * sizeof(RleImageCell)));
    imageKind = kRleEncodedBitmapCells;

    const int cellWidth = bitmap->width / columns;
    const int cellHeight = bitmap->height / rows;
    const unsigned int transparent = bitmap->GetPixel(0, 0);
    LockMemory(bitmap->pixelsHandle);

    for (int columnIndex = 0; columnIndex < columns; ++columnIndex)
    {
        const int left = columnIndex * cellWidth;
        const int right = (columnIndex + 1) * cellWidth;
        int top = 0;
        for (int rowIndex = 0; rowIndex < rows; ++rowIndex, top += cellHeight)
        {
            const int bottom = top + cellHeight;
            Rect32 trimmedBounds(right, bottom, left, top);
            unsigned char* scanline = static_cast<unsigned char*>(
                bitmap->GetPixelAddress(left, cellHeight * rowIndex));
            for (int y = top; y < bottom; ++y)
            {
                unsigned char* pixel = scanline;
                for (int x = left; x < right; ++x)
                {
                    if (!IsTransparentPixelBytewise(pixel, bitmap->bitsPerPixel, transparent))
                    {
                        trimmedBounds.top = stl::min(trimmedBounds.top, y);
                        trimmedBounds.bottom = stl::max(trimmedBounds.bottom, y);
                        trimmedBounds.left = stl::min(trimmedBounds.left, x);
                        trimmedBounds.right = stl::max(trimmedBounds.right, x);
                    }
                    switch (bitmap->pixelFormat)
                    {
                    case kOneBytePixels:
                        ++pixel;
                        break;
                    case kTwoBytePixelsFirst:
                    case kTwoBytePixelsSecond:
                        pixel += 2;
                        break;
                    case kThreeBytePixels:
                        pixel += 3;
                        break;
                    }
                }
                scanline += bitmap->pitch;
            }

            CRunLengthImage* encodedImage = new CRunLengthImage();
            if (HasPixels(trimmedBounds))
            {
                encodedImage->Encode(bitmap, transparent, &trimmedBounds, 1);
            }
            else
            {
                delete encodedImage;
                encodedImage = nullptr;
            }
            RleImageCell& cell = transparentColor[columnIndex + rowIndex * columns];
            cell.image = encodedImage;
            cell.bounds = Rect32(trimmedBounds.left - left, trimmedBounds.top - top,
                trimmedBounds.right - left, trimmedBounds.bottom - top);
        }
    }
    UnlockMemory(bitmap->pixelsHandle);
    return 0;
}

void CVXRLEImage::Clone(CVXImage** output)
{
    CVXRLEImage* copy = new CVXRLEImage;
    *output = copy;
    CopyTo(copy);
}

CVXImage* CVXRLEImage::CopyTo(CObject* destination)
{
    CVXRLEImage* copy = destination
        ? static_cast<CVXRLEImage*>(destination->CastTo(g_cvxRleImageClassName))
        : nullptr;

    copy->imageKind = imageKind;
    copy->row = row;
    copy->columnCount = columnCount;
    copy->ownsBitmap = ownsBitmap;
    copy->column = column;
    copy->bounds.left = bounds.left;
    copy->bounds.top = bounds.top;
    copy->bounds.right = bounds.right;
    copy->bounds.bottom = bounds.bottom;
    copy->palette = palette ? new CPalette(palette) : nullptr;

    if (!transparentColor)
    {
        copy->transparentColor = nullptr;
        return copy;
    }

    copy->transparentColor = static_cast<RleImageCell*>(
        GetMemoryPool()->Allocate(static_cast<unsigned int>(row) * columnCount * sizeof(RleImageCell)));

    for (int index = 0; index < static_cast<int>(static_cast<unsigned int>(row) * columnCount); ++index)
    {
        const RleImageCell& sourceCell = transparentColor[index];
        RleImageCell& targetCell = copy->transparentColor[index];
        targetCell.bounds.left = sourceCell.bounds.left;
        targetCell.bounds.top = sourceCell.bounds.top;
        targetCell.bounds.right = sourceCell.bounds.right;
        targetCell.bounds.bottom = sourceCell.bounds.bottom;
        CRunLengthImage* encodedCopy = CopyEncodedImage(transparentColor[index].image);
        copy->transparentColor[index].image = encodedCopy;
    }
    return copy;
}

void CVXRemapImage::Clone(CVXImage** result)
{
    CVXRemapImage* copy = new CVXRemapImage;
    *result = copy;
    CopyTo(copy);
}

CVXImage* CVXRemapImage::CopyTo(CObject* destination)
{
    CVXRemapImage* copy = destination
        ? static_cast<CVXRemapImage*>(destination->CastTo(g_cvxRemapImageClassName))
        : nullptr;
    copy->mappingColumns = mappingColumns;
    copy->mappingRows = mappingRows;
    copy->offsetX = offsetX;
    copy->offsetY = offsetY;
    sourceImage->Clone(&copy->sourceImage);
    return copy;
}

const char* ConvertRleImagesInDirectory(
    const char* directory, unsigned int unused, int recursive, unsigned int allowedAttributes)
{
    char path[1024];
    DialogFileSearch entry;
    unsigned int prefixLength = StringLength(directory);
    if (prefixLength >= kPathLimit)
    {
        return g_pathTooLongError;
    }
    if (prefixLength)
    {
        CopyMemory(path, directory, prefixLength);
        if (path[prefixLength - 1] != '/')
        {
            path[prefixLength++] = '/';
        }
    }

    const char* status = g_findFirst(&entry, directory);
    while (!status)
    {
        const unsigned int nameLength = StringLength(entry.filename);
        if (prefixLength + nameLength + 1 >= kPathLimit)
        {
            g_findClose(&entry);
            return g_pathTooLongError;
        }

        CopyMemory(path + prefixLength, entry.filename, nameLength + 1);
        if (!(entry.attributes & ~allowedAttributes))
        {
            ConvertRleFileIfApplicable(path);
        }
        if (recursive && (entry.attributes & kDirectoryAttribute))
        {
            ConvertRleImagesInDirectory(path, unused, recursive, allowedAttributes);
        }
        status = g_findNext(&entry);
    }

    g_findClose(&entry);
    return nullptr;
}

const char* __fastcall GetTranslatedStringData(const stl::string& value)
{
    return value.c_str();
}

int CVXPingPongImage::MapColumn(int column)
{
    return column;
}

int CVXRemapImage::GetOffsetX()
{
    return offsetX;
}

unsigned int CVXImage::IsPixelTransparent(unsigned int x, unsigned int y)
{
    return 0;
}
