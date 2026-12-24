#include "ui/TransportationWindow.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "editor/BuildingImportDialog.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptStack.h"
#include "game/AdventureGame.h"
#include "game/Building.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptUtilities.h"
#include "game/TownHall.h"
#include "game/Transportation.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "resource/TranslationTable.h"
#include "ui/BasicGame.h"
#include "ui/Control.h"
#include "ui/Dialog.h"
#include "ui/GameFileDialog.h"
#include "ui/GameMenu.h"
#include "ui/MapViewportWindow.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ScriptInterface.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "world/MapResourceData.h"

#include "stl/string.h"

namespace
{
enum
{
    TransportationTooltipId = 0x1001,
    TransportationControlId = 0x1002,
    NoHoveredInn = -1
};

enum TransportationControlIds
{
    TransportationMapId = 0x1002
};

const unsigned int FlagClearedOnMap = 2;

void DeleteTransportationImage(CBitmap*& image)
{
    delete image;
    image = nullptr;
}

void DrawTransportationMarker(CDC* renderer, CBitmap* image, const TransportationInn& inn,
    short mapX, short mapY, unsigned int transparentColor)
{
    renderer->DrawBitmapRegion(image, mapX + inn.x - image->width / 2,
        mapY + inn.y - image->height / 2, image->width, image->height, 0, 0, transparentColor, 0);
}

enum
{
    MapControlId = 0x1002,
    MapWidth = 640,
    MapHeight = 480,
    OpenInn = 1,
    HiddenInn = 3
};

enum
{
    MouseMoveMessage = 0x8101,
    SelectInnMessage = 0x8112,
    CancelTravelMessage = 0x8122,
    KeyReleasedMessage = 0x202,
    EscapeKey = 0x1b,
    ClosedInn = 2
};

bool ContainsInnPoint(const Rect16& area, const Point16& point)
{
    return point.x >= area.left && point.x <= area.right &&
        point.y >= area.top && point.y <= area.bottom;
}

const unsigned int KeyEventReleasedMessage = 0x202;
const unsigned short KeyEventEscapeKey = 27;
}

int Script_Building_PopTransportationUI(ScriptStack& stack)
{
    CVXBuilding* building = stack.PopObject<CVXBuilding>();
    if (!building)
    {
        ReportScriptError("The function 'Building::PopTransportationUI' called for an uninitialized or invalid object.");
        return 0;
    }
    ScriptClassDefinition* definition = reinterpret_cast<ScriptClassDefinition*>(building->definition);
    if (!definition->IsDerivedFromName("Inn"))
    {
        ReportScriptError("Building::PopTransportationUI called for an object that is not an inn.");
        return 0;
    }
    CObject* object = building;
    CVXTownHall* inn = object ? static_cast<CVXTownHall*>(object->CastTo("CVXTownHall")) : nullptr;
    ShowTransportationWindow(reinterpret_cast<unsigned int>(inn));
    return 0;
}

void TransportationWindow::LoadInns()
{
    inns.resize(0, TransportationInn());
    for (int innId = 0; innId < QueryInnsEnvironmentEntry(); ++innId)
    {
        const stl::string key = GetInnKeyById(innId);
        if (key.empty())
        {
            continue;
        }

        TransportationInn entry;
        entry.state = GetInnState(key);
        const Point16 position = GetInnPosition(key);
        entry.x = position.x;
        entry.y = position.y;
        entry.name = GetInnName(key);
        entry.displayName = GetInnDisplayName(key);
        entry.mapFolder = GetInnMapFolder(key);
        entry.mapName = GetInnMapName(key);
        inns.push_back(entry);
        if (sourceInn->innId == innId)
        {
            currentInnIndex = static_cast<int>(inns.size()) - 1;
        }
    }
}

