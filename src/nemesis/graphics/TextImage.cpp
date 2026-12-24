#include "graphics/TextImage.h"

#include "base/Memory.h"
#include "base/Object.h"
#include "base/PtrPool.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "graphics/Font.h"
#include "graphics/Image.h"
#include "graphics/MemoryDC.h"
#include "resource/IndexedResourceReader.h"

#include "stl/algorithm.h"

namespace
{
const int kTextPlacementCount = 10;
const int kUnresolvedTextColor = -1;

void UnpackTextOffset(short (&offset)[2], unsigned int packedOffset)
{
    offset[0] = static_cast<short>(packedOffset);
    offset[1] = static_cast<short>(packedOffset >> 16);
}

// The font pointer of a text image really holds a wide-character font reader.
ResourceReaderInterface* GetWideFont(CFont* font)
{
    return reinterpret_cast<ResourceReaderInterface*>(font);
}

// The caller releases the buffer with operator delete.
template <typename Element>
static Element* AllocateZeroed(unsigned int count)
{
    const unsigned int byteCount = count * sizeof(Element);
    void* buffer = operator new(byteCount);
    memset(buffer, 0, byteCount);
    return static_cast<Element*>(buffer);
}

// Returns a terminated copy that the caller releases with operator delete.
unsigned short* DecodeWideText(const unsigned char* utf8Text, int length)
{
    const unsigned int capacity = length + 1;
    unsigned short* characters = static_cast<unsigned short*>(operator new(capacity * sizeof(unsigned short)));
    DecodeUtf8ToUcs2(characters, length, utf8Text, length);
    characters[length] = 0;
    return characters;
}

short MeasureWideTextWidth(ResourceReaderInterface* wideFont, const unsigned char* utf8Text)
{
    const int length = CountUtf8Characters(utf8Text);
    const unsigned int capacity = length + 1;
    unsigned short* characters = DecodeWideText(utf8Text, length);
    int* extents = AllocateZeroed<int>(capacity);
    wideFont->LayoutText(characters, length, nullptr, nullptr, extents, nullptr, nullptr, capacity);
    const short textWidth = static_cast<short>(extents[length]);

    operator delete(extents);
    operator delete(characters);
    return textWidth;
}
}

const char* CTextImage::GetClassName()
{
    return g_classNameCTextImage;
}

void* CTextImage::CastTo(const char* className)
{
    if (className == g_classNameCTextImage)
    {
        return this;
    }
    return CObject::CastTo(className);
}

CTextImage::CTextImage() : font(nullptr), text(nullptr), ownsFont(1)
{
}

CTextImage::~CTextImage()
{
    if (text)
    {
        GetMemoryPool()->Free(text);
        text = nullptr;
    }
    if (ownsFont && font)
    {
        delete font;
        font = nullptr;
    }
    if (image)
    {
        delete image;
        image = nullptr;
    }
}

void CTextImage::UpdateText(const char* replacementText, CFont* replacementFont, int count,
    const unsigned int* packedOffsets, const unsigned int* colors)
{
    if (replacementFont)
    {
        if (ownsFont && font)
        {
            delete font;
        }
        font = replacementFont;
    }
    if (replacementText)
    {
        if (text)
        {
            GetMemoryPool()->Free(text);
            text = nullptr;
        }
        CPtrPool* pool = GetMemoryPool();
        text = static_cast<char*>(pool->Allocate(strlen(replacementText) + 1));
        CopyString(text, replacementText);
    }
    for (int placement = 0; placement < stl::min(count, kTextPlacementCount); ++placement)
    {
        if (packedOffsets)
        {
            textOffsets[placement][0] = static_cast<short>(packedOffsets[placement]);
            textOffsets[placement][1] = static_cast<short>(packedOffsets[placement] >> 16);
        }
        if (colors)
        {
            textColors[placement] = colors[placement];
        }
    }
}

void CTextImage::Initialize(const char* replacementText, CFont* replacementFont,
    CImage* replacementImage)
{
    font = replacementFont;
    image = replacementImage;
    if (text)
    {
        GetMemoryPool()->Free(text);
        text = nullptr;
    }
    CPtrPool* pool = GetMemoryPool();
    text = static_cast<char*>(pool->Allocate(strlen(replacementText) + 1));
    strcpy(text, replacementText);
    for (int placement = 0; placement < kTextPlacementCount; ++placement)
    {
        textOffsets[placement][0] = 0;
        textOffsets[placement][1] = 0;
        textColors[placement] = 0;
        resolvedTextColors[placement] = kUnresolvedTextColor;
    }
}

void CTextImage::SetTextPlacement(unsigned int packedOffset, unsigned int color)
{
    unsigned int columnCount = GetCellWidth();
    unsigned int selectedRow = GetOffsetY();
    unsigned int placement = columnCount * selectedRow + GetOffsetX();
    UnpackTextOffset(textOffsets[placement], packedOffset);
    textColors[placement] = color;
    resolvedTextColors[placement] = kUnresolvedTextColor;
}

