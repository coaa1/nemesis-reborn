#include "graphics/Font.h"

#include "base/Geometry.h"
#include "base/HandlePool.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "engine/ScriptRegistry.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "graphics/Palette.h"
#include "graphics/TextImage.h"
#include "resource/File.h"
#include "resource/IndexedResourceReader.h"
#include "world/PackedByteGrid.h"

#include "stl/algorithm.h"

namespace
{
constexpr int kTextConversionCapacity = 2048;
constexpr int kTextWidthInset = 4;
constexpr unsigned int kMissingBitmapColor = 0xffffffffu;
constexpr int kDefaultBitmapSaveMode = -1;
constexpr int kNoBitmapToSave = -1;
constexpr int kBitmapLoadFailure = 1;

int ConvertLayoutText(const unsigned char* text, int length, unsigned short* wideText)
{
    if (length == -1)
        length = CountUtf8Characters(text);
    DecodeUtf8ToUcs2(wideText, kTextConversionCapacity, text, length);
    return length;
}

void SetBitmapFontDescription(CBMPFont& font, const BitmapFontDescription& description)
{
    stl::copy(description.serializedName, description.serializedName + sizeof(description.serializedName), font.serializedName);
    font.height = description.height;
    font.glyphWidth = description.glyphWidth;
    stl::copy(description.glyphSizeExtension, description.glyphSizeExtension + sizeof(description.glyphSizeExtension), font.glyphSizeExtension);
    font.lineSpacing = description.lineSpacing;
    stl::copy(description.lineSpacingExtension, description.lineSpacingExtension + sizeof(description.lineSpacingExtension), font.lineSpacingExtension);
    font.characterOverlap = description.characterOverlap;
    font.glyphCount = description.glyphCount;
    stl::copy(description.characterWidths, description.characterWidths + sizeof(description.characterWidths), font.characterWidths);
    stl::copy(description.glyphTablePrefix, description.glyphTablePrefix + sizeof(description.glyphTablePrefix), font.glyphTablePrefix);
    stl::copy(description.bitmapGlyphTable, description.bitmapGlyphTable + sizeof(description.bitmapGlyphTable), font.bitmapGlyphTable);
}

int GetCharacterAdvance(const CFont& font, unsigned char character)
{
    return font.characterWidths[character] - font.characterOverlap;
}

const int NullTerminatedText = -1;
const unsigned short PalettedPixelFormat = 1;
const int MaximumTextColors = 256;
const unsigned short IdeographicSpace = 0x3000;

bool IsSpace(unsigned short character)
{
    return character == ' ' || character == IdeographicSpace;
}

const int kNoTextColor = -1;
const unsigned short kTextNewline = 10;

void FillTextBackground(CDC* surface, int x, short y, const int* positions, int count,
                               int lineHeight, int background)
{
    Rect16 rectangle;
    rectangle.left = static_cast<short>(x + static_cast<unsigned short>(positions[0]));
    rectangle.top = y;
    rectangle.right = static_cast<short>(rectangle.left +
        static_cast<short>(static_cast<short>(positions[count]) - static_cast<unsigned short>(positions[0])) - 1);
    rectangle.bottom = static_cast<short>(y + lineHeight - 1);
    surface->FillRect(&rectangle, background);
}

struct DualFontTextWorkspace
{
    explicit DualFontTextWorkspace(int capacity)
        : storage(new unsigned char[capacity * (sizeof(int) + sizeof(unsigned short))]()),
          positions(reinterpret_cast<int*>(storage)),
          glyphs(reinterpret_cast<unsigned short*>(positions + capacity))
    {
    }

    ~DualFontTextWorkspace()
    {
        delete[] storage;
    }

