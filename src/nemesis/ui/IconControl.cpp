#include "ui/IconControl.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "game/Building.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptAI.h"
#include "game/Settlement.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "resource/HandleObject.h"
#include "ui/Control.h"
#include "ui/HelpViewer.h"
#include "ui/InterfaceWindow.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/SelectionRequirement.h"
#include "ui/TextControl.h"
#include "ui/UserInput.h"
#include "ui/Window.h"
#include "world/MapObject.h"

#include "stl/string.h"

namespace
{
const unsigned int UnrestrictedPlayerMask = 0x80000000u;
const unsigned int AnySelectionFlags = 0xffffffffu;
const unsigned long NoSelectionEntry = 0xffffffffu;
const unsigned int HelpInputMessage = 0x122u;
const unsigned int SelectionChangedNotification = 0x17050001u;
const unsigned int SelectionUpdatedNotification = 0x17050002u;
const unsigned int HelpEntryState = 2u;
const int FullBitmapExtent = 32000;
const unsigned int InvalidBitmapPixel = 0xffffffffu;

const unsigned int AnySelectionCategory = 0xffffffff;
const unsigned int AlwaysDisplayed = 0x80000000;
const unsigned int BuildingObjectFlag = 0x00800000;

bool BelongsToUncapturableSettlement(CVXScriptObj* object)
{
    if (!(object->dwFlags & BuildingObjectFlag))
    {
        return false;
    }
    const CVXBuilding* building = static_cast<CVXBuilding*>(object);
    const CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
    return !settlement->canBeCaptured;
}

bool IsDisplayAllowed(const DisplaySettings& settings)
{
    if (!g_userInput)
    {
        return false;
    }
    const ScriptClassDefinition* display = g_userInput->GetSelectionDisplayClass();
    if (!display)
    {
        return false;
    }
    if (settings.categoryMask != AnySelectionCategory
        && (display->selectionFlags & settings.categoryMask) != settings.categoryMask)
    {
        return false;
    }

    const unsigned int allowedDiplomacy =
        settings.value == NoSelectionEntry ? settings.flags : display->resourceStorage[settings.value].playerMask;
    CVXScriptObj* selectedObject = g_userInput->GetFirstSelectedObject();
    if (selectedObject
        && (selectedObject->player->diplomacyFlags[g_game->currentPlayer->playerIndex] & allowedDiplomacy))
    {
        return true;
    }
    if (allowedDiplomacy & AlwaysDisplayed)
    {
        return true;
    }
    return selectedObject && BelongsToUncapturableSettlement(selectedObject);
}

SharedBitmap* FindEntryBitmap(unsigned long entryIndex)
{
    const ScriptClassDefinition* display = g_userInput->GetSelectionDisplayClass();
    if (!display)
    {
        return nullptr;
    }
    // No entry (all bits set) reads the slot just before the first one, as the original does.
    return display->resourceStorage[entryIndex].bitmap;
}

void DrawWholeBitmap(void* renderer, CBitmap* bitmap, const short* position, unsigned int transparentPixel)
{
    static_cast<CDC*>(renderer)->DrawBitmapRegion(
        bitmap, static_cast<unsigned short>(position[0]), static_cast<unsigned short>(position[1]),
        FullBitmapExtent, FullBitmapExtent, 0, 0, transparentPixel, 0);
}
}

SentinelIndexIconControl::SentinelIndexIconControl(
    CWindow* parentWindow, const void* initialBounds, unsigned int initialFlags, int id,
    unsigned long notificationTargetId)
    : CUIControl(parentWindow, initialBounds, initialFlags, id, notificationTargetId, nullptr),
      displaySettings{UnrestrictedPlayerMask, NoSelectionEntry, AnySelectionFlags},
      sampledPixelEnabled(0)
{
}

void SentinelIndexIconControl::Draw(void* renderer, Rect16* clipBounds)
{
    if (sampledPixelEnabled || IsDisplayAllowed(displaySettings))
    {
        DrawWholeBitmap(renderer, image, bounds, sampledPixel);
    }
}

int SentinelIndexIconControl::HitTest(const void* point)
{
    if (!sampledPixelEnabled && !IsDisplayAllowed(displaySettings))
    {
        return 0;
    }
    if (!CWindow::HitTest(point) || !image)
    {
        return 0;
    }

    Point16 imagePoint = *static_cast<const Point16*>(point);
    ScreenToLocal(&imagePoint);
    const unsigned int pixel =
        image->GetPixel(static_cast<unsigned short>(imagePoint.x), static_cast<unsigned short>(imagePoint.y));
    return pixel != sampledPixel && pixel != InvalidBitmapPixel;
}

SentinelIndexControl::SentinelIndexControl(
    CWindow* parentWindow, const void* initialBounds, unsigned int initialFlags, int unusedArgument)
    : CUIControl(parentWindow, initialBounds, initialFlags, 0, 0, nullptr),
      displaySettings{UnrestrictedPlayerMask, NoSelectionEntry, AnySelectionFlags}
{
}

void SentinelIndexControl::HandleInputMessage(unsigned int message, unsigned int argument)
{
    if (message == HelpInputMessage)
    {
        ScriptClassDefinition* display = g_userInput->GetSelectionDisplayClass();
        for (ScriptClassDefinition* candidate = display; candidate; candidate = candidate->parent)
        {
            const PackedScriptStorage& entry = candidate->resourceStorage[displaySettings.value];
            if (entry.state == HelpEntryState && entry.textScript)
            {
                display = candidate;
                break;
            }
        }

        const PackedScriptStorage& entry = display->resourceStorage[displaySettings.value];
        stl::string help(entry.help.begin(), entry.help.end());
        CObject* parentObject = parent;
        if (parentObject)
        {
            CVXInterfaceWnd* interfaceWindow =
                static_cast<CVXInterfaceWnd*>(parentObject->CastTo(g_cvxInterfaceWndClassName));
            if (interfaceWindow && interfaceWindow->IsInputIdle())
            {
                ShowHelp(help.data(), nullptr);
            }
        }
    }
    CUIControl::HandleInputMessage(message, argument);
}

int SentinelIndexControl::HitTest(const void* point)
{
    return IsDisplayAllowed(displaySettings) ? CWindow::HitTest(point) : 0;
}

void SentinelIndexControl::Draw(void* renderer, Rect16* clipBounds)
{
    if (!IsDisplayAllowed(displaySettings))
    {
        return;
    }
    SharedBitmap* entryBitmap = FindEntryBitmap(displaySettings.value);
    if (entryBitmap && IsDisplayAllowed(displaySettings))
    {
        DrawWholeBitmap(renderer, entryBitmap->GetBitmap(), bounds, InvalidBitmapPixel);
    }
}

int SentinelIndexIconControl::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<const WindowEvent*>(event);
    if (notification.notificationCode == SelectionChangedNotification ||
        notification.notificationCode == SelectionUpdatedNotification)
    {
        Invalidate(nullptr, 1);
    }
    return CUIControl::HandleEvent(event);
}