TransportationWindow::TransportationWindow(CWindow* parent, CVXTownHall* inn)
    : InterfaceDialog(parent), sourceInn(inn)
{
    if (g_game)
    {
        g_game->OnPlayerJoined(0);
        g_game->VisitDirtyRegionMask();
        ++g_gameSuspensionCount;
    }
    hoveredInnIndex = NoHoveredInn;
    InterfaceDialog::LoadFromFile("gameini/common/transportation.ini", nullptr, nullptr, kSharedDialogArgumentBlock);
    InterfaceDialog::Initialize();

    Rect16 dialogBounds;
    CWindow::GetBounds(&dialogBounds);
    Point16 center;
    center.x = static_cast<short>((parent->bounds[0] + parent->bounds[2]) / 2);
    center.y = static_cast<short>((parent->bounds[1] + parent->bounds[3]) / 2);
    dialogBounds.CenterOnPoint16(&center);
    CUIDialog::SetBounds(&dialogBounds, 1, 1);
    CUIDialog::CaptureLayoutReferenceAndNotifyChildren();

    mapImage = LoadBitmapFromFile("CurrentGame//global_map.bmp", nullptr, 0);
    enabledInnImage = LoadBitmapFromFile("UI/icons/inn_enabled.bmp", nullptr, 0);
    disabledInnImage = LoadBitmapFromFile("UI/icons/inn_disabled.bmp", nullptr, 0);
    currentInnImage = LoadBitmapFromFile("UI/icons/inn_this.bmp", nullptr, 0);
    hoveredInnImage = LoadBitmapFromFile("UI/icons/inn_selected.bmp", nullptr, 0);
    innTransparentColor = enabledInnImage->GetPixel(0, 0);
    mapTransparentColor = mapImage ? mapImage->GetPixel(0, 0) : 0;
    LoadInns();

    tooltipText = static_cast<CUITextW*>(CUIDialog::FindChildOfClass(TransportationTooltipId, g_cUITextWClassName));
    const stl::string prompt = g_gameLocalization->TranslateNoteText(kSelectInnPrompt, kEmptyTextLiteral);
    tooltipText->SetText(prompt.c_str(), 1);

    g_transportationWindow = this;
    CWindow* map = static_cast<CWindow*>(CUIDialog::FindChildOfClass(TransportationMapId, g_uiControlClassName));
    map->ModifyFlags(0, FlagClearedOnMap, 1);
    static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(this);
}

TransportationWindow::~TransportationWindow()
{
    if (g_mapViewport)
        static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(g_mapViewport);

    if (g_game)
    {
        if (--g_gameSuspensionCount == 0)
            g_game->OnPlayerLeft(0);
        else
            g_game->Resume();
    }

    g_transportationWindow = nullptr;
    CWindow::Invalidate(nullptr, 0);
    DeleteTransportationImage(mapImage);
    DeleteTransportationImage(enabledInnImage);
    DeleteTransportationImage(disabledInnImage);
    DeleteTransportationImage(currentInnImage);
    DeleteTransportationImage(hoveredInnImage);
}

// Compiler gap: not proven equal to the original (different: 79 of 269 trials agree. First difference: call #1 to 00000000: stack argument 4 is 0x10020000 in the original, 0x0 in the rebuilt). The game runs the original machine code for this function.
void TransportationWindow::DrawContents(void* drawingContext, Rect16* clip)
{
    CUIControl* control = static_cast<CUIControl*>(FindChildOfClass(MapControlId, g_uiControlClassName));
    short mapX = static_cast<short>(control->bounds[0] + 1);
    short mapY = static_cast<short>(control->bounds[1] + 1);
    CDC* renderer = static_cast<CDC*>(drawingContext);
    if (mapImage)
    {
        renderer->DrawBitmapRegion(mapImage, mapX, mapY, MapWidth, MapHeight, 0, 0, mapTransparentColor, 0);
    }
    for (unsigned int index = 0; index < inns.size(); ++index)
    {
        if (index == static_cast<unsigned int>(currentInnIndex) || inns[index].state == HiddenInn)
        {
            continue;
        }
        CBitmap* image = inns[index].state == OpenInn ? enabledInnImage : disabledInnImage;
        DrawTransportationMarker(renderer, image, inns[index], mapX, mapY, innTransparentColor);
    }
    DrawTransportationMarker(renderer, currentInnImage, inns[currentInnIndex], mapX, mapY, innTransparentColor);
    if (hoveredInnIndex != -1 && hoveredInnIndex != currentInnIndex)
    {
        DrawTransportationMarker(renderer, hoveredInnImage, inns[hoveredInnIndex], mapX, mapY, innTransparentColor);
    }
}

