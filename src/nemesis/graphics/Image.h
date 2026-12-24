#pragma once
#include "base/Object.h"
#include "graphics/Bitmap.h"

class CBitmap;

#pragma pack(push, 2)
class CImage : public CObject
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CImage()
    {
    }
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
    CImage()
    {
    }
};

class CBitmapImage : public CImage
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CBitmapImage();
    virtual void Draw(void* target, int destinationX, int destinationY, int width, int height, int sourceX, int sourceY);
    virtual unsigned short GetWidth();
    virtual unsigned short GetRows();
    virtual const char* SetOffset(int x, int y);
    virtual int GetOffsetX();
    virtual int GetOffsetY();
    virtual const char* SetCellSize(int cellWidth, int cellHeight);
    virtual int GetCellWidth();
    virtual int GetCellHeight();
    virtual const char* SetProperty(unsigned int property, unsigned int value);
    virtual int GetProperty(int property);
    virtual int HasTransparency();
    virtual const char* SetBitmap(CBitmap* bitmap, int columns, int rows, int ownership);
    virtual const char* LoadFromFile(const char* filename, int columns, int rows);
    CBitmapImage();

    CBitmap* imageKind;
    int transparentColor;
    int ownsBitmap;
    int column;
    int row;
    int columnCount;
    int rowCount;
    short cellWidth;
    short cellHeight;
    unsigned int drawingOptions;
};
#pragma pack(pop)

extern const char* g_imageClassName;
extern const char* g_bitmapImageClassName;
