#pragma once
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Geometry.h"
#include "game/Transportation.h"
#include "graphics/Bitmap.h"
#include "ui/Dialog.h"
#include "ui/Window.h"

class CBitmap;
class CWindow;
struct InnPosition;
class Rect16;

#pragma pack(push, 2)
class InnPositionDialog : public InterfaceDialog
{
public:
    virtual ~InnPositionDialog();
    virtual void DrawContents(void* renderer, Rect16* clip);
    virtual int HandleEvent(void* event);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    void RebuildInnPositionEntries();
    InnPositionDialog(CWindow* parent, void* inn);

    void* innObject;
    CBitmap* mapImage;
    CBitmap* enabledInnImage;
    CBitmap* disabledInnImage;
    CBitmap* currentInnImage;
    stl::string innKey;
    stl::vector<InnPosition> positions;
    int selectedIndex;
    InnPosition selectedPosition;
    int hasSelection;
    unsigned int innTransparentColor;
    unsigned int mapTransparentColor;
};
#pragma pack(pop)

void ShowInnPositionDialog(void* inn);
