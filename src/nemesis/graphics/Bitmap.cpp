#include "graphics/Bitmap.h"

#include "base/Algorithms.h"
#include "base/Geometry.h"
#include "base/HandlePool.h"
#include "base/Memory.h"
#include "base/NoiseGenerator.h"
#include "base/Object.h"
#include "base/Strings.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ConversationEditor.h"
#include "engine/ScriptArguments.h"
#include "game/ScriptAI.h"
#include "game/Transportation.h"
#include "graphics/MemoryDC.h"
#include "graphics/Palette.h"
#include "platform/DirectoryEnumerator.h"
#include "resource/CompressedFile.h"
#include "resource/File.h"
#include "resource/HPFileSystem.h"
#include "resource/IndexedHandlePool.h"
#include "resource/NativeFile.h"
#include "world/MapFileCodec.h"
#include "world/RandomMapGenerator.h"

#include "stl/algorithm.h"
#include "stl/map.h"
#include "stl/memory.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
enum
{
    BitmapFormatIndexed8 = 1,
    BitmapFormatRgb555 = 3,
    BitmapFormatBgr24 = 4,
    BitmapFormatBgra32 = 5,
    FileRead = 1,
    FileWrite = 15,
    SeekFromBeginning = 0,
    SeekFromCurrent = 1,
    DitherSide = 8,
    DitherCount = DitherSide * DitherSide,
    DitherCenter = DitherCount / 2,
    DitherInitialStep = DitherCount / 4,
    DitherScaleShift = 6
};

enum BitmapPixelFormat
{
    kIndexed8 = 1,
    kRgb555 = 3,
    kRgb24 = 4,
    kRgba32 = 5,
    kRgb565 = 6
};

struct PolygonScanEdge
{
    int startY;
    int endY;
    float x;
    float step;
};

unsigned short DarkenRgb555(unsigned short pixel)
{
    const unsigned int greenMask = 0x03e0;
    const unsigned int redBlueMask = 0x7c1f;
    const unsigned int brightnessNumerator = 25;
    const unsigned int brightnessShift = 5;
    unsigned int value = static_cast<unsigned int>(static_cast<int>(static_cast<short>(pixel)));
    return static_cast<unsigned short>(
        (((value & greenMask) * brightnessNumerator >> brightnessShift) & greenMask) |
        (((value & redBlueMask) * brightnessNumerator >> brightnessShift) & redBlueMask));
}

#pragma pack(push, 1)
struct InfoBarImageDrawingOptions
{
    TaggedArgumentList arguments = {};
    unsigned char clearedByte = 0;
    unsigned char percentage = 100;
    unsigned int flags = 0;
};
#pragma pack(pop)

const unsigned int RleRepeatFlag = 0x80;
const unsigned int RleCountMask = 0x7f;
constexpr unsigned char kTgaUncompressedTrueColor = 2;
constexpr unsigned char kTgaRleTrueColor = 10;
constexpr unsigned char kTgaPixelBits = 32;
constexpr short kTgaBitmapFormat = 5;
constexpr int kTgaBitmapOrientation = -1;

struct TgaHeader
{
    unsigned char idLength;
    unsigned char colorMapType;
    unsigned char imageType;
    unsigned short colorMapLength;
    unsigned char colorMapEntryBits;
    unsigned short width;
    unsigned short height;
    unsigned char pixelBits;
    unsigned char descriptor;
};

CBitmap* ReportBitmapLoadError(const char* error, const char** errorOut)
{
    if (errorOut)
    {
        *errorOut = error;
    }
    return nullptr;
}

enum
{
    kBitmapRgb555 = 3,
    kBitmapRgb565 = 4
};

bool MatchesBitmapTilePattern(const char* pattern, const char* filename)
{
    const unsigned int patternLength = StringLength(pattern);
    const unsigned int filenameLength = StringLength(filename);
    if (patternLength != filenameLength)
        return false;

    for (unsigned int index = 0; index < patternLength; ++index)
    {
        const char expected = pattern[index];
        const char actual = filename[index];
        if (expected == '?')
            continue;
        if (isalpha(static_cast<signed char>(expected)))
        {
            if (tolower(static_cast<signed char>(actual)) != tolower(static_cast<signed char>(expected)))
                return false;
        }
        else if (expected != actual)
            return false;
    }
    return true;
}

enum Rgb555ChannelMask
{
    kRgb555RedMask = 0x7c00,
    kRgb555GreenMask = 0x03e0,
    kRgb555BlueMask = 0x001f
};

struct Rgb555Accumulation
{
    float red;
    float green;
    float blue;
};

void AccumulateFullRgb555Columns(Rgb555Accumulation& color, const unsigned short* firstRow,
                                        short pitch, short firstColumn, short endColumn,
                                        short firstRowIndex, short lastRowIndex,
                                        float topFraction, float bottomFraction)
{
    const unsigned short* row = firstRow;
    for (int rowIndex = firstRowIndex; static_cast<short>(rowIndex) <= lastRowIndex; ++rowIndex)
    {
        int red = 0;
        int green = 0;
        int blue = 0;
        for (int column = firstColumn; column < endColumn; ++column)
        {
            const unsigned short pixel = row[column];
            red += pixel & kRgb555RedMask;
            green += pixel & kRgb555GreenMask;
            blue += pixel & kRgb555BlueMask;
        }

        float coverage = kUnitFloat;
        bool partial = true;
        if (firstRowIndex == lastRowIndex)
            coverage = bottomFraction - topFraction;
        else if (static_cast<short>(rowIndex) == firstRowIndex)
            coverage = kUnitFloat - topFraction;
        else if (static_cast<short>(rowIndex) == lastRowIndex)
            coverage = bottomFraction;
        else
            partial = false;

        if (partial && coverage < kResampleFullCoverageThreshold)
        {
            color.red += static_cast<float>(red >> 10) * coverage;
            color.green += static_cast<float>(green >> 5) * coverage;
            color.blue += static_cast<float>(blue) * coverage;
        }
        else
        {
            color.red += static_cast<float>(red >> 10);
            color.green += static_cast<float>(green >> 5);
            color.blue += static_cast<float>(blue);
        }
        row = reinterpret_cast<const unsigned short*>(reinterpret_cast<const unsigned char*>(row) + pitch);
    }
}

bool MatchesImageExtension(const char* extension, const char* expected)
{
    return CompareStringsIgnoreAsciiCase(reinterpret_cast<const unsigned char*>(extension),
                                         reinterpret_cast<const unsigned char*>(expected)) == 0;
}

enum
{
    Rgb555ConversionOrientation = 1,
    DitherMatrixElementCount = 64,
    Rgb555DitherAmplitude = 9,
    Rgb555ComponentMask = 31,
    Rgb555HalfMask = 0x3def,
    BitmapTreeDestroyed = 1
};

typedef stl::map<stl::string, SharedBitmap*> SharedBitmapFilenameMap;
typedef stl::map<SharedBitmap*, SharedBitmapFilenameMap::iterator> SharedBitmapReverseMap;

unsigned int ReadBgr24(const unsigned char* pixel)
{
    return pixel[0] | (static_cast<unsigned int>(pixel[1]) << 8) |
        (static_cast<unsigned int>(pixel[2]) << 16);
}

void WriteBgr24(unsigned char* pixel, unsigned int color)
{
    pixel[0] = static_cast<unsigned char>(color);
    pixel[1] = static_cast<unsigned char>(color >> 8);
    pixel[2] = static_cast<unsigned char>(color >> 16);
}

