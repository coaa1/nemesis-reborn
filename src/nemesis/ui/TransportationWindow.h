#pragma once
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Geometry.h"
#include "game/TownHall.h"
#include "game/Transportation.h"
#include "graphics/Bitmap.h"
#include "ui/Dialog.h"
#include "ui/TextControl.h"
#include "ui/Window.h"

class CBitmap;
class CUITextW;
class CVXTownHall;
class CWindow;
class Rect16;
class ScriptStack;
class TransportationInn;
class TransportationWindow;

#pragma pack(push, 2)
class TransportationWindow : public InterfaceDialog
{
public:
    virtual ~TransportationWindow();
    virtual void DrawContents(void* renderer, Rect16* clip);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    void LoadInns();
    TransportationWindow(CWindow* parent, CVXTownHall* inn);

    CVXTownHall* sourceInn;
    CBitmap* mapImage;
    CBitmap* enabledInnImage;
    CBitmap* disabledInnImage;
    CBitmap* currentInnImage;
    CBitmap* hoveredInnImage;
    CUITextW* tooltipText;
    stl::vector<TransportationInn> inns;
    int currentInnIndex;
    int hoveredInnIndex;
    unsigned int innTransparentColor;
    unsigned int mapTransparentColor;
};

// Unidentified record containing three scalar words followed by four strings.
class StringRecord60
{
public:
    StringRecord60(const StringRecord60& source);
    StringRecord60* Assign(const StringRecord60* source);

    int x;
    int y;
    int state;
    stl::string strings;
    stl::string displayName;
    stl::string mapFolder;
    stl::string mapName;
};
#pragma pack(pop)

int Script_Building_PopTransportationUI(ScriptStack& stack);
void ShowTransportationWindow(unsigned int context);
void CloseTransportationWindow();

extern const char kSelectInnPrompt[48];
extern TransportationWindow* g_transportationWindow;