    unsigned char* storage;
    int* positions;
    unsigned short* glyphs;
};

enum
{
    ColorIndexCount = 256
};

unsigned char GetGlyphIndex(const CBMPFont& font, unsigned char character)
{
    return character < 4 ? font.glyphTablePrefix[character] : font.bitmapGlyphTable[character - 4];
}

void StoreTextColors(CPalette& palette, CMemoryDC& renderer,
                           const unsigned int* colors, unsigned int colorCount)
{
    unsigned int* mappedColors = palette.colorsHandle
        ? static_cast<unsigned int*>(LockMemory(palette.colorsHandle)) : nullptr;
    unsigned short* mappedIndices = palette.rgb555ColorsHandle
        ? static_cast<unsigned short*>(LockMemory(palette.rgb555ColorsHandle)) : nullptr;
    for (unsigned int index = 0; index < colorCount; ++index)
    {
        unsigned int converted;
        renderer.SurfaceToLocal(colors + index, &converted);
        if (mappedIndices)
            mappedIndices[index + 1] = static_cast<unsigned short>(colors[index]);
        if (mappedColors)
            mappedColors[index + 1] = converted;
    }
    if (palette.colorsHandle)
        UnlockMemory(palette.colorsHandle);
    if (palette.rgb555ColorsHandle)
        UnlockMemory(palette.rgb555ColorsHandle);
}

enum FontPixelFormat
{
    FontIndexed8 = 1,
    FontUnsupported16 = 2,
    FontRGB555 = 3,
    FontRGB24 = 4,
    FontRGB32 = 5,
    FontRGB565 = 6
};

struct SFontFileSignature
{
    unsigned char bytes[sizeof(g_sFontFileSignature)];
    unsigned char terminator;
};

const unsigned int kGlyphReturnUpperMask = 0xffff0000u;
const unsigned int kGlyphPacketRunMask = 0x0f;
const unsigned int kGlyphPacketSkipShift = 4;
const unsigned int kBitsPerByte = 8;

void WriteGlyphPixel(unsigned char* destination, unsigned int color, int pixelBytes)
{
    for (int channel = 0; channel < pixelBytes; ++channel)
        destination[channel] = static_cast<unsigned char>(color >> (channel * kBitsPerByte));
}

void CopyFontDescription(CSFont& font, const BitmapFontDescription& description)
{
    stl::copy(description.serializedName, description.serializedName + sizeof(description.serializedName), font.serializedName);
    font.height = description.height;
    font.glyphWidth = description.glyphWidth;
    stl::copy(description.glyphSizeExtension, description.glyphSizeExtension + sizeof(description.glyphSizeExtension), font.glyphSizeExtension);
    font.lineSpacing = description.lineSpacing;
    stl::copy(description.lineSpacingExtension, description.lineSpacingExtension + sizeof(description.lineSpacingExtension), font.lineSpacingExtension);
    font.characterOverlap = description.characterOverlap;
    font.glyphCount = description.glyphCount;
    stl::copy(description.characterWidths, description.characterWidths + sizeof(description.characterWidths), font.characterWidths);
    stl::copy(description.glyphTablePrefix, description.glyphTablePrefix + sizeof(description.glyphTablePrefix), font.glyphTablePrefix);
    stl::copy(description.bitmapGlyphTable, description.bitmapGlyphTable + sizeof(description.bitmapGlyphTable), font.bitmapGlyphTable);
}

constexpr unsigned int GlyphAdvanceUpperMask = 0xffff0000u;

void DrawFontGlyphs(CSFont& font, CMemoryDC& dc, CBitmap& bitmap,
                          unsigned int x, unsigned int y, const unsigned char* text, int length)
{
    LockMemory(bitmap.pixelsHandle);
    x += static_cast<unsigned short>(dc.originX);
    y += static_cast<unsigned short>(dc.originY);
    for (; length != 0; --length, ++text)
    {
        if (font.characterWidths[*text] == 0)
            continue;

        const unsigned int pixelFormat = bitmap.pixelFormat;
        const unsigned int pitch = static_cast<unsigned short>(bitmap.pitch);
        const int glyphHeight = font.height;
        const int glyphWidth = font.glyphWidth;
        unsigned char* destination = static_cast<unsigned char*>(bitmap.GetPixelAddress(x, y));
        const unsigned int glyphAdvance = font.DrawGlyph(
            font.glyphData + font.glyphOffsets[*text], destination, x, y,
            glyphWidth, glyphHeight, pitch, pixelFormat, reinterpret_cast<const Rect16*>(&dc.clipLeft));
        x += (glyphAdvance & GlyphAdvanceUpperMask) |
             static_cast<unsigned short>(font.characterWidths[*text] - font.characterOverlap);
    }
    UnlockMemory(bitmap.pixelsHandle);
}

int FindWideTextLineBreak(const int* positions, const unsigned short* glyphs,
                         int length, int width, bool wrapWords)
{
    int fit = 0;
    while (positions[fit] <= width)
    {
        if (fit >= length)
            break;
        ++fit;
    }
    if (positions[fit] > width && fit != 0)
        --fit;
    if (!wrapWords || glyphs[fit] == 0 || fit == 0)
        return fit;

    int wordEnd = fit;
    while (wordEnd != 0 && !IsSpace(glyphs[wordEnd - 1]))
        --wordEnd;
    if (wordEnd == 0)
        return fit;
    while (wordEnd != 0 && IsSpace(glyphs[wordEnd - 1]))
        --wordEnd;
    return wordEnd != 0 ? wordEnd : fit;
}

int GetWideTextLineOrigin(int left, const int* positions,
                         const unsigned short* glyphs, int fit, int width,
                         bool centered, bool rightAligned)
{
    if (!centered)
        return rightAligned ? left + width - positions[fit] : left;

    int first = 0;
    int last = fit;
    while (first < fit && IsSpace(glyphs[first]))
        ++first;
    if (first < fit)
    {
        while (last > first && IsSpace(glyphs[last - 1]))
            --last;
    }
    if (first >= last)
    {
        first = 0;
        last = fit;
    }

    int offset = (positions[first] - positions[last] + width) / 2 - positions[first] + positions[0];
    if (offset < 0)
        offset = 0;
    if (positions[fit] + offset > width)
        offset = width - positions[fit];
    return left + offset;
}

void FillWideTextBackground(CDC* surface, int x, short y, const int* positions,
                               int fit, int lineHeight, int color)
{
    Rect16 rectangle;
    rectangle.left = static_cast<short>(static_cast<unsigned short>(positions[0]) + x);
    rectangle.top = y;
    rectangle.right = static_cast<short>(
        static_cast<short>(static_cast<unsigned short>(positions[fit]) -
                           static_cast<unsigned short>(positions[0])) + rectangle.left - 1);
    rectangle.bottom = static_cast<short>(y + lineHeight - 1);
    surface->FillRect(&rectangle, color);
}

// Glyph positions followed by glyph indices, in one zeroed allocation.
struct TextLayoutWorkspace
{
    explicit TextLayoutWorkspace(int capacity)
        : storage(new unsigned char[capacity * (sizeof(int) + sizeof(unsigned short))]()),
          positions(reinterpret_cast<int*>(storage)),
          glyphs(reinterpret_cast<unsigned short*>(positions + capacity))
    {
    }