void PurgeReleasedSharedBitmaps()
{
    for (SharedBitmapReverseMap::iterator current = g_sharedBitmapCacheNodes.begin();
         current != g_sharedBitmapCacheNodes.end();)
    {
        SharedBitmapReverseMap::iterator entry = current++;
        SharedBitmap* shared = entry->first;
        if (shared->referenceCount != 0)
            continue;

        SharedBitmapFilenameMap::iterator filename = entry->second;
        delete shared->bitmap;
        delete shared;
        g_sharedBitmapCacheNodes.erase(entry);
        g_sharedBitmapsByFilename.erase(filename);
    }
}

const unsigned short Rgb555DarkenMask = 0x3def;

int PackCoordinateWords(short low, short high)
{
    return static_cast<int>(static_cast<unsigned short>(low) |
        (static_cast<unsigned int>(static_cast<unsigned short>(high)) << 16));
}
}

CBitmap* LoadBitmapFromStream(CFile* stream, const char** errorOut, int headerOnly)
{
    CBitmap* bitmap = nullptr;
    BITMAPINFOHEADER* info = nullptr;
    CPalette* palette = nullptr;
    const char* error = nullptr;
    if (!stream)
    {
        if (errorOut)
            *errorOut = kMissingBitmapStreamError;
        return nullptr;
    }
    BITMAPFILEHEADER fileHeader;
    unsigned int infoSize;
    do
    {
        error = stream->Read(&fileHeader, sizeof(fileHeader), nullptr);
        if (error)
            break;
        if (fileHeader.bfType != 0x424d && fileHeader.bfType != 0x4d42)
        {
            error = g_errorInvalidBitmapSignature;
            break;
        }
        error = stream->Read(&infoSize, sizeof(infoSize), nullptr);
        if (error)
            break;
        info = static_cast<BITMAPINFOHEADER*>(GetMemoryPool()->Allocate(infoSize));
        if (!info)
        {
            error = g_errorOutOfMemory;
            break;
        }
        unsigned int position = stream->GetPosition();
        error = stream->Seek(position - sizeof(infoSize), SeekFromBeginning);
        if (error)
            break;
        error = stream->Read(info, infoSize, nullptr);
        if (error)
            break;
        unsigned int colorCount = (fileHeader.bfOffBits - infoSize - sizeof(fileHeader)) >> 2;
        if (colorCount && !headerOnly)
        {
            if (info->biBitCount != 8)
            {
                error = stream->Seek(colorCount * 4, SeekFromCurrent);
                if (error)
                    break;
            }
            else
            {
                palette = new CPalette;
                error = reinterpret_cast<const char*>(palette->Resize(colorCount));
                if (error)
                    break;
                void* colors = LockMemory(palette->colorsHandle);
                if (colors)
                {
                    error = stream->Read(colors, colorCount * 4, nullptr);
                    UnlockMemory(palette->colorsHandle);
                }
                else
                    error = g_errorHandleLockFailed;
                if (error)
                    break;
            }
        }
        bitmap = new CBitmap;
        short format;
        switch (info->biBitCount)
        {
        case 8: format = BitmapFormatIndexed8; break;
        case 16: format = BitmapFormatRgb555; break;
        case 24: format = BitmapFormatBgr24; break;
        case 32: format = BitmapFormatBgra32; break;
        default:
            error = g_errorUnsupportedBitmapFormat;
            delete palette;
            palette = nullptr;
            break;
        }
        if (error)
            break;
        int height = static_cast<short>(info->biHeight);
        if (height < 0)
            height = -height;
        int orientation = info->biHeight <= 0 ? 1 : -1;
        error = bitmap->Create(static_cast<unsigned short>(info->biWidth), height, format,
                               palette, orientation, 0);
        if (error || headerOnly)
            break;
        void* pixels = LockMemory(bitmap->pixelsHandle);
        if (pixels)
        {
            error = stream->Read(pixels, bitmap->pixelBytes, nullptr);
            UnlockMemory(bitmap->pixelsHandle);
        }
        else
            error = g_errorHandleLockFailed;
    } while (false);
    if (error)
    {
        if (palette && !bitmap)
            delete palette;
        delete bitmap;
        bitmap = nullptr;
    }
    if (info)
        GetMemoryPool()->Free(info);
    if (errorOut)
        *errorOut = error;
    return bitmap;
}

const char* SaveBitmapToStream(CFile* file, CBitmap* bitmap, int mode)
{
    if (!file)
        return kMissingBitmapStreamError;
    if (!bitmap)
        return g_invalidCompressionArgumentError;
    if (static_cast<short>(mode))
        bitmap->SetOrientation(mode);

    CPalette* palette = bitmap->palette;
    BITMAPFILEHEADER fileHeader = {};
    fileHeader.bfType = 0x4d42;
    fileHeader.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER)
                          + (palette ? palette->colorCount * sizeof(RGBQUAD) : 0);
    fileHeader.bfSize = bitmap->pixelBytes + fileHeader.bfOffBits;

    BITMAPINFOHEADER infoHeader = {};
    infoHeader.biSize = sizeof(infoHeader);
    infoHeader.biWidth = bitmap->width;
    infoHeader.biHeight = bitmap->pitch < 0 ? bitmap->height : -bitmap->height;
    infoHeader.biPlanes = 1;
    infoHeader.biBitCount = bitmap->bitsPerPixel;
    infoHeader.biCompression = BI_RGB;
    infoHeader.biClrUsed = palette ? palette->colorCount : 0;
    infoHeader.biClrImportant = infoHeader.biClrUsed;

    const char* error = file->Write(&fileHeader, sizeof(fileHeader), nullptr);
    if (error)
        return error;
    error = file->Write(&infoHeader, sizeof(infoHeader), nullptr);
    if (error)
        return error;
    if (bitmap->palette)
    {
        void* colors = LockMemory(bitmap->palette->colorsHandle);
        if (!colors)
            return g_errorHandleLockFailed;
        error = file->Write(colors, bitmap->palette->colorCount * sizeof(RGBQUAD), nullptr);
        UnlockMemory(bitmap->palette->colorsHandle);
        if (error)
            return error;
    }
    void* pixels = LockMemory(bitmap->pixelsHandle);
    if (!pixels)
        return g_errorHandleLockFailed;
    error = file->Write(pixels, bitmap->pixelBytes, nullptr);
    UnlockMemory(bitmap->pixelsHandle);
    return error;
}

CBitmap* LoadBitmapFromFile(const char* filename, const char** errorOut, int headerOnly)
{
    CFile* file = g_openFile(filename, FileRead, errorOut);
    if (!file)
        return nullptr;
    CBitmap* bitmap = LoadBitmapFromStream(file, errorOut, headerOnly);
    delete file;
    return bitmap;
}

const char* SaveBitmapToFile(const char* filename, CBitmap* bitmap, int mode)
{
    const char* error = filename;
    CFile* file = g_openFile(filename, FileWrite, &error);
    if (file)
    {
        error = SaveBitmapToStream(file, bitmap, mode);
        delete file;
    }
    return error;
}

