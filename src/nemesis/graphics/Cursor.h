#pragma once
#include "base/Object.h"
#include "graphics/Bitmap.h"
#include "platform/Win32.h"

class CBitmap;
class CCursor;

#pragma pack(push, 2)
class CCursor : public CObject
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CCursor() : image(nullptr), transparentIndex(0)
    {
    }

    CBitmap* image;
    short hotspotX;
    short hotspotY;
    unsigned int transparentIndex;
};

class CWinCursor : public CCursor
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CWinCursor(const char* name, int load);

    void* handle;
};
#pragma pack(pop)

HCURSOR GetNativeCursorHandle(CCursor* cursor);

extern const char* const kCursorClassName;
extern const char* const kWinCursorClassName;
extern const char kAppStartingCursorName[16];
extern const char kSizeAllCursorName[12];
extern const char kArrowCursorName[10];
extern const char kWaitCursorName[9];
extern const char kCrossCursorName[10];
extern HINSTANCE g_applicationInstance;