    ~TextLayoutWorkspace()
    {
        delete[] storage;
    }

    unsigned char* storage;
    int* positions;
    unsigned short* glyphs;
};

int FindDualFontLineBreak(const int* positions, const unsigned short* glyphs, int length, int width, bool wrapWords)
{
    int fit = 0;
    while (positions[fit] <= width && fit < length)
        ++fit;
    if (positions[fit] > width && fit)
        --fit;
    if (!wrapWords || !glyphs[fit] || !fit)
        return fit;

    int split = fit;
    while (split && !IsSpace(glyphs[split - 1]))
        --split;
    if (!split)
        return fit;
    while (split && IsSpace(glyphs[split - 1]))
        --split;
    return split ? split : fit;
}

int GetDualFontLineOrigin(int x, const int* positions, const unsigned short* glyphs, int fit, int width,
                         bool centered, bool rightAligned)
{
    if (!centered)
        return rightAligned ? x + width - positions[fit] : x;

    int first = 0;
    int last = fit;
    while (first < fit && IsSpace(glyphs[first]))
        ++first;
    if (first < fit)
    {
        while (last > first && IsSpace(glyphs[last - 1]))
            --last;
    }
    if (first >= last)
    {
        first = 0;
        last = fit;
    }
    int offset = (positions[first] - positions[last] + width) / 2 - positions[first] + positions[0];
    if (offset < 0)
        offset = 0;
    if (offset + positions[fit] > width)
        offset = width - positions[fit];
    return x + offset;
}
}

unsigned int MeasureTextWidth(void* fontObject, const char* textBytes, int length)
{
    IndexedResourceReader* font = static_cast<IndexedResourceReader*>(fontObject);
    const unsigned char* text = reinterpret_cast<const unsigned char*>(textBytes);
    unsigned short wideText[kTextConversionCapacity];
    int positions[kTextConversionCapacity];
    length = ConvertLayoutText(text, length, wideText);
    font->LayoutText(wideText, length, nullptr, nullptr, positions, nullptr, nullptr, kTextConversionCapacity);
    return positions[length];
}

void DrawText(int targetHandle, void* fontObject, int x, int y, const char* textBytes, int length, int flags)
{
    void* target = reinterpret_cast<void*>(targetHandle);
    IndexedResourceReader* font = static_cast<IndexedResourceReader*>(fontObject);
    const unsigned char* text = reinterpret_cast<const unsigned char*>(textBytes);
    unsigned short wideText[kTextConversionCapacity];
    unsigned short glyphs[kTextConversionCapacity];
    int positions[kTextConversionCapacity];
    length = ConvertLayoutText(text, length, wideText);
    font->LayoutText(wideText, length, glyphs, nullptr, positions, nullptr, nullptr, kTextConversionCapacity);
    for (int index = 0; glyphs[index] != 0; ++index)
        font->DrawGlyph(target, x + positions[index], y, glyphs[index], flags);
}

const char* CFont::GetClassName()
{
    return g_fontClassName;
}

void* CFont::CastTo(const char* className)
{
    if (className == g_fontClassName)
        return this;
    return CObject::CastTo(className);
}

CFont::~CFont()
{
}