void BuildDitherMatrix8x8(signed char* buffer, short amplitude)
{
    buffer[0] = 0;
    for (short size = 1, step = DitherInitialStep; size < DitherSide; size *= 2, step >>= 2)
    {
        for (int row = 0; row < size; ++row)
        {
            for (int column = 0; column < size; ++column)
            {
                signed char threshold = buffer[row * DitherSide + column];
                buffer[row * DitherSide + column + size] = static_cast<signed char>(threshold + 3 * step);
                buffer[(row + size) * DitherSide + column] = static_cast<signed char>(threshold + 2 * step);
                buffer[(row + size) * DitherSide + column + size] = static_cast<signed char>(threshold + step);
            }
        }
    }
    for (int index = 0; index < DitherCount; ++index)
        buffer[index] = static_cast<signed char>(((buffer[index] - DitherCenter) * amplitude
                                                 + DitherCenter) >> DitherScaleShift);
}

const char* ConvertBgr24ToRgb555Dithered(const void* source, unsigned short* destination,
    short sourcePitch, short destinationPitch, int width, int height,
    unsigned int transparentColor, const signed char* dither)
{
    if (static_cast<short>(width) <= 0 || static_cast<short>(height) <= 0 || !dither)
        return g_variantSelectionError;
    if (!g_ditherClampTable)
    {
        FillMemory(g_ditherClampLow, 0, 256);
        FillMemory(g_ditherClampHigh, 255, 256);
        g_ditherClampTable = g_ditherClampIdentity;
        for (int index = 0; index < 256; ++index)
            g_ditherClampTable[index] = static_cast<unsigned char>(index);
    }

    const unsigned char* input = static_cast<const unsigned char*>(source);
    short sourceSkip = static_cast<short>(sourcePitch - width * 3);
    short destinationSkip = static_cast<short>(destinationPitch - width * 2);
    int row = static_cast<short>(height - 1);
    do
    {
        const signed char* adjustment = dither + (row & 7) * DitherSide + ((width - 1) & 7);
        int column = width - 1;
        do
        {
            unsigned int sourceColor = input[0] | (input[1] << 8) | (input[2] << 16);
            if (transparentColor == 0xffffffffu || sourceColor != (transparentColor & 0xffffffu))
            {
                const unsigned char* table = g_ditherClampTable + *adjustment;
                unsigned int red = table[input[2]] & 0xf8;
                unsigned int green = table[input[1]] & 0xf8;
                unsigned int blue = table[input[0]] >> 3;
                *destination = static_cast<unsigned short>(blue + ((red << 5) + green) * 4);
            }
            if (column & 7)
                --adjustment;
            else
                adjustment += 7;
            input += 3;
            ++destination;
        } while (static_cast<short>(column--) != 0);
        input += sourceSkip;
        destination = reinterpret_cast<unsigned short*>(
            reinterpret_cast<unsigned char*>(destination) + destinationSkip);
    } while (row-- != 0);
    return nullptr;
}

const char* CBitmap::GetClassName()
{
    return g_bitmapClassName;
}

void* CBitmap::CastTo(const char* className)
{
    if (className == g_bitmapClassName)
        return this;
    return CObject::CastTo(className);
}

CBitmap::CBitmap()
    : pixelsHandle(0), width(0), height(0), bitsPerPixel(0), pitch(0), pixelBytes(0), pixelFormat(0), palette(nullptr)
{
}

CBitmap::CBitmap(const CBitmap& source)
    : pixelsHandle(0), palette(nullptr)
{
    CPalette* copiedPalette = source.palette ? new CPalette(source.palette) : nullptr;
    unsigned int absolutePitch = source.pitch < 0 ? -static_cast<int>(source.pitch) : source.pitch;
    unsigned int extraBytes = source.pixelBytes - absolutePitch * static_cast<int>(source.height);
    const char* error = Create(static_cast<unsigned short>(source.width), source.height, source.pixelFormat,
        copiedPalette, source.pitch < 0 ? -1 : 1, extraBytes);
    if (!error && source.pixelsHandle)
    {
        void* sourcePixels = LockMemory(source.pixelsHandle);
        void* destinationPixels = LockMemory(pixelsHandle);
        CopyMemory(destinationPixels, sourcePixels, pixelBytes);
        UnlockMemory(source.pixelsHandle);
        UnlockMemory(pixelsHandle);
    }
}

const char* CBitmap::Create(short bitmapWidth, short bitmapHeight, short format, CPalette* ownedPalette,
    int orientation, unsigned int extraBytes)
{
    delete palette;
    palette = nullptr;
    if (pixelsHandle)
    {
        FreeMemoryHandle(pixelsHandle);
        pixelsHandle = 0;
    }

    pixelFormat = format;
    width = bitmapWidth;
    height = bitmapHeight;
    palette = ownedPalette;
    switch (format)
    {
    case kIndexed8:
        bitsPerPixel = 8;
        break;
    case kRgb555:
    case kRgb565:
        bitsPerPixel = 16;
        break;
    case kRgb24:
        bitsPerPixel = 24;
        break;
    case kRgba32:
        bitsPerPixel = 32;
        break;
    default:
        return g_errorUnsupportedBitmapFormat;
    }

    const unsigned int rowAlignment = 4;
    unsigned int rowBytes = ((bitsPerPixel >> 3) * static_cast<unsigned int>(bitmapWidth) + rowAlignment - 1)
        & ~(rowAlignment - 1);
    pitch = static_cast<short>(rowBytes * static_cast<unsigned int>(orientation));
    unsigned int absolutePitch = pitch < 0 ? -static_cast<int>(pitch) : pitch;
    pixelBytes = absolutePitch * static_cast<int>(bitmapHeight) + extraBytes;
    pixelsHandle = AllocateMemoryHandle(pixelBytes);
    return pixelsHandle ? nullptr : kBitmapPixelAllocationFailureError;
}

int CBitmap::SetOrientation(short direction)
{
    if (static_cast<int>(direction) * pitch >= 0 || !pixelsHandle)
        return 0;

    LockMemory(pixelsHandle);
    short halfHeight = static_cast<short>(height / 2);
    unsigned char* firstRow = static_cast<unsigned char*>(GetPixelAddress(0, halfHeight - 1));
    unsigned char* secondRow = static_cast<unsigned char*>(GetPixelAddress(0, static_cast<unsigned short>(height - halfHeight)));
    for (unsigned int remaining = halfHeight; remaining != 0; --remaining)
    {
        SwapMemoryRanges(firstRow, secondRow, pitch < 0 ? -static_cast<int>(pitch) : pitch);
        firstRow -= pitch;
        secondRow += pitch;
    }
    UnlockMemory(pixelsHandle);
    pitch = static_cast<short>(-pitch);
    return 0;
}

const char* CBitmap::ConvertRGB555ToRGB565()
{
    if (!pixelsHandle || pixelFormat != kRgb555)
        return g_errorUnsupportedBitmapFormat;

    unsigned short* pixels = static_cast<unsigned short*>(LockMemory(pixelsHandle));
    const unsigned int blueMask = 0x001f;
    const unsigned int redGreenMask = 0xffe0;
    for (unsigned int index = 0; index < pixelBytes / sizeof(unsigned short); ++index)
    {
        unsigned int pixel = pixels[index];
        pixels[index] = static_cast<unsigned short>(((pixel & redGreenMask) << 1) | (pixel & blueMask));
    }
    pixelFormat = kRgb565;
    UnlockMemory(pixelsHandle);
    return nullptr;
}

void* CBitmap::GetPixelAddress(int x, int y)
{
    unsigned char* pixels = static_cast<unsigned char*>(GetLockedMemory(pixelsHandle));
    if (!pixels)
        return nullptr;

    short pixelX = static_cast<short>(x);
    short pixelY = static_cast<short>(y);
    int columnOffset = (bitsPerPixel >> 3) * pixelX;
    if (pitch > 0)
        return pixels + columnOffset + pitch * pixelY;
    return pixels + columnOffset - (height - pixelY - 1) * pitch;
}