void CTextImage::Draw(void* target, int x, int y, int width, int height, int originX, int originY)
{
    if (image)
    {
        image->Draw(target, x, y, width, height, originX, originY);
    }

    const unsigned int columnCount = GetCellWidth();
    const unsigned int rowStart = columnCount * GetOffsetY();
    const unsigned int placement = rowStart + GetOffsetX();
    int& color = resolvedTextColors[placement];
    if (color == kUnresolvedTextColor)
    {
        static_cast<CDC*>(target)->LocalToSurface(&textColors[placement], &color);
    }

    const short textX = static_cast<short>(textOffsets[placement][0] - originX + x);
    const short textY = static_cast<short>(textOffsets[placement][1] - originY + y);
    ResourceReaderInterface* wideFont = GetWideFont(font);
    const unsigned char* utf8Text = reinterpret_cast<const unsigned char*>(text);
    const int length = CountUtf8Characters(utf8Text);
    const unsigned int capacity = length + 1;
    unsigned short* characters = DecodeWideText(utf8Text, length);
    int* glyphOffsets = AllocateZeroed<int>(capacity);
    unsigned short* glyphs = AllocateZeroed<unsigned short>(capacity);
    wideFont->LayoutText(characters, length, glyphs, nullptr, glyphOffsets, nullptr, nullptr, capacity);
    for (int index = 0; index < length; ++index)
    {
        wideFont->DrawGlyph(target, textX + glyphOffsets[index], textY, glyphs[index], color);
    }

    operator delete(glyphOffsets);
    operator delete(glyphs);
    operator delete(characters);
}

unsigned short CTextImage::GetWidth()
{
    return image ? static_cast<short>(image->GetWidth()) : 0;
}

unsigned short CTextImage::GetRows()
{
    return image ? static_cast<short>(image->GetRows()) : 0;
}

const char* CTextImage::SetSize(int width, int height)
{
    return image ? image->SetSize(width, height) : g_missingScriptValueSerializerError;
}

const char* CTextImage::SetOffset(int x, int y)
{
    if (!image)
    {
        return g_missingScriptValueSerializerError;
    }
    return image->SetOffset(x, y);
}

const char* CTextImage::SetOffsetX(unsigned int x)
{
    if (!image)
    {
        return g_missingScriptValueSerializerError;
    }
    return image->SetOffsetX(x);
}

const char* CTextImage::SetOffsetY(unsigned int y)
{
    if (!image)
    {
        return g_missingScriptValueSerializerError;
    }
    return image->SetOffsetY(y);
}

int CTextImage::GetOffsetX()
{
    if (!image)
        return 0;

    return static_cast<unsigned int>(image->GetOffsetX());
}

int CTextImage::GetOffsetY()
{
    if (!image)
        return 0;

    return static_cast<unsigned int>(image->GetOffsetY());
}

int CTextImage::GetCellWidth()
{
    if (!image)
        return 0;

    return static_cast<unsigned int>(image->GetCellWidth());
}

int CTextImage::GetCellHeight()
{
    if (!image)
        return 0;

    return static_cast<unsigned int>(image->GetCellHeight());
}

const char* CTextImage::SetCellSize(int cellWidth, int cellHeight)
{
    if (!image)
        return g_missingScriptValueSerializerError;

    return image->SetCellSize(cellWidth, cellHeight);
}

const char* CTextImage::SetProperty(unsigned int property, unsigned int value)
{
    if (!image)
        return g_missingScriptValueSerializerError;

    return image->SetProperty(property, value);
}

int CTextImage::GetProperty(int property)
{
    if (!image)
        return 0;

    return static_cast<unsigned int>(image->GetProperty(static_cast<int>(property)));
}

int CTextImage::HasTransparency()
{
    return image ? image->HasTransparency() : 1;
}

void CTextImage::CenterText()
{
    if (!image)
    {
        return;
    }

    ResourceReaderInterface* wideFont = GetWideFont(font);
    const unsigned char* utf8Text = reinterpret_cast<const unsigned char*>(text);
    ListFontMetrics metrics;
    wideFont->CopySelectedEntryIntegersAsFloats(&metrics.height);
    const short textHeight = static_cast<short>(static_cast<int>(metrics.extraHeight + metrics.height));
    const short textWidth = MeasureWideTextWidth(wideFont, utf8Text);

    const short imageWidth = image->GetWidth();
    const short centeredX = (imageWidth - textWidth) / 2;
    const short imageHeight = image->GetRows();
    const short centeredY = (imageHeight - textHeight) / 2;
    for (auto& offset : textOffsets)
    {
        offset[0] = centeredX;
        offset[1] = centeredY;
    }
}
