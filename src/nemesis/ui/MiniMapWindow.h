#pragma once
#include "base/Geometry.h"
#include "graphics/Bitmap.h"
#include "ui/Dialog.h"
#include "ui/Window.h"

class CBitmap;
class CWindow;
class Point16;
class Rect16;
class Rect32;

#pragma pack(push, 2)
class MiniMapWindow : public InterfaceDialog
{
public:
    virtual ~MiniMapWindow();
    virtual void SetBounds(const void* newBounds, int redraw, int moveChildren);
    virtual void DrawContents(void* renderer, Rect16* clip);
    virtual int HandleEvent(void* event);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual int Initialize();
    MiniMapWindow(unsigned int parent);
    Rect16* AdjustWindowBounds(Rect16* rectangle);
    const char* RenderMapBitmap(CBitmap** output, int width, int height);
    MiniMapWindow(CWindow* parent) : MiniMapWindow(reinterpret_cast<unsigned int>(parent)) {}

    CBitmap* mapBitmap;
    Rect32 mapBounds;
    int mapControlLeft;
    int mapControlTop;
    int mapControlRight;
    int mapControlBottom;
    int mouseX;
    int mouseY;
    int draggingMap;
    int enlarged;
};
#pragma pack(pop)

void InitializeMiniMapBoundsDefaults();
void FinalizeMiniMapBoundsDefaults();

extern Rect16 g_miniMapWindowBounds;
extern Point16 g_miniMapSavedRightBottom;