unsigned int CBitmap::GetPixel(int x, int y)
{
    const unsigned int invalidPixel = 0xffffffffu;
    short pixelX = static_cast<short>(x);
    short pixelY = static_cast<short>(y);
    if (pixelX < 0 || pixelX >= width || pixelY < 0 || pixelY >= height)
        return invalidPixel;

    unsigned int color = invalidPixel;
    LockMemory(pixelsHandle);
    const unsigned char* pixel = static_cast<const unsigned char*>(GetPixelAddress(x, y));
    switch (bitsPerPixel)
    {
    case 8:
        color = *pixel;
        break;
    case 16:
        color = *reinterpret_cast<const unsigned short*>(pixel);
        break;
    case 24:
        color = (static_cast<unsigned int>(pixel[2]) << 16) |
            (static_cast<unsigned int>(pixel[1]) << 8) | pixel[0];
        break;
    case 32:
        color = *reinterpret_cast<const unsigned int*>(pixel);
        break;
    }
    UnlockMemory(pixelsHandle);
    return color;
}

void CBitmap::SetPixel(int x, int y, unsigned int color)
{
    short pixelX = static_cast<short>(x);
    short pixelY = static_cast<short>(y);
    if (pixelX < 0 || pixelX >= width || pixelY < 0 || pixelY >= height)
        return;

    LockMemory(pixelsHandle);
    unsigned char* pixel = static_cast<unsigned char*>(GetPixelAddress(x, y));
    switch (bitsPerPixel)
    {
    case 8:
        *pixel = static_cast<unsigned char>(color);
        break;
    case 16:
        *reinterpret_cast<unsigned short*>(pixel) = static_cast<unsigned short>(color);
        break;
    case 24:
        pixel[0] = static_cast<unsigned char>(color);
        pixel[1] = static_cast<unsigned char>(color >> 8);
        pixel[2] = static_cast<unsigned char>(color >> 16);
        break;
    case 32:
        *reinterpret_cast<unsigned int*>(pixel) = color;
        break;
    }
    UnlockMemory(pixelsHandle);
}

Rect16* CBitmap::GetBounds(Rect16* bounds)
{
    bounds->left = 0;
    bounds->top = 0;
    bounds->right = static_cast<short>(width - 1);
    bounds->bottom = static_cast<short>(height - 1);
    return bounds;
}

void DownsampleImage2x(CBitmap* source, CBitmap* destination)
{
    for (int y = 0; y < destination->height; ++y)
    {
        const RGBTRIPLE* top = static_cast<RGBTRIPLE*>(source->GetPixelAddress(0, y * 2));
        const RGBTRIPLE* bottom = static_cast<RGBTRIPLE*>(source->GetPixelAddress(0, y * 2 + 1));
        RGBTRIPLE* output = static_cast<RGBTRIPLE*>(destination->GetPixelAddress(0, y));
        for (int x = 0; x < destination->width; ++x)
        {
            unsigned int blue = top[1].rgbtBlue;
            unsigned int green = bottom[0].rgbtGreen + bottom[1].rgbtGreen
                                 + top[1].rgbtGreen + top[0].rgbtGreen;
            unsigned int red = bottom[1].rgbtRed + bottom[0].rgbtRed + top[1].rgbtRed + top[0].rgbtRed;
            blue += bottom[1].rgbtBlue + bottom[0].rgbtBlue + top[0].rgbtBlue;

            output->rgbtGreen = static_cast<unsigned char>(green >> 2);
            output->rgbtRed = static_cast<unsigned char>(red >> 2);
            output->rgbtBlue = static_cast<unsigned char>(blue >> 2);
            ++output;
            top += 2;
            bottom += 2;
        }
    }
}

const char* DecodeRle32(void* destination, unsigned int byteCount, CFile* stream)
{
    unsigned int* output = static_cast<unsigned int*>(destination);
    unsigned int bytesDecoded = 0;
    // Partial reads retain the initial bytes of each packet value.
    unsigned char control;
    memcpy(&control, &stream, sizeof(control));
    unsigned int pixel;
    memcpy(&pixel, &destination, sizeof(pixel));
    while (bytesDecoded < byteCount)
    {
        const char* error = stream->Read(&control, sizeof(control), nullptr);
        if (error)
            return error;

        error = stream->Read(&pixel, sizeof(pixel), nullptr);
        if (error)
            return error;

        *output++ = pixel;
        bytesDecoded += sizeof(pixel);
        const unsigned int count = control & RleCountMask;
        if (control & RleRepeatFlag)
        {
            stl::fill_n(output, count, pixel);
            output += count;
            bytesDecoded += count * sizeof(pixel);
        }
        else
        {
            const unsigned int literalBytes = count * sizeof(pixel);
            error = stream->Read(output, literalBytes, nullptr);
            if (error)
                return error;
            output += count;
            bytesDecoded += literalBytes;
        }
    }
    return nullptr;
}

CBitmap* LoadTgaFromStream(CFile* stream, const char** errorOut)
{
    TgaHeader header;
    unsigned short discarded;
    unsigned char scratch[256];
    const char* error;
    if ((error = stream->Read(&header.idLength, 1, nullptr)) ||
        (error = stream->Read(&header.colorMapType, 1, nullptr)) ||
        (error = stream->Read(&header.imageType, 1, nullptr)) ||
        (error = stream->Read(&discarded, 2, nullptr)) ||
        (error = stream->Read(&header.colorMapLength, 2, nullptr)) ||
        (error = stream->Read(&header.colorMapEntryBits, 1, nullptr)) ||
        (error = stream->Read(&discarded, 2, nullptr)) ||
        (error = stream->Read(&discarded, 2, nullptr)) ||
        (error = stream->Read(&header.width, 2, nullptr)) ||
        (error = stream->Read(&header.height, 2, nullptr)) ||
        (error = stream->Read(&header.pixelBits, 1, nullptr)) ||
        (error = stream->Read(&header.descriptor, 1, nullptr)))
    {
        return ReportBitmapLoadError(error, errorOut);
    }

    bool unsupported = (header.imageType != kTgaUncompressedTrueColor && header.imageType != kTgaRleTrueColor) ||
        header.pixelBits != kTgaPixelBits;
    if (unsupported && errorOut)
    {
        return ReportBitmapLoadError(g_invalidCompressionArgumentError, errorOut);
    }
    if (header.idLength)
    {
        error = stream->Read(scratch, header.idLength, nullptr);
        if (error)
        {
            return ReportBitmapLoadError(error, errorOut);
        }
    }
    if (header.colorMapType)
    {
        unsigned char roundedBits = static_cast<unsigned char>((header.colorMapEntryBits + 7) & ~7);
        int colorMapBytes = (roundedBits >> 3) * header.colorMapLength;
        for (int block = 0; block < colorMapBytes / sizeof(scratch); ++block)
        {
            error = stream->Read(scratch, sizeof(scratch), nullptr);
            if (error)
            {
                return ReportBitmapLoadError(error, errorOut);
            }
        }
        error = stream->Read(scratch, colorMapBytes % sizeof(scratch), nullptr);
        if (error)
        {
            return ReportBitmapLoadError(error, errorOut);
        }
    }

    CBitmap* volatile image = new CBitmap;
    image->Create(static_cast<short>(header.width), static_cast<short>(header.height), kTgaBitmapFormat,
        nullptr, kTgaBitmapOrientation, 0);
    void* pixels = LockMemory(image->pixelsHandle);
    error = header.imageType == kTgaUncompressedTrueColor
        ? stream->Read(pixels, image->pixelBytes, nullptr)
        : DecodeRle32(pixels, image->pixelBytes, stream);
    UnlockMemory(image->pixelsHandle);
    if (error)
    {
        ReportBitmapLoadError(error, errorOut);
        delete image;
        return nullptr;
    }
    return image;
}

