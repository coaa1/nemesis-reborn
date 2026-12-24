#pragma once
#include "stl/string.h"
#include "graphics/Image.h"

class CFont;
class CImage;
struct PropertyColor;

#pragma pack(push, 2)
// A packed blue, green, red and alpha color.
struct PropertyColor
{
    PropertyColor& operator=(unsigned int color)
    {
        blue = static_cast<unsigned char>(color);
        green = static_cast<unsigned char>(color >> 8);
        red = static_cast<unsigned char>(color >> 16);
        alpha = static_cast<unsigned char>(color >> 24);
        return *this;
    }
    operator unsigned int() const
    {
        return static_cast<unsigned int>(blue) | (static_cast<unsigned int>(green) << 8) |
               (static_cast<unsigned int>(red) << 16) | (static_cast<unsigned int>(alpha) << 24);
    }

    unsigned char blue;
    unsigned char green;
    unsigned char red;
    unsigned char alpha;
};

class CTextImage : public CImage
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CTextImage();
    virtual void Draw(void* target, int destinationX, int destinationY, int width, int height, int sourceX, int sourceY);
    virtual unsigned short GetWidth();
    virtual unsigned short GetRows();
    virtual const char* SetSize(int width, int height);
    virtual const char* SetOffset(int x, int y);
    virtual const char* SetOffsetX(unsigned int x);
    virtual const char* SetOffsetY(unsigned int y);
    virtual int GetOffsetX();
    virtual int GetOffsetY();
    virtual const char* SetCellSize(int cellWidth, int cellHeight);
    virtual int GetCellWidth();
    virtual int GetCellHeight();
    virtual const char* SetProperty(unsigned int property, unsigned int value);
    virtual int GetProperty(int property);
    virtual int HasTransparency();
    virtual void UpdateText(const char* text, CFont* font, int count, const unsigned int* packedOffsets, const unsigned int* colors);
    virtual void Initialize(const char* text, CFont* font, CImage* image);
    virtual void Reinitialize(const char* text, CFont* font, CImage* image);
    virtual void SetTextPlacement(unsigned int packedOffset, unsigned int color);
    CTextImage();
    void CenterText();
    void UpdateText(const stl::string& text, CFont* font, int count,
        const unsigned int* packedOffsets, const unsigned int* colors)
    {
        UpdateText(text.c_str(), font, count, packedOffsets, colors);
    }

    CImage* image;
    CFont* font;
    short textOffsets[10][2];
    PropertyColor textColors[10];
    int resolvedTextColors[10];
    char* text;
    int ownsFont;
};

// Font metrics returned for sizing a list row.
struct ListFontMetrics
{

    float height;
    unsigned int additionalMetrics[3];
    float extraHeight;
    unsigned int trailingMetrics[9];
};
#pragma pack(pop)

extern const char* g_missingScriptValueSerializerError;
extern const char* g_classNameCTextImage;