void TransportationWindow::HandleInputMessage(unsigned int message, unsigned int argument)
{
    if (message == SelectInnMessage)
    {
        CVXGameAdv* game = g_game ? static_cast<CVXGameAdv*>(g_game->CastTo(g_cvxGameAdvClassName)) : nullptr;
        int selectedIndex = hoveredInnIndex;
        if (selectedIndex == -1)
        {
            return;
        }
        if (selectedIndex == currentInnIndex)
        {
            delete this;
            return;
        }
        bool sameMap = inns[selectedIndex].mapFolder == inns[currentInnIndex].mapFolder;
        const stl::string& destinationName = inns.at(selectedIndex).name;
        if (sameMap)
        {
            game->CapturePartyAndApplyTransfer(stl::string(destinationName.begin(), destinationName.end()));
            delete this;
        }
        else
        {
            game->StoreTransferTextAndRequestMap(&inns.at(hoveredInnIndex).mapFolder,
                stl::string(destinationName.begin(), destinationName.end()));
        }
        return;
    }
    if (message == CancelTravelMessage)
    {
        delete this;
        return;
    }
    if (message != MouseMoveMessage)
    {
        CUIDialog::HandleInputMessage(message, argument);
        return;
    }

    CUIControl* control = static_cast<CUIControl*>(FindChildOfClass(MapControlId, g_uiControlClassName));
    Rect16 inner = {control->bounds[0], control->bounds[1], control->bounds[2], control->bounds[3]};
    ++inner.left;
    ++inner.top;
    Rect16 hitBounds = {inner.left, inner.top, static_cast<short>(inner.right - 1),
                       static_cast<short>(inner.bottom - 1)};
    Point16* mouse = reinterpret_cast<Point16*>(argument);
    if (!ContainsInnPoint(hitBounds, *mouse))
    {
        CUIDialog::HandleInputMessage(message, argument);
        return;
    }

    stl::string tooltip = g_gameLocalization->TranslateNoteText("Select an inn to visit or rightclick to cancel.", "");
    mouse->x = static_cast<short>(mouse->x - inner.left);
    mouse->y = static_cast<short>(mouse->y - inner.top);
    Rect16 area = {0, 0, enabledInnImage->width, enabledInnImage->height};
    Point16 center;
    if (hoveredInnIndex != -1)
    {
        const TransportationInn& oldInn = inns[hoveredInnIndex];
        int x = inner.left + oldInn.x;
        int y = inner.top + oldInn.y;
        area.GetCenter(&center);
        area.Translate(static_cast<short>(x - center.x), static_cast<short>(y - center.y));
        Invalidate(&area, 0);
    }
    hoveredInnIndex = -1;
    char buffer[4096];
    for (unsigned int index = 0; index < inns.size(); ++index)
    {
        TransportationInn& inn = inns[index];
        if (inn.state == HiddenInn)
        {
            continue;
        }
        area.GetCenter(&center);
        short deltaX = static_cast<short>(static_cast<short>(inn.x) - center.x);
        short deltaY = static_cast<short>(static_cast<short>(inn.y) - center.y);
        area.left = static_cast<short>(area.left + deltaX);
        area.right = static_cast<short>(area.right + deltaX);
        area.top = static_cast<short>(area.top + deltaY);
        area.bottom = static_cast<short>(area.bottom + deltaY);
        if (!ContainsInnPoint(area, *mouse))
        {
            continue;
        }
        int x = inner.left + inn.x;
        int y = inner.top + inn.y;
        Point16 newCenter;
        area.GetCenter(&newCenter);
        area.Translate(static_cast<short>(x - newCenter.x), static_cast<short>(y - newCenter.y));
        Invalidate(&area, 0);

        stl::string displayName;
        if (g_localAdventureLocalization)
        {
            displayName = g_localAdventureLocalization->TranslateNoteText(inns.at(index).displayName, "");
        }
        else
        {
            displayName = inns[index].displayName;
        }
        bool closed = inns[index].state == ClosedInn;
        const char* format = closed ? "This inn (%s1) is closed." :
            currentInnIndex == static_cast<int>(index) ? "Click this inn (%s1) to cancel." :
            "Click to visit this inn (%s1).";
        tooltip = TranslateFormat(g_gameLocalization, buffer, format, displayName);
        if (!closed)
        {
            hoveredInnIndex = index;
            break;
        }
    }
    tooltipText->SetText(reinterpret_cast<const unsigned char*>(tooltip.c_str()), 1);
}

void TransportationWindow::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    if (message == KeyEventReleasedMessage && static_cast<unsigned short>(key) == KeyEventEscapeKey)
    {
        delete this;
        return;
    }
    HandleTabNavigation(message, key, keyData);
}

__declspec(noinline) void ShowTransportationWindow(unsigned int context)
{
    if (!g_transportationWindow)
    {
        new TransportationWindow(g_uiRootWindow, reinterpret_cast<CVXTownHall*>(context));
    }
}

void CloseTransportationWindow()
{
    if (g_transportationWindow)
    {
        delete g_transportationWindow;
        g_transportationWindow = nullptr;
    }
}

StringRecord60::StringRecord60(const StringRecord60& source)
    : x(source.x), y(source.y), state(source.state), strings(source.strings), displayName(source.displayName),
      mapFolder(source.mapFolder), mapName(source.mapName)
{
}

StringRecord60* StringRecord60::Assign(const StringRecord60* source)
{
    x = source->x;
    y = source->y;
    state = source->state;
    strings = source->strings;
    displayName = source->displayName;
    mapFolder = source->mapFolder;
    mapName = source->mapName;
    return this;
}