CBitmap* LoadTgaFromFile(const char* filename, const char** errorOut)
{
    CFile* file = g_openFile(filename, FileRead, errorOut);
    if (!file)
        return nullptr;
    CBitmap* bitmap = LoadTgaFromStream(file, errorOut);
    delete file;
    return bitmap;
}

void ResampleRgb555Bitmap(CBitmap* destination, Point16 first, Point16 last,
                          CBitmap* source, const Rect16* sourceRect, const Rect16* clip)
{
    if (destination->pixelFormat != kBitmapRgb555 || source->pixelFormat != kBitmapRgb555
        || first.x > last.x || first.y > last.y
        || sourceRect->left > sourceRect->right || sourceRect->top > sourceRect->bottom)
        return;

    float sourceX = static_cast<float>(sourceRect->left) + kResampleCoordinateBias;
    float sourceY = static_cast<float>(sourceRect->top) + kResampleCoordinateBias;
    const float stepX = static_cast<float>(static_cast<short>(sourceRect->right - sourceRect->left + 1))
        / static_cast<int>(static_cast<short>(last.x - first.x + 1));
    const float stepY = static_cast<float>(static_cast<short>(sourceRect->bottom - sourceRect->top + 1))
        / static_cast<int>(static_cast<short>(last.y - first.y + 1));
    const float normalization = kUnitFloat / (stepY * stepX);

    if (first.x < clip->left)
    {
        sourceX += (static_cast<int>(clip->left) - first.x) * stepX;
        first.x = clip->left;
    }
    if (first.y < clip->top)
    {
        sourceY += (static_cast<int>(clip->top) - first.y) * stepY;
        first.y = clip->top;
    }
    if (last.x > clip->right)
        last.x = clip->right;
    if (last.y > clip->bottom)
        last.y = clip->bottom;
    if (first.x > last.x || first.y > last.y)
        return;

    void* sourceLock = LockMemory(source->pixelsHandle);
    void* destinationLock = LockMemory(destination->pixelsHandle);
    if (sourceLock && destinationLock)
    {
        for (; first.y <= last.y; first.y = static_cast<short>(first.y + 1))
        {
            const int firstRowRaw = static_cast<int>(sourceY);
            const short firstRowIndex = static_cast<short>(firstRowRaw);
            const float topFraction = sourceY - firstRowIndex;
            sourceY += stepY;
            short lastRowIndex = static_cast<short>(static_cast<int>(sourceY));
            float bottomFraction;
            if (lastRowIndex < sourceRect->bottom)
                bottomFraction = sourceY - lastRowIndex;
            else
            {
                lastRowIndex = sourceRect->bottom;
                bottomFraction = sourceY - lastRowIndex;
                if (bottomFraction > kUnitFloat)
                    bottomFraction = kUnitFloat;
            }

            unsigned short* sourceRow = static_cast<unsigned short*>(
                source->GetPixelAddress(0, static_cast<short>(firstRowRaw)));
            unsigned short* output = static_cast<unsigned short*>(destination->GetPixelAddress(first.x, first.y));
            short cachedColumn = -1;
            Rgb555Accumulation columnColor;
            Rgb555Accumulation remainder = {kZeroFloat, 0.0f, 0.0f};
            float x = sourceX;

            for (int remaining = static_cast<int>(last.x) - first.x + 1; remaining != 0; --remaining)
            {
                const int firstColumnRaw = static_cast<int>(x);
                const short firstColumn = static_cast<short>(firstColumnRaw);
                const float leftFraction = x - static_cast<int>(firstColumn);
                const float nextX = x + stepX;
                short lastColumn = static_cast<short>(static_cast<int>(nextX));
                float rightFraction;
                if (lastColumn < sourceRect->right)
                    rightFraction = nextX - static_cast<int>(lastColumn);
                else
                {
                    lastColumn = sourceRect->right;
                    rightFraction = nextX - static_cast<int>(lastColumn);
                    if (rightFraction > kUnitFloat)
                        rightFraction = kUnitFloat;
                }

                Rgb555Accumulation color;
                if (leftFraction > kResampleFractionEpsilon || firstColumn == lastColumn)
                {
                    if (cachedColumn != firstColumn)
                    {
                        AccumulateRgb555Column(&columnColor.red, &columnColor.green, &columnColor.blue,
                                               sourceRow + firstColumn, source->pitch, topFraction,
                                               static_cast<float>(lastRowIndex - firstRowIndex) + bottomFraction);
                        cachedColumn = firstColumn;
                        if (leftFraction > kResampleFractionEpsilon)
                        {
                            const float coverage = kUnitFloat - leftFraction;
                            remainder.red = coverage * columnColor.red;
                            remainder.green = coverage * columnColor.green;
                            remainder.blue = coverage * columnColor.blue;
                        }
                        else
                            remainder = columnColor;
                    }

                    if (firstColumn == lastColumn)
                    {
                        color.red = columnColor.red * stepX;
                        color.green = columnColor.green * stepX;
                        color.blue = columnColor.blue * stepX;
                        remainder.red -= color.red;
                        remainder.green -= color.green;
                        remainder.blue -= color.blue;
                    }
                    else
                    {
                        color = remainder;
                        remainder = {kZeroFloat, 0.0f, 0.0f};
                    }
                }
                else
                {
                    color = remainder;
                    remainder = {kZeroFloat, 0.0f, 0.0f};
                }

                const short firstFullColumn = static_cast<short>(
                    firstColumnRaw + (leftFraction > kResampleFractionEpsilon));
                if (firstFullColumn < lastColumn)
                {
                    AccumulateFullRgb555Columns(color, sourceRow, source->pitch, firstFullColumn, lastColumn,
                                                firstRowIndex, lastRowIndex, topFraction, bottomFraction);
                }

                if (rightFraction > kResampleFractionEpsilon && firstColumn != lastColumn)
                {
                    AccumulateRgb555Column(&columnColor.red, &columnColor.green, &columnColor.blue,
                                           sourceRow + lastColumn, source->pitch, topFraction,
                                           static_cast<float>(lastRowIndex - firstRowIndex) + bottomFraction);
                    const float red = columnColor.red * rightFraction;
                    const float green = columnColor.green * rightFraction;
                    const float blue = columnColor.blue * rightFraction;
                    cachedColumn = lastColumn;
                    color.red += red;
                    color.green += green;
                    color.blue += blue;
                    remainder.red = columnColor.red - red;
                    remainder.green = columnColor.green - green;
                    remainder.blue = columnColor.blue - blue;
                }

                const int red = static_cast<int>(color.red * normalization + kHalfUnit);
                const int green = static_cast<int>(color.green * normalization + kHalfUnit);
                const int blue = static_cast<int>(color.blue * normalization + kHalfUnit);
                *output++ = static_cast<unsigned short>(
                    (((static_cast<unsigned int>(static_cast<unsigned short>(red)) << 5) + green) * 32) + blue);
                x = nextX;
            }
            sourceLock = sourceRow;
            destinationLock = output;
        }
    }

    if (sourceLock)
        UnlockMemory(source->pixelsHandle);
    if (destinationLock)
        UnlockMemory(destination->pixelsHandle);
}

