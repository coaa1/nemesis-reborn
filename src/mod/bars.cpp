// The bar across the top of the screen has backgrounds 1600 pixels wide, once the widest screen there was. layout.cpp makes their
// controls as wide as the bar; here the plain part of the picture is repeated to fill them. (The bar's right end is a picture of its own.)

#include "ui/Button.h"
#include "ui/IconControl.h"

#include "base/Geometry.h"
#include "game/Building.h"
#include "game/PlayerState.h"
#include "game/ScriptAI.h"
#include "game/Settlement.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "resource/HandleObject.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/SelectionRequirement.h"
#include "ui/TextControl.h"
#include "ui/UserInput.h"
#include "ui/Window.h"
#include "world/MapObject.h"

namespace
{
const int BarWidth = 1600;
const int PlainFrom = 1000;                        // the picture is plain from PlainFrom to BarEnd
const int BarEnd = 1576;
const int FullBitmapExtent = 32000;
const unsigned int AnySelectionCategory = 0xffffffffu;
const unsigned long NoSelectionEntry = 0xffffffffu;
const unsigned int AlwaysDisplayed = 0x80000000u;
const unsigned int BuildingObjectFlag = 0x00800000u;
const unsigned int DisabledWindowFlag = 0x200;
const short DisabledButtonState = 4;

void DrawWide(CDC* renderer, CBitmap* image, const short* bounds, unsigned int width, unsigned int height,
              unsigned int sourceX, unsigned int sourceY, unsigned int transparentColor)
{
    renderer->DrawBitmapRegion(image, bounds[0], bounds[1], width, height, sourceX, sourceY, transparentColor, 0);
    if (bounds[2] - bounds[0] < BarWidth || !image)
        return;
    Rect16 picture;
    image->GetBounds(&picture);
    if (picture.right - picture.left + 1 != BarWidth)
        return;
    for (int at = bounds[0] + BarEnd; at <= bounds[2]; at += BarEnd - PlainFrom)
        renderer->DrawBitmapRegion(image, at, bounds[1], BarEnd - PlainFrom, height, PlainFrom, sourceY, transparentColor, 0);
}
}

// ---- a picture shown only while the selected unit or building has what it stands for
void SentinelIndexIconControl::Draw(void* renderer, Rect16* unusedBounds)
{
    if (!sampledPixelEnabled) {
        if (!g_userInput)
            return;
        ScriptClassDefinition* display = g_userInput->GetSelectionDisplayClass();
        if (!display)
            return;
        if (displaySettings.categoryMask != AnySelectionCategory &&
            (display->selectionFlags & displaySettings.categoryMask) != displaySettings.categoryMask)
            return;
        unsigned int allowedDiplomacy = displaySettings.value == NoSelectionEntry ? displaySettings.flags :
            display->resourceStorage[displaySettings.value].playerMask;
        CVXScriptObj* selected = g_userInput->GetFirstSelectedObject();
        if (!(selected && (selected->player->diplomacyFlags[g_game->currentPlayer->playerIndex] & allowedDiplomacy)) &&
            !(allowedDiplomacy & AlwaysDisplayed)) {
            if (!selected || !(selected->dwFlags & BuildingObjectFlag))
                return;
            const CVXBuilding* building = static_cast<CVXBuilding*>(selected);
            if (static_cast<CVXSettlement*>(ResolveHandle(building->settlementId))->canBeCaptured)
                return;
        }
    }
    DrawWide(static_cast<CDC*>(renderer), image, bounds, FullBitmapExtent, FullBitmapExtent, 0, 0, sampledPixel);
}

// ---- a picture
void CUIButton::Draw(void* renderer, Rect16* unusedBounds)
{
    short state = interactionState;
    if (HasFlags(DisabledWindowFlag))
        state = DisabledButtonState;
    if (image) {
        const unsigned short width = frameWidth, height = frameHeight;
        DrawWide(static_cast<CDC*>(renderer), image, bounds, width, height, stateFrameMap[state] * width,
                 static_cast<unsigned short>(value * height), transparentColor);
    }
}
