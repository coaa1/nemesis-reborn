#include "ui/SelectionRequirement.h"

#include "game/Building.h"
#include "game/ScriptAI.h"
#include "game/Settlement.h"
#include "resource/HandleObject.h"
#include "ui/ScriptInterface.h"
#include "ui/UserInput.h"
#include "world/MapObject.h"

namespace
{
const unsigned int UnrestrictedSelectionMask = 0x80000000u;
const unsigned int NoSelectionRequirement = 0xffffffffu;
const unsigned int BuildingObjectFlag = 0x00800000u;
const unsigned int NotSpecified = 0xffffffff;
const unsigned int AnySelectionAllowed = 0x80000000;

bool BelongsToUncapturableSettlement(const CVXScriptObj* object)
{
    if (!(object->dwFlags & BuildingObjectFlag))
    {
        return false;
    }

    const CVXBuilding* building = static_cast<const CVXBuilding*>(object);
    const CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(building->settlementId));
    return !settlement->canBeCaptured;
}

// The mask holds the diplomacy flags of which the selected object's owner must grant the current player at least one.
bool FirstSelectedObjectAllowsMask(unsigned int mask)
{
    const CVXScriptObj* selectedObject = g_userInput->GetFirstSelectedObject();
    if (selectedObject && (selectedObject->player->diplomacyFlags[g_game->currentPlayer->playerIndex] & mask))
    {
        return true;
    }
    if (mask & AnySelectionAllowed)
    {
        return true;
    }
    return selectedObject && BelongsToUncapturableSettlement(selectedObject);
}
}

SelectionRequirement::SelectionRequirement()
    : selectionMask(UnrestrictedSelectionMask),
      selectionMaskIndex(NoSelectionRequirement),
      requiredSelectionFlags(NoSelectionRequirement)
{
}

int SelectionRequirement::MatchesSelection()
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
    if (requiredSelectionFlags != NotSpecified &&
        (display->selectionFlags & requiredSelectionFlags) != requiredSelectionFlags)
    {
        return false;
    }

    const unsigned int mask =
        selectionMaskIndex == NotSpecified ? selectionMask : display->resourceStorage[selectionMaskIndex].playerMask;
    return FirstSelectedObjectAllowsMask(mask);
}

int IsSelectionMaskAllowed(unsigned int mask)
{
    return FirstSelectedObjectAllowsMask(mask);
}