void EnumerateBitmapTileGrid(int* columnCount, int* rowCount, unsigned short* rowIds,
                             const char* directory, const char* prefix)
{
    DialogFileSearch search;
    char digits[52];
    char pattern[2048];
    char filename[2048];
    char path[2048];
    *rowCount = 0;
    *columnCount = 0;
    CopyString(pattern, prefix);
    AppendString(pattern, "1x????");
    AppendString(pattern, ".bmp");
    if (g_findFirst(&search, directory))
        return;

    for (;;)
    {
        filename[0] = 0;
        CopyString(filename, search.filename);
        const bool matches = MatchesBitmapTilePattern(pattern, filename);
        if (matches)
        {
            const unsigned int length = StringLength(search.filename);
            CopyMemory(digits, search.filename + length - 8, 4);
            digits[4] = 0;
            rowIds[*rowCount] = static_cast<unsigned short>(atoi(digits));
            ++*rowCount;
        }
        if (g_findNext(&search))
        {
            if (!matches && *rowCount == 0)
                return;
            break;
        }
    }

    *columnCount = 1;
    while (*rowCount != 0)
    {
        _itoa(*columnCount + 1, digits, 10);
        CopyString(pattern, prefix);
        AppendString(pattern, digits);
        AppendString(pattern, "x????");
        AppendString(pattern, ".bmp");
        const char* status = g_findFirst(&search, directory);
        bool found = false;
        while (!status)
        {
            filename[0] = 0;
            CopyString(filename, search.filename);
            if (MatchesBitmapTilePattern(pattern, filename))
            {
                found = true;
                break;
            }
            status = g_findNext(&search);
        }
        if (!found)
            break;

        ++*columnCount;
        for (int row = 0; row < *rowCount; ++row)
        {
            CopyString(path, directory);
            AppendString(path, kDirectorySlashSuffix);
            AppendString(path, prefix);
            _itoa(*columnCount, digits, 10);
            AppendString(path, digits);
            AppendString(path, kCoordinateXText);
            const unsigned int numberStart = StringLength(path);
            AppendString(path, "0000");
            AppendString(path, ".bmp");
            _itoa(rowIds[row], digits, 10);
            const unsigned int digitCount = StringLength(digits);
            MoveMemory(path + numberStart + 4 - digitCount, digits, digitCount);
            if (!g_fileExists(path))
            {
                --*rowCount;
                rowIds[row] = rowIds[*rowCount];
                --row;
            }
        }
    }
    for (int firstRow = 0; firstRow < *rowCount - 1; ++firstRow)
    {
        for (int secondRow = firstRow + 1; secondRow < *rowCount; ++secondRow)
        {
            if (rowIds[firstRow] > rowIds[secondRow])
                stl::swap(rowIds[firstRow], rowIds[secondRow]);
        }
    }
}

void FindCommonImageFilenamePrefix(const char* directory, char* prefix)
{
    DialogFileSearch search;
    *prefix = 0;
    const char* status = g_findFirst(&search, directory);
    bool firstImage = true;
    while (!status)
    {
        const unsigned int length = StringLength(search.filename);
        const char* extension = search.filename + length - 4;
        if (!MatchesImageExtension(extension, ".tga") && !MatchesImageExtension(extension, ".bmp"))
        {
            status = g_findNext(&search);
            continue;
        }

        if (firstImage)
        {
            CopyString(prefix, search.filename);
            firstImage = false;
        }
        for (unsigned int index = 0; index < length; ++index)
        {
            const int prefixCharacter = static_cast<signed char>(prefix[index]);
            const int nameCharacter = static_cast<signed char>(search.filename[index]);
            const bool alphabetic = isalpha(prefixCharacter) != 0;
            const bool different = alphabetic
                ? tolower(nameCharacter) != tolower(prefixCharacter)
                : prefix[index] != search.filename[index];
            if (different || (!alphabetic && prefix[index] != ' '))
            {
                prefix[index] = 0;
                break;
            }
        }
        if (!*prefix)
            return;
        status = g_findNext(&search);
    }
}

CBitmap* LoadTiledBitmap(int* columns, int* rows, const char* directory, char* prefix)
{
    char tilePrefix[2048];
    if (*prefix)
        CopyString(tilePrefix, prefix);
    else
    {
        FindCommonImageFilenamePrefix(directory, tilePrefix);
        if (!*tilePrefix)
            return nullptr;
        CopyString(prefix, tilePrefix);
    }

    unsigned short rowIds[128];
    *rows = 0;
    *columns = 0;
    EnumerateBitmapTileGrid(columns, rows, rowIds, directory, tilePrefix);
    if (static_cast<unsigned int>(*columns) * static_cast<unsigned int>(*rows) == 0)
        return nullptr;

    char samplePath[2048];
    sprintf(samplePath, "%s/%s1x%04d.tga", directory, tilePrefix, static_cast<unsigned int>(rowIds[0]));
    CBitmap* sample = LoadTgaFromFile(samplePath, nullptr);
    bool useTga = true;
    if (!sample)
    {
        useTga = false;
        sprintf(samplePath, "%s/%s1x%04d.bmp", directory, tilePrefix, static_cast<unsigned int>(rowIds[0]));
        sample = LoadBitmapFromFile(samplePath, nullptr, 0);
    }

    const int tileHeight = sample->height;
    const int tileWidth = sample->width;
    delete sample;

    CBitmap* combined = new CBitmap;
    combined->Create(static_cast<unsigned short>(static_cast<unsigned short>(*columns) * tileWidth),
                     static_cast<short>(static_cast<unsigned short>(*rows) * tileHeight),
                     kBitmapRgb565, nullptr, -1, 0);
    CMemoryDC* painter = new CMemoryDC(combined);

    char path[2048];
    char number[52];
    for (int column = 0; column < *columns; ++column)
    {
        sprintf(path, "%s/%s%dx", directory, tilePrefix, column + 1);
        char* rowDigits = path + StringLength(path);
        AppendString(rowDigits, useTga ? "0000.tga" : "0000.bmp");

        for (int row = 0; row < *rows; ++row)
        {
            _itoa(rowIds[row], number, 10);
            const int digitCount = StringLength(number);
            MoveMemory(rowDigits + 4 - digitCount, number, digitCount);

            CBitmap* tile = useTga
                ? LoadTgaFromFile(path, nullptr)
                : LoadBitmapFromFile(path, nullptr, 0);
            if (!tile || tile->width != tileWidth || tile->height != tileHeight
                || tile->pixelFormat != kBitmapRgb565)
            {
                delete tile;
                delete painter;
                delete combined;
                return nullptr;
            }

            painter->DrawBitmapRegion(tile, column * tileWidth, row * tileHeight,
                                      tileWidth, tileHeight, 0, 0, static_cast<unsigned int>(-1), 0);
            delete tile;
        }
    }
    delete painter;
    return combined;
}