unsigned int CFont::GetListMetrics(unsigned int character)
{
    return characterWidths[static_cast<unsigned char>(character)];
}

int CFont::MeasureTextWidth(const unsigned char* text, int length)
{
    if (!text)
        return 0;
    if (length == -1)
        length = StringLength(reinterpret_cast<const char*>(text));

    unsigned int total = 0;
    for (; length != 0; --length, ++text)
        total += GetCharacterAdvance(*this, *text);

    short adjustment = static_cast<short>(total);
    return adjustment ? static_cast<short>(characterOverlap) + adjustment : 0;
}

unsigned short CFont::GetHeight()
{
    return height;
}

int CFont::CountCharactersThatFit(short availableWidth, const char* text, int length)
{
    if (!text)
        return 0;
    if (length == -1)
        length = StringLength(text);

    unsigned int fitted = 0;
    for (unsigned int remaining = static_cast<unsigned int>(length); remaining != 0; --remaining, ++text)
    {
        availableWidth = static_cast<short>(availableWidth
            - GetCharacterAdvance(*this, static_cast<unsigned char>(*text)));
        if (availableWidth < 0)
            break;
        ++fitted;
    }
    return static_cast<int>(fitted);
}

void CFont::DrawText(CMemoryDC* target, int x, int y, const unsigned char* text, int count,
                     const FontTextStyle* style)
{
}

const char* CBMPFont::GetClassName()
{
    return g_bmpFontClassName;
}

void* CBMPFont::CastTo(const char* className)
{
    if (className == g_bmpFontClassName || className == g_fontClassName)
        return this;
    return CObject::CastTo(className);
}

CBMPFont::CBMPFont() : bitmap(nullptr)
{
}

int CBMPFont::Initialize(CBitmap* replacement, const BitmapFontDescription* description)
{
    delete bitmap;
    bitmap = replacement;
    SetBitmapFontDescription(*this, *description);
    return 0;
}

const char* CBMPFont::Load(CFile* stream)
{
    delete bitmap;
    bitmap = nullptr;
    const char* error = stream->Read(serializedName, sizeof(BitmapFontDescription), nullptr);
    if (error)
        return error;

    bitmap = LoadBitmapFromStream(stream, nullptr, 0);
    transparentColor = bitmap ? bitmap->GetPixel(0, 0) : kMissingBitmapColor;
    return bitmap ? nullptr : reinterpret_cast<const char*>(kBitmapLoadFailure);
}

int CBMPFont::Save(CFile* stream)
{
    if (!bitmap)
        return kNoBitmapToSave;

    const char* error = stream->Write(serializedName, sizeof(BitmapFontDescription), nullptr);
    if (error)
        return reinterpret_cast<int>(error);
    return reinterpret_cast<int>(SaveBitmapToStream(stream, bitmap, kDefaultBitmapSaveMode));
}

// Compiler gap: not proven equal to the original (different: 197 of 260 trials agree. First difference: call #4: original calls 0000000f, rebuilt calls 00000000). The game runs the original machine code for this function.
void CBMPFont::DrawText(CMemoryDC* target, int x, int y, const unsigned char* text, int count,
                       const FontTextStyle* style)
{
    if (!text || !bitmap)
        return;
    if (count == NullTerminatedText)
        count = StringLength(reinterpret_cast<const char*>(text));

    for (; count != 0; --count, ++text)
    {
        const short glyph = GetGlyphIndex(*this, *text);
        if (glyph >= glyphCount)
            continue;
        target->DrawBitmapRegion(bitmap, x, y, GetListMetrics(*text), height, 0, glyph * height, transparentColor,
                                 reinterpret_cast<unsigned int>(style));
        x += static_cast<unsigned short>(GetListMetrics(*text) - characterOverlap);
    }
}

void CBMPFont::DrawTextWithEncodedColors(CMemoryDC* dc, unsigned int x, unsigned int y, const unsigned char* text,
                                         int length, const unsigned int* encodedColors, unsigned int count)
{
    unsigned int colors[MaximumTextColors];
    count = stl::min(count, static_cast<unsigned int>(MaximumTextColors));

    for (unsigned int index = 0; index < count; ++index)
        dc->LocalToSurface(encodedColors + index, &colors[index]);

    DrawColoredText(dc, x, y, text, length, colors, count);
}

