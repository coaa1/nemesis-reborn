#include "editor/InnPositionDialog.h"

#include "base/Geometry.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptAI.h"
#include "game/Transportation.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "ui/ChooseDialog.h"
#include "ui/Dialog.h"
#include "ui/ScriptInterface.h"
#include "ui/Window.h"
#include "world/MapResourceData.h"

#include "stl/string.h"

namespace
{
void SetPosition(InnPosition& entry, const Point16& position)
{
    entry.x = position.x;
    entry.y = position.y;
}

enum
{
    InnLookupFailure = 3,
    noSelectedInn = -1,
    fallbackMapWidth = 640,
    fallbackMapHeight = 480,
    fallbackMapFormat = 3,
    fallbackMapOrientation = 1
};

typedef stl::string (*InnKeyQuery)(void* inn);

// An inn that has no key yet gets one by being registered.
void FindOrRegisterInnKey(stl::string& key, void* inn)
{
    const InnKeyQuery queries[] = { GetObjectInnKey, RegisterInn };
    for (InnKeyQuery query : queries)
    {
        key = query(inn);
        if (!key.empty())
            return;
    }
}

const int innMapControlId = 0x1001;
const int innDialogCloseControlId = 0x10082;
const unsigned int controlActivatedEvent = 0x12345604;
const unsigned int mapClickMessage = 0x8112;
const unsigned int leftButtonPress = 0x111;
const unsigned int rightButtonPress = 0x121;
const unsigned int dialogLeftButtonPress = 0x8111;
const unsigned int dialogRightButtonPress = 0x8121;
const unsigned int newlySelectedInnState = 3;
const int globalMapWidth = 640;
const int globalMapHeight = 480;

void DrawInnMarker(CDC* renderer, CBitmap* image, const CWindow* mapControl,
    const InnPosition& position, unsigned int transparentColor)
{
    const int x = mapControl->bounds[0] + position.x - image->width / 2;
    const int y = mapControl->bounds[1] + position.y - image->height / 2;
    renderer->DrawBitmapRegion(image, x, y,
        static_cast<unsigned short>(image->width), static_cast<unsigned short>(image->height),
        0, 0, transparentColor, 0);
}
}

void InnPositionDialog::RebuildInnPositionEntries()
{
    positions.resize(0, InnPosition());
    for (int innId = 0; innId < QueryInnsEnvironmentEntry(); ++innId)
    {
        const stl::string key = GetInnKeyById(innId);
        if (key.empty())
        {
            continue;
        }

        InnPosition entry;
        entry.state = GetInnState(key);
        SetPosition(entry, GetInnPosition(key));
        positions.push_back(entry);

        if (key == innKey)
        {
            selectedIndex = static_cast<int>(positions.size()) - 1;
        }
    }
}

InnPositionDialog::InnPositionDialog(CWindow* parent, void* inn)
    : InterfaceDialog(parent), innObject(inn)
{
    InterfaceDialog::LoadFromFile("editorini/AdvInnPos.ini", nullptr, nullptr, kDefaultDialogLoadArgument);
    InterfaceDialog::Initialize();
    hasSelection = false;
    mapImage = LoadBitmapFromFile("CurrentGame//global_map.bmp", nullptr, 0);
    if (!mapImage)
    {
        mapImage = new CBitmap;
        mapImage->Create(fallbackMapWidth, fallbackMapHeight, fallbackMapFormat, nullptr, fallbackMapOrientation, 0);
    }
    enabledInnImage = LoadBitmapFromFile("UI/icons/inn_enabled.bmp", nullptr, 0);
    disabledInnImage = LoadBitmapFromFile("UI/icons/inn_disabled.bmp", nullptr, 0);
    currentInnImage = LoadBitmapFromFile("UI/icons/inn_this.bmp", nullptr, 0);
    innTransparentColor = enabledInnImage->GetPixel(0, 0);
    mapTransparentColor = mapImage->GetPixel(0, 0);
    FindOrRegisterInnKey(innKey, inn);

    selectedIndex = noSelectedInn;
    RebuildInnPositionEntries();
    if (selectedIndex != noSelectedInn)
    {
        selectedPosition = positions[selectedIndex];
        hasSelection = true;
    }
}

InnPositionDialog::~InnPositionDialog()
{
    CWindow::Invalidate(nullptr, 0);
    delete mapImage;
    mapImage = nullptr;
    delete enabledInnImage;
    enabledInnImage = nullptr;
    delete disabledInnImage;
    disabledInnImage = nullptr;
    delete currentInnImage;
    currentInnImage = nullptr;
    if (hasSelection)
    {
        Point16 point;
        point.x = static_cast<short>(selectedPosition.x);
        point.y = static_cast<short>(selectedPosition.y);
        SetInnPosition(innKey, point);
        SetInnState(innKey, selectedPosition.state);
    }
}

void InnPositionDialog::DrawContents(void* renderer, Rect16* bounds)
{
    CWindow* mapControl = static_cast<CWindow*>(FindChildOfClass(innMapControlId, g_uiControlClassName));
    CDC* drawingContext = static_cast<CDC*>(renderer);
    if (mapImage)
    {
        drawingContext->DrawBitmapRegion(mapImage,
            static_cast<unsigned short>(mapControl->bounds[0]),
            static_cast<unsigned short>(mapControl->bounds[1]),
            globalMapWidth, globalMapHeight, 0, 0, mapTransparentColor, 0);
    }
    for (unsigned int index = 0; index < positions.size(); ++index)
        DrawInnMarker(drawingContext, enabledInnImage, mapControl, positions[index], innTransparentColor);
    if (hasSelection)
        DrawInnMarker(drawingContext, currentInnImage, mapControl, selectedPosition, innTransparentColor);
}

void InnPositionDialog::HandleInputMessage(unsigned int message, unsigned int argument)
{
    if ((message == leftButtonPress || message == rightButtonPress ||
        message == dialogLeftButtonPress || message == dialogRightButtonPress) && nextSibling)
    {
        g_uiRootWindow->BringChildToFront(this, 1);
    }
    CWindow* mapControl = static_cast<CWindow*>(FindChildOfClass(innMapControlId, g_uiControlClassName));
    if (message == mapClickMessage)
    {
        const Point16* point = reinterpret_cast<const Point16*>(argument);
        if (point->x >= mapControl->bounds[0] && point->x <= mapControl->bounds[2] &&
            point->y >= mapControl->bounds[1] && point->y <= mapControl->bounds[3])
        {
            if (!hasSelection)
                selectedPosition.state = newlySelectedInnState;
            hasSelection = 1;
            selectedPosition.x = static_cast<short>(point->x - mapControl->bounds[0]);
            selectedPosition.y = static_cast<short>(point->y - mapControl->bounds[1]);
            if (selectedIndex != -1)
                positions[selectedIndex] = selectedPosition;
            Invalidate(nullptr, 0);
        }
    }
    CUIDialog::HandleInputMessage(message, argument);
}

int InnPositionDialog::HandleEvent(void* event)
{
    const WindowEvent* notification = static_cast<const WindowEvent*>(event);
    const unsigned int sourceId = notification->source ? notification->source->GetId() : 0;
    if (notification->notificationCode == controlActivatedEvent && sourceId == innDialogCloseControlId)
    {
        delete this;
        return 0;
    }
    return InterfaceDialog::HandleEvent(event);
}

void ShowInnPositionDialog(void* inn)
{
    if (g_game->savedGameActionsEnabled)
        new InnPositionDialog(g_uiRootWindow, inn);
}