void Move16BitSurfaceRectangle(CBitmap* surface, int sourceX, int sourceY,
                               int destinationX, int destinationY, unsigned int width, unsigned int rows)
{
    unsigned char* pixels = static_cast<unsigned char*>(LockMemory(surface->pixelsHandle));
    if (!pixels)
        return;

    short rowStride = surface->pitch;
    unsigned char* sourceRow;
    unsigned char* destinationRow;
    const unsigned int bytesPerRow = width * sizeof(unsigned short);
    const bool copyBackward = destinationY > sourceY || (destinationY == sourceY && destinationX > sourceX);

    if (copyBackward)
    {
        if (rowStride > 0)
        {
            destinationRow = pixels + (static_cast<unsigned int>(destinationY) + rows - 1) * rowStride
                + static_cast<unsigned int>(destinationX) * sizeof(unsigned short);
            sourceRow = pixels + (static_cast<unsigned int>(sourceY) + rows - 1) * rowStride
                + static_cast<unsigned int>(sourceX) * sizeof(unsigned short);
        }
        else
        {
            destinationRow = pixels + static_cast<unsigned int>(destinationX) * sizeof(unsigned short)
                - (static_cast<unsigned int>(surface->height) - destinationY - rows) * rowStride;
            sourceRow = pixels + static_cast<unsigned int>(destinationX) * sizeof(unsigned short)
                - (static_cast<unsigned int>(surface->height) - sourceY - rows) * rowStride;
        }
        rowStride = static_cast<short>(-rowStride);
    }
    else if (rowStride > 0)
    {
        destinationRow = pixels + static_cast<unsigned int>(destinationY) * rowStride
            + static_cast<unsigned int>(destinationX) * sizeof(unsigned short);
        sourceRow = pixels + static_cast<unsigned int>(sourceY) * rowStride
            + static_cast<unsigned int>(sourceX) * sizeof(unsigned short);
    }
    else
    {
        destinationRow = pixels + static_cast<unsigned int>(destinationX) * sizeof(unsigned short)
            - (static_cast<unsigned int>(surface->height) - destinationY - 1) * rowStride;
        sourceRow = pixels + static_cast<unsigned int>(sourceX) * sizeof(unsigned short)
            - (static_cast<unsigned int>(surface->height) - sourceY - 1) * rowStride;
    }

    for (; rows != 0; --rows)
    {
        memmove(destinationRow, sourceRow, bytesPerRow);
        destinationRow += rowStride;
        sourceRow += rowStride;
    }
    UnlockMemory(surface->pixelsHandle);
}

const char* ConvertBitmapToRgb555(CBitmap* source, CBitmap** destination, int useDithering)
{
    *destination = new CBitmap;
    (*destination)->Create(static_cast<unsigned short>(source->width), source->height, BitmapFormatRgb555,
        nullptr, Rgb555ConversionOrientation, 0);
    LockMemory(source->pixelsHandle);
    LockMemory((*destination)->pixelsHandle);

    if (useDithering)
    {
        signed char dither[DitherMatrixElementCount];
        BuildDitherMatrix8x8(dither, Rgb555DitherAmplitude);
        const void* input = source->GetPixelAddress(0, 0);
        unsigned short* output = static_cast<unsigned short*>((*destination)->GetPixelAddress(0, 0));
        ConvertBgr24ToRgb555Dithered(input, output, source->pitch, (*destination)->pitch,
            static_cast<unsigned short>((*destination)->width),
            static_cast<unsigned short>((*destination)->height), ~0u, dither, 0, 0);
    }
    else
    {
        for (int row = 0; row < source->height; ++row)
        {
            const unsigned char* input = static_cast<unsigned char*>(source->GetPixelAddress(0, row));
            unsigned short* output = static_cast<unsigned short*>((*destination)->GetPixelAddress(0, row));
            for (int column = 0; column < source->width; ++column)
            {
                *output++ = static_cast<unsigned short>(
                    ((input[2] >> 3) << 10) | ((input[1] >> 3) << 5) | (input[0] >> 3));
                input += 3;
            }
        }
    }

    UnlockMemory(source->pixelsHandle);
    UnlockMemory((*destination)->pixelsHandle);
    return nullptr;
}

CBitmap* LoadRgb555Bitmap(const char* filename, const char** error)
{
    CBitmap* source = LoadBitmapFromFile(filename, error, 0);
    if (*error)
        return nullptr;
    if (source->pixelFormat == BitmapFormatRgb555)
        return source;
    if (source->pixelFormat != BitmapFormatBgr24)
        return nullptr;

    CBitmap* converted;
    *error = ConvertBitmapToRgb555(source, &converted, 1);
    return *error ? nullptr : converted;
}

int ApplyColorMask24(CBitmap* destination, CBitmap* mask,
    unsigned int replacementColor, unsigned int alternateColor)
{
    LockMemory(destination->pixelsHandle);
    LockMemory(mask->pixelsHandle);
    for (short row = 0; row < destination->height; ++row)
    {
        unsigned char* output = static_cast<unsigned char*>(destination->GetPixelAddress(0, row));
        const unsigned char* input = static_cast<unsigned char*>(mask->GetPixelAddress(0, row));
        for (short column = 0; column < destination->width; ++column)
        {
            unsigned int color = ReadBgr24(output);
            unsigned int maskColor = ReadBgr24(input);
            if (maskColor == replacementColor || maskColor == alternateColor)
                color = replacementColor;
            WriteBgr24(output, color);
            output += 3;
            input += 3;
        }
    }
    UnlockMemory(destination->pixelsHandle);
    UnlockMemory(mask->pixelsHandle);
    return 0;
}

int ReplaceColorsExcept24(CBitmap* bitmap, unsigned int replacementColor, unsigned int preservedColor)
{
    LockMemory(bitmap->pixelsHandle);
    for (int row = 0; static_cast<short>(row) < bitmap->height; ++row)
    {
        unsigned char* pixel = static_cast<unsigned char*>(bitmap->GetPixelAddress(0, row));
        for (int column = 0; static_cast<short>(column) < bitmap->width; ++column)
        {
            unsigned int color = ReadBgr24(pixel);
            if (color != preservedColor)
                color = replacementColor;
            WriteBgr24(pixel, color);
            pixel += 3;
        }
    }
    UnlockMemory(bitmap->pixelsHandle);
    return 0;
}

void DarkenRectangle(CDC* drawingObject, Point16 topLeft, Point16 bottomRight)
{
    CBitmap* bitmap = drawingObject->GetBackingBitmap();
    if (!bitmap)
        return;

    short width = static_cast<short>(bottomRight.x - topLeft.x + 1);
    short height = static_cast<short>(bottomRight.y - topLeft.y + 1);
    if (height <= 0 || width <= 0)
        return;

    LockMemory(bitmap->pixelsHandle);
    topLeft.x = static_cast<short>(topLeft.x + drawingObject->originX);
    topLeft.y = static_cast<short>(topLeft.y + drawingObject->originY);
    for (int row = 0; static_cast<short>(row) < height; ++row)
    {
        int pixelX = PackCoordinateWords(topLeft.x, topLeft.y);
        int pixelY = static_cast<int>(
            static_cast<unsigned int>(PackCoordinateWords(topLeft.y, bottomRight.x)) + row);
        unsigned short* pixel = static_cast<unsigned short*>(bitmap->GetPixelAddress(pixelX, pixelY));
        for (int column = 0; column < width; ++column)
        {
            *pixel = static_cast<unsigned short>((*pixel >> 1) & Rgb555DarkenMask);
            ++pixel;
        }
    }
    UnlockMemory(bitmap->pixelsHandle);
}