// Compiler gap: not proven equal to the original (different: 268 of 269 trials agree. First difference: call #9: original calls 10026500, rebuilt calls 00000000). The game runs the original machine code for this function.
void CBMPFont::DrawColoredText(CMemoryDC* renderer, unsigned int x, unsigned int y, const unsigned char* text,
                              int length, const unsigned int* colors, unsigned int colorCount)
{
    const CBitmap* target = renderer->GetBackingBitmap();
    if (!target || !colors)
        return;

    unsigned char textColorIndices[ColorIndexCount];
    const unsigned char* colorIndices = nullptr;
    if (target->pixelFormat == PalettedPixelFormat)
    {
        colorIndices = textColorIndices;
        for (unsigned int index = 0; index < colorCount; ++index)
            textColorIndices[index + 1] = static_cast<unsigned char>(colors[index]);
    }
    else
    {
        if (!bitmap->palette)
            bitmap->palette = new CPalette();
        if (bitmap->palette->colorCount < colorCount + 1)
            bitmap->palette->Resize(colorCount + 1);
        StoreTextColors(*bitmap->palette, *renderer, colors, colorCount);
    }

    if (!text || !bitmap)
        return;
    if (length == NullTerminatedText)
        length = StringLength(reinterpret_cast<const char*>(text));

    for (; length != 0; --length, ++text)
    {
        const short glyph = GetGlyphIndex(*this, *text);
        if (glyph >= glyphCount)
            continue;
        renderer->DrawBitmapRegion(bitmap, x, y, GetListMetrics(*text), height, 0, glyph * height, transparentColor,
                                   reinterpret_cast<unsigned int>(colorIndices));
        x += static_cast<unsigned short>(GetListMetrics(*text) - characterOverlap);
    }
}

void CFont::DrawTextWithEncodedColors(CMemoryDC* dc, unsigned int x, unsigned int y, const unsigned char* text,
                                      int length, const unsigned int* encodedColors, unsigned int count)
{
}

const char* CSFont::GetClassName()
{
    return g_csFontClassName;
}

void* CSFont::CastTo(const char* className)
{
    if (className == g_csFontClassName)
        return this;
    return CFont::CastTo(className);
}

CSFont::CSFont() : CFont(), glyphData(nullptr)
{
}

int CSFont::SetFontData(unsigned char* replacement, const BitmapFontDescription* description)
{
    if (glyphData)
        delete[] glyphData;
    glyphData = replacement;
    CopyFontDescription(*this, *description);
    return 0;
}

const char* CSFont::Load(CFile* stream)
{
    unsigned char signature[sizeof(g_sFontFileSignature)];
    const char* error = stream->Read(signature, sizeof(signature), nullptr);
    if (error)
        return error;
    if (CompareMemory(signature, reinterpret_cast<const unsigned char*>(g_sFontFileSignature),
                      sizeof(signature)) != 0)
        return g_invalidGridMagicError;

    if (glyphData)
        delete[] glyphData;
    glyphData = nullptr;
    error = stream->Read(serializedName, sizeof(BitmapFontDescription), nullptr);
    if (error)
        return error;
    error = stream->Read(glyphOffsets, sizeof(glyphOffsets), nullptr);
    if (error)
        return error;
    error = stream->Read(&glyphDataSize, sizeof(glyphDataSize), nullptr);
    if (error)
        return error;

    glyphData = static_cast<unsigned char*>(GetMemoryPool()->Allocate(glyphDataSize));
    if (!glyphData)
        return g_outOfMemoryError;
    error = stream->Read(glyphData, glyphDataSize, nullptr);
    if (error)
        return error;
    return reinterpret_cast<const char*>(static_cast<unsigned int>(glyphData == nullptr));
}

int CSFont::Save(CFile* stream)
{
    SFontFileSignature signature;
    stl::copy(g_sFontFileSignature, g_sFontFileSignature + sizeof(g_sFontFileSignature), signature.bytes);
    signature.terminator = kFontSignatureTerminatorByte;
    if (!glyphData)
        return -1;

    const char* error = stream->Write(&signature, sizeof(signature.bytes), nullptr);
    if (!error)
        error = stream->Write(serializedName, sizeof(BitmapFontDescription), nullptr);
    if (!error)
        error = stream->Write(glyphOffsets, sizeof(glyphOffsets), nullptr);
    if (!error)
        error = stream->Write(&glyphDataSize, sizeof(glyphDataSize), nullptr);
    if (!error)
        error = stream->Write(glyphData, glyphDataSize, nullptr);
    return reinterpret_cast<int>(error);
}

unsigned int CSFont::DrawGlyph(const unsigned char* source, unsigned char* destination,
                              short x, unsigned int y, short width, int height, short pitch,
                              short pixelFormat, const Rect16* clip)
{
    const short rowPitch = pitch;
    unsigned int renderResult = y;
    if (static_cast<short>(y) < clip->top)
    {
        height += y - static_cast<unsigned short>(clip->top);
        if (static_cast<short>(height) < 1)
            return renderResult;
        int skippedRows = clip->top - static_cast<short>(y);
        y += skippedRows;
        renderResult = y;
        destination += rowPitch * skippedRows;
        for (; skippedRows != 0; --skippedRows)
            source += *source + 1;
    }
    if (static_cast<short>(y) + static_cast<short>(height) - 1 > clip->bottom)
        height = static_cast<unsigned short>(clip->bottom) - y + 1;
    if (static_cast<short>(height) < 1)
        return renderResult;

    short left = x;
    short glyphWidth = width;
    bool clipped = left < clip->left || left + glyphWidth > clip->right;
    if (clipped)
    {
        if (left > clip->right)
        {
            unsigned int clipAddressPrefix = reinterpret_cast<unsigned int>(clip) & kGlyphReturnUpperMask;
            return clipAddressPrefix | static_cast<unsigned short>(clip->left);
        }
        if (left + glyphWidth < clip->left)
            return clip->left;
    }

    short format = pixelFormat;
    renderResult = static_cast<unsigned int>(format - 1);
    if (renderResult > FontRGB565 - 1 || format == FontUnsupported16)
        return renderResult;

    int pixelBytes = format == FontIndexed8 ? 1 :
                     (format == FontRGB555 || format == FontRGB565) ? 2 :
                     format == FontRGB24 ? 3 : 4;
    unsigned int savedColor = 0;
    if (format == FontRGB24 || (!clipped && format == FontRGB32))
        savedColor = textColor;
    if (!clipped && format == FontRGB32)
        renderResult = savedColor;

    do
    {
        unsigned int packetCount = *source++;
        unsigned char* pixel = destination;
        unsigned int pixelX = static_cast<unsigned int>(x);
        for (; packetCount != 0; --packetCount)
        {
            unsigned char packet = *source++;
            unsigned int skip = packet >> kGlyphPacketSkipShift;
            unsigned int run = packet & kGlyphPacketRunMask;
            pixel += skip * pixelBytes;
            pixelX += skip;
            if (!clipped && format == FontRGB32)
                renderResult = 0;
            for (; run != 0; --run, ++pixelX, pixel += pixelBytes)
            {
                if (clipped && (static_cast<short>(pixelX) < clip->left ||
                                static_cast<short>(pixelX) > clip->right))
                    continue;

                unsigned int color = pixelBytes == 3 || (!clipped && format == FontRGB32)
                                   ? savedColor : textColor;
                WriteGlyphPixel(pixel, color, pixelBytes);
                if (!clipped && format == FontRGB32)
                    renderResult = color;
            }
        }
        destination += rowPitch;
        --height;
    } while (static_cast<short>(height) != 0);

    if (clipped)
        return static_cast<unsigned int>(height);
    if (format != FontRGB32)
        return rowPitch;
    return renderResult;
}

void CSFont::DrawText(CMemoryDC* target, int x, int y, const unsigned char* text,
                      int count, const FontTextStyle* style)
{
    if (!text || !glyphData)
        return;

    if (count == NullTerminatedText)
        count = StringLength(reinterpret_cast<const char*>(text));
    if (style)
        textColor = style->color;

    CBitmap* bitmap = target->GetBackingBitmap();
    if (!bitmap)
        return;

    DrawFontGlyphs(*this, *target, *bitmap, x, y, text, count);
}

// Compiler gap: not proven equal to the original (different: 222 of 265 trials agree. First difference: call #15 to 00000000: stack argument 1 is 0xe75b4d1b in the original, 0x10064d1b in the rebuilt). The game runs the original machine code for this function.
void CSFont::DrawTextWithEncodedColors(CMemoryDC* dc, unsigned int x, unsigned int y, const unsigned char* text,
                                       int length, const unsigned int* color, unsigned int drawParameter)
{
    if (!text || !glyphData)
    {
        return;
    }
    if (length == NullTerminatedText)
    {
        length = StringLength(reinterpret_cast<const char*>(text));
    }
    if (color)
    {
        dc->LocalToSurface(color, &textColor);
    }

    CBitmap* target = dc->GetBackingBitmap();
    if (!target)
    {
        return;
    }

    LockMemory(target->pixelsHandle);
    x += static_cast<unsigned short>(dc->originX);
    y += static_cast<unsigned short>(dc->originY);
    const Rect16* clip = reinterpret_cast<const Rect16*>(&dc->clipLeft);
    for (; length != 0; --length, ++text)
    {
        const unsigned char characterWidth = characterWidths[*text];
        if (characterWidth == 0)
        {
            continue;
        }
        unsigned char* destination = static_cast<unsigned char*>(target->GetPixelAddress(x, y));
        DrawGlyph(glyphData + glyphOffsets[*text], destination, x, y, glyphWidth, height,
                  static_cast<unsigned short>(target->pitch), target->pixelFormat, clip);
        x += static_cast<unsigned short>(characterWidth - characterOverlap);
    }
    UnlockMemory(target->pixelsHandle);
}