unsigned int CalculateBitmapAverageColor(CBitmap* bitmap)
{
    unsigned int redSum = 0;
    unsigned int greenSum = 0;
    unsigned int blueSum = 0;
    LockMemory(bitmap->pixelsHandle);
    for (int row = 0; row < bitmap->height; ++row)
    {
        const unsigned short* pixel = static_cast<unsigned short*>(bitmap->GetPixelAddress(0, row));
        for (int column = 0; column < bitmap->width; ++column)
        {
            unsigned int color = *pixel++;
            redSum += (color >> 10) & Rgb555ComponentMask;
            greenSum += (color >> 5) & Rgb555ComponentMask;
            blueSum += color & Rgb555ComponentMask;
        }
    }
    UnlockMemory(bitmap->pixelsHandle);

    int pixelCount = bitmap->width * bitmap->height;
    unsigned int red = static_cast<int>(redSum) / pixelCount;
    unsigned int green = static_cast<int>(greenSum) / pixelCount;
    unsigned int blue = static_cast<int>(blueSum) / pixelCount;
    unsigned int packed = (((red << 5) | green) << 5) | blue;
    return (blue & 0xffff0000u) | static_cast<unsigned short>(packed);
}

void InitializeSharedBitmapFilenameTree()
{
    new (&g_sharedBitmapsByFilename) SharedBitmapFilenameMap;
    atexit(DestroySharedBitmapFilenameTreeOnce);
}

void DestroySharedBitmapFilenameTreeOnce()
{
    if (g_sharedBitmapFilenameTreeDestructionFlags & BitmapTreeDestroyed)
        return;
    g_sharedBitmapFilenameTreeDestructionFlags |= BitmapTreeDestroyed;
    g_sharedBitmapsByFilename.~SharedBitmapFilenameMap();
}

void InitializeSharedBitmapReverseTree()
{
    new (&g_sharedBitmapCacheNodes) SharedBitmapReverseMap;
    atexit(DestroySharedBitmapReverseTreeOnce);
}

void DestroySharedBitmapReverseTreeOnce()
{
    if (g_sharedBitmapReverseTreeDestructionFlags & BitmapTreeDestroyed)
        return;
    g_sharedBitmapReverseTreeDestructionFlags |= BitmapTreeDestroyed;
    g_sharedBitmapCacheNodes.~SharedBitmapReverseMap();
}

void SharedBitmap::ForwardDrawToTarget(CDC* target, unsigned int destinationX, unsigned int destinationY,
    unsigned int copyWidth, unsigned int copyHeight, unsigned int sourceX, unsigned int sourceY,
    unsigned int options, unsigned int transparentColor)
{
    target->DrawBitmapRegion(bitmap, destinationX, destinationY, copyWidth, copyHeight, sourceX, sourceY,
        options, transparentColor);
}

CBitmap* SharedBitmap::GetBitmap()
{
    return bitmap;
}

Rect32* SharedBitmap::GetBounds(Rect32* output)
{
    Rect16 bounds;
    bitmap->GetBounds(&bounds);
    output->left = bounds.left;
    output->top = bounds.top;
    output->right = bounds.right;
    output->bottom = bounds.bottom;
    return output;
}

void SharedBitmap::AddReference()
{
    ++referenceCount;
}

SharedBitmap* AcquireSharedBitmap(const char* filename, const char** error)
{
    const char* localError = nullptr;
    const char** errorOut = error ? error : &localError;
    *errorOut = nullptr;
    if (!*filename)
    {
        *errorOut = g_fileNotFoundError;
        return nullptr;
    }

    SharedBitmapFilenameMap::iterator found = g_sharedBitmapsByFilename.find(stl::string(filename));
    if (found != g_sharedBitmapsByFilename.end())
    {
        ++found->second->referenceCount;
        return found->second;
    }

    CBitmap* bitmap = LoadBitmapFromFile(filename, errorOut, 0);
    if (*errorOut)
        return nullptr;

    SharedBitmap* shared = new SharedBitmap(bitmap);
    SharedBitmapFilenameMap::iterator entry;
    {
        stl::string name(filename);
        SharedBitmapFilenameMap::value_type value(name, shared);
        entry = g_sharedBitmapsByFilename.insert(value).first;
    }
    g_sharedBitmapCacheNodes.insert(stl::make_pair(shared, entry));
    return shared;
}

void ReleaseSharedBitmap(SharedBitmap* bitmap)
{
    if (!bitmap || g_sharedBitmapCacheNodes.find(bitmap) == g_sharedBitmapCacheNodes.end())
        return;
    if (--bitmap->referenceCount != 0)
        return;
    if (++g_sharedBitmapUnusedReleaseCount <= g_sharedBitmapPurgeThreshold)
        return;

    g_sharedBitmapUnusedReleaseCount = 0;
    PurgeReleasedSharedBitmaps();
}

void PurgeUnusedSharedBitmaps()
{
    for (SharedBitmapReverseMap::iterator current = g_sharedBitmapCacheNodes.begin();
         current != g_sharedBitmapCacheNodes.end();)
    {
        SharedBitmapReverseMap::iterator entry = current++;
        SharedBitmap* shared = entry->first;
        if (!shared || shared->referenceCount != 0)
            continue;

        g_sharedBitmapsByFilename.erase(entry->second);
        g_sharedBitmapCacheNodes.erase(entry);
        delete shared->bitmap;
        delete shared;
    }
}

void DarkenClippedPolygon(const stl::vector<Point32>* polygon, const Rect32* clip, BitmapDrawTarget* target)
{
    stl::vector<PolygonScanEdge> edges;
    for (unsigned int index = 0, previous = polygon->size() - 1; index < polygon->size(); previous = index++)
    {
        const Point32& first = (*polygon)[previous];
        const Point32& second = (*polygon)[index];
        if (first.y == second.y)
            continue;

        const Point32& upper = first.y < second.y ? first : second;
        const Point32& lower = first.y < second.y ? second : first;
        PolygonScanEdge edge;
        edge.startY = upper.y;
        edge.endY = lower.y;
        edge.x = static_cast<float>(upper.x);
        edge.step = static_cast<float>(lower.x - upper.x) / (lower.y - upper.y);
        edges.push_back(edge);
    }
    if (edges.empty())
        return;

    stl::sort(edges.begin(), edges.end(), [](const PolygonScanEdge& first, const PolygonScanEdge& second)
    {
        return first.startY < second.startY;
    });

    unsigned int active = 0;
    unsigned int pending = 1;
    for (int y = edges.front().startY; active != edges.size(); )
    {
        if (y > clip->bottom)
            break;

        while (pending != edges.size() && edges[pending].startY == y)
            ++pending;

        stl::sort(edges.begin() + active, edges.begin() + pending,
            [](const PolygonScanEdge& first, const PolygonScanEdge& second)
            {
                return first.x < second.x;
            });

        if (y >= clip->top)
        {
            for (unsigned int leftIndex = active; leftIndex + 1 < pending; leftIndex += 2)
            {
                int left = static_cast<int>(edges[leftIndex].x);
                int right = static_cast<int>(edges[leftIndex + 1].x);
                if (left < clip->left)
                    left = clip->left;
                if (right > clip->right)
                    right = clip->right;
                if (left > right)
                    continue;

                unsigned short* pixel = static_cast<unsigned short*>(target->bitmap->GetPixelAddress(
                    static_cast<short>(target->context->originX + left),
                    static_cast<short>(target->context->originY + y)));
                for (int remaining = right - left + 1; remaining != 0; --remaining, ++pixel)
                    *pixel = DarkenRgb555(*pixel);
            }
        }

        ++y;
        for (unsigned int index = active; index != pending; ++index)
        {
            if (edges[index].endY == y)
            {
                stl::swap(edges[active], edges[index]);
                ++active;
            }
            else
            {
                edges[index].x += edges[index].step;
            }
        }
    }
}