void CSFont::DrawColoredText(CMemoryDC* renderer, unsigned int x, unsigned int y,
                            const unsigned char* text, int length,
                            const unsigned int* colors, unsigned int drawParameter)
{
    if (!text || !glyphData)
        return;

    if (length == NullTerminatedText)
        length = StringLength(reinterpret_cast<const char*>(text));
    if (colors)
        textColor = *colors;

    CBitmap* bitmap = renderer->GetBackingBitmap();
    if (!bitmap)
        return;

    DrawFontGlyphs(*this, *renderer, *bitmap, x, y, text, length);
}

// Compiler gap: not proven equal to the original (different: 141 of 256 trials agree. First difference: return value: original 0xc700, rebuilt 0x0). The game runs the original machine code for this function.
int DrawAndMeasureWideText(Point16 topLeft, Point16 bottomRight, Point16* extent,
                            void* fontObject, const unsigned short* text, int length,
                            void* surfaceObject, int foreground, int background,
                            char centered, char rightAligned, char splitNewlines, char wrapWords)
{
    ResourceReaderInterface* font = static_cast<ResourceReaderInterface*>(fontObject);
    CDC* surface = static_cast<CDC*>(surfaceObject);
    if (extent)
    {
        extent->x = 0;
        extent->y = 0;
    }
    if (!text || !font || !length || topLeft.x > bottomRight.x || topLeft.y > bottomRight.y)
        return reinterpret_cast<int>(text);
    if (length < 0)
        length = GetWideStringLength(reinterpret_cast<const short*>(text));
    if (length == 0)
        return 0;

    const int width = static_cast<short>(bottomRight.x - topLeft.x + 1) - kTextWidthInset;
    ListFontMetrics metrics;
    font->CopySelectedEntryIntegersAsFloats(&metrics.height);
    const int lineHeight = static_cast<int>(metrics.extraHeight + metrics.height);
    const int capacity = length + 1;
    TextLayoutWorkspace workspace(capacity);
    int* positions = workspace.positions;
    unsigned short* glyphs = workspace.glyphs;

    while (length > 0 && topLeft.y < bottomRight.y)
    {
        int segmentLength = length;
        bool newline = false;
        if (splitNewlines)
        {
            segmentLength = 0;
            while (segmentLength < length && text[segmentLength] != kTextNewline)
                ++segmentLength;
            newline = segmentLength < length;
        }
        length -= segmentLength + newline;
        if (segmentLength == 0)
        {
            topLeft.y = static_cast<short>(topLeft.y + lineHeight);
            if (extent)
                extent->y = static_cast<short>(extent->y + lineHeight);
        }
        else
        {
            do
            {
                font->LayoutText(text, segmentLength, &glyphs[0], nullptr, &positions[0], nullptr,
                                 nullptr, capacity);
                int fit = FindWideTextLineBreak(positions, glyphs, segmentLength, width, wrapWords != 0);
                if (surface && (foreground != kNoTextColor || background != kNoTextColor))
                {
                    const int x = GetWideTextLineOrigin(topLeft.x, positions, glyphs, fit, width,
                                                centered != 0, rightAligned != 0);
                    if (background != kNoTextColor)
                        FillWideTextBackground(surface, x, topLeft.y, positions, fit, lineHeight, background);
                    if (foreground != kNoTextColor)
                    {
                        for (int index = 0; index < fit; ++index)
                            font->DrawGlyph(surface, positions[index] + x, topLeft.y, glyphs[index], foreground);
                    }
                }
                if (extent && extent->x < static_cast<short>(positions[fit]))
                    extent->x = static_cast<short>(positions[fit]);
                while (fit < segmentLength && IsSpace(text[fit]))
                    ++fit;
                text += fit;
                topLeft.y = static_cast<short>(topLeft.y + lineHeight);
                segmentLength -= fit;
                if (extent)
                    extent->y = static_cast<short>(extent->y + lineHeight);
            } while (segmentLength > 0);
        }
        text += newline;
    }
    return 0;
}

int DrawAndMeasureDualFontWideText(Point16 origin, Point16 limit, Point16* extent, void* fontObject,
                                  void* alternateFontObject, signed char toggleCharacter,
                                  const unsigned short* text, int length, void* surfaceObject,
                                  int foreground, int background, char centered, char rightAligned,
                                  int unused, char wrapWords)
{
    IndexedResourceReader* font = static_cast<IndexedResourceReader*>(fontObject);
    IndexedResourceReader* alternateFont = static_cast<IndexedResourceReader*>(alternateFontObject);
    CDC* surface = static_cast<CDC*>(surfaceObject);
    if (extent)
    {
        extent->x = 0;
        extent->y = 0;
    }
    if (!text || !length || !font || !alternateFont || origin.x > limit.x || origin.y > limit.y)
        return reinterpret_cast<int>(text);
    if (length < 0)
        length = GetWideStringLength(reinterpret_cast<const short*>(text));
    if (length == 0)
        return 0;

    const int width = static_cast<short>(limit.x - origin.x + 1) - kTextWidthInset;
    float metrics[14];
    font->CopySelectedEntryIntegersAsFloats(metrics);
    const int lineHeight = static_cast<int>(metrics[4] + metrics[0]);
    IndexedResourceReader* fonts[2] = {font, alternateFont};
    const int capacity = length + 1;
    DualFontTextWorkspace workspace(capacity);
    int* positions = workspace.positions;
    unsigned short* glyphs = workspace.glyphs;
    unsigned int activeFont = 0;

    while (length > 0 && origin.y < limit.y)
    {
        int segmentLength = 0;
        while (segmentLength < length && text[segmentLength] != kTextNewline)
            ++segmentLength;
        const bool newline = segmentLength < length;
        length -= segmentLength + newline;
        if (segmentLength == 0)
        {
            origin.y = static_cast<short>(origin.y + lineHeight);
            if (extent)
                extent->y = static_cast<short>(extent->y + lineHeight);
        }
        else
        {
            do
            {
                int cursor = 0;
                int advance = 0;
                unsigned short previous = 0;
                unsigned int runFont = activeFont;
                while (cursor < segmentLength)
                {
                    const int begin = cursor;
                    while (cursor < segmentLength && text[cursor] != static_cast<int>(toggleCharacter))
                        ++cursor;
                    if (begin < cursor)
                    {
                        IndexedResourceReader* currentFont = fonts[runFont];
                        currentFont->LayoutText(text + begin, cursor - begin, glyphs + begin, nullptr,
                                                positions + begin, nullptr, nullptr, capacity - begin);
                        if (previous != 0)
                        {
                            IndexedResourceReader* priorFont = fonts[runFont ^ 1];
                            float priorMetrics[4];
                            float currentMetrics[4];
                            priorFont->CopyResolvedRecordPosition(priorMetrics, previous);
                            currentFont->CopyResolvedRecordPosition(currentMetrics, glyphs[begin]);
                            const float priorSpacing = static_cast<float>(
                                priorFont->GetKerningAdjustment(previous, glyphs[begin]));
                            double spacing = currentFont->GetKerningAdjustment(previous, glyphs[begin]);
                            if (priorSpacing > spacing)
                                spacing = priorSpacing;
                            const int adjustment = static_cast<int>(spacing + currentMetrics[0] + priorMetrics[2]);
                            for (int index = begin; index <= cursor; ++index)
                                positions[index] += advance + adjustment;
                        }
                        previous = text[cursor - 1];
                        advance = positions[cursor];
                    }
                    while (cursor < segmentLength && text[cursor] == static_cast<int>(toggleCharacter))
                    {
                        runFont ^= 1;
                        positions[cursor++] = advance;
                    }
                }
                positions[segmentLength] = advance;

                int fit = FindDualFontLineBreak(positions, glyphs, segmentLength, width, wrapWords != 0);
                if (surface && (foreground != kNoTextColor || background != kNoTextColor))
                {
                    const int x = GetDualFontLineOrigin(origin.x, positions, glyphs, fit, width,
                                                centered != 0, rightAligned != 0);
                    if (background != kNoTextColor)
                        FillTextBackground(surface, x, origin.y, positions, fit, lineHeight, background);
                    if (foreground != kNoTextColor && fit > 0)
                    {
                        unsigned int drawingFont = activeFont;
                        for (int index = 0; index < fit; ++index)
                        {
                            if (text[index] == static_cast<int>(toggleCharacter))
                                drawingFont ^= 1;
                            else
                                fonts[drawingFont]->DrawGlyph(surface, positions[index] + x, origin.y,
                                                              glyphs[index], foreground);
                        }
                    }
                }
                if (extent && extent->x < static_cast<short>(positions[fit]))
                    extent->x = static_cast<short>(positions[fit]);
                while (fit < segmentLength && IsSpace(text[fit]))
                    ++fit;
                for (int index = 0; index < fit; ++index)
                {
                    if (text[index] == static_cast<int>(toggleCharacter))
                        activeFont ^= 1;
                }
                text += fit;
                origin.y = static_cast<short>(origin.y + lineHeight);
                segmentLength -= fit;
                if (extent)
                    extent->y = static_cast<short>(extent->y + lineHeight);
            } while (segmentLength > 0);
        }
        text += newline;
    }
    return 0;
}
