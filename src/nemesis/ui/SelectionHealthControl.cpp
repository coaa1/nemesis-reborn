#include "ui/SelectionHealthControl.h"

#include "app/Application.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "base/Strings.h"
#include "editor/DefaultTool.h"
#include "game/Building.h"
#include "game/CommandRegistry.h"
#include "game/GameSettings.h"
#include "game/Item.h"
#include "game/ItemDefinitionLibrary.h"
#include "game/ItemHolder.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ObjectSelection.h"
#include "game/ScriptAI.h"
#include "game/SimulationCommand.h"
#include "game/Unit.h"
#include "game/UserCommand.h"
#include "graphics/Bitmap.h"
#include "graphics/Cursor.h"
#include "resource/HandleObject.h"
#include "resource/TranslationTable.h"
#include "ui/Control.h"
#include "ui/DragDrop.h"
#include "ui/GameConsole.h"
#include "ui/HelpViewer.h"
#include "ui/InfoBar.h"
#include "ui/InterfaceWindow.h"
#include "ui/MapView.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ObjectHighlight.h"
#include "ui/QueuedActionControl.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/SelectionRequirement.h"
#include "ui/SpecialsControl.h"
#include "ui/Window.h"
#include "world/MapObject.h"
#include "world/RandomMapGenerator.h"
#include "world/World.h"

#include "stl/string.h"

namespace
{
enum
{
    // Set in the diplomacy flags of players whose units and inventories may be commanded.
    DiplomacyShareControl = 0x20
};

const unsigned int UnitObjectFlag = 0x00400000u;
const int UnlimitedItemUses = -1;

unsigned short GetInventoryItemHandle(const QueueDisplayItem& item)
{
    return static_cast<unsigned short>(reinterpret_cast<unsigned int>(item.command));
}

const unsigned int SelectionChanged = 0x17050001u;
const unsigned int SelectionUpdated = 0x17050002u;
const unsigned int RefreshItemGlow = 0x1a0000ffu;
const unsigned int HiddenWindowFlag = 0x100u;
const unsigned int InventoryUseFlag = 0x400000u;
const unsigned int BuildingFlag = 0x800000u;
const unsigned int UnrestrictedSelectionMask = 0x80000000u;
const unsigned int ActivateItem = 1;
const unsigned int ShowInterfaceHelp = 7;
const unsigned int UseItem = 8;
const int ActivePlayerState = 1;

enum DiplomacyRelation
{
    kAlliedRelation = 0x01,
    kSharedControlRelation = 0x20
};

const unsigned int kUnitObjectFlag = 0x400000;
const char kDraggedItemPayload[] = "Item";

CVXMapObj* FindObjectUnderCursor(const Point16& cursor, Point32* projectedCursor)
{
    g_mapView->ScreenToProjectedMapPoint(projectedCursor, cursor.x, cursor.y);
    return g_mapView->FindObjectNearProjectedPoint(projectedCursor, nullptr);
}

CVXScriptObj* AsUnit(CVXMapObj* object)
{
    return object && (object->dwFlags & kUnitObjectFlag) ? static_cast<CVXScriptObj*>(object) : nullptr;
}

CVXScriptObj* AsScriptObject(CObject* object)
{
    return object ? static_cast<CVXScriptObj*>(object->CastTo(g_scriptObjClassName)) : nullptr;
}

CVXItemHolder* AsItemHolder(CObject* object)
{
    return object ? static_cast<CVXItemHolder*>(object->CastTo(g_cvxItemHolderClassName)) : nullptr;
}

bool GrantsToCurrentPlayer(const CVXScriptObj* unit, DiplomacyRelation relation)
{
    return (unit->player->diplomacyFlags[g_game->currentPlayer->playerIndex] & relation) != 0;
}

bool IsOwnedByCurrentPlayer(const CVXScriptObj* unit)
{
    return static_cast<const void*>(unit->player) == static_cast<const void*>(g_game->currentPlayer);
}

bool CanTakeFromHolder(const CVXScriptObj* recipient)
{
    return recipient && (IsOwnedByCurrentPlayer(recipient) || GrantsToCurrentPlayer(recipient, kSharedControlRelation));
}

bool CanReceiveItem(CVXScriptObj* recipient)
{
    if (recipient->IsDead() || !GrantsToCurrentPlayer(recipient, kAlliedRelation))
        return false;
    unsigned int capacity = recipient->GetItemCapacity();
    return recipient->GetItemCount() < capacity;
}
}

ItemInventoryControl::ItemInventoryControl(CWindow* parent)
    : QueuedActionControl(parent), glowPhase(0), glowSuspended(nullptr)
{
    new (&displaySettings) SelectionRequirement;
    itemDescription[0] = '\0';
    specialsControl = new CVXUISpecials(this, nullptr, 2, 0, 0, nullptr);
    specialsControl->LoadFromFile("gameini/infobar/Specials.ini");
}

ItemInventoryControl::~ItemInventoryControl()
{
    delete specialsControl;
    specialsControl = nullptr;
}

void ItemInventoryControl::PopulateSelectedObjectItems()
{
    ObjectSelection* selection = g_userInput->GetSelection();
    if (!selection)
    {
        return;
    }

    unsigned int processedCount = 0;
    for (unsigned short objectId : selection->objectIds)
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(objectId));
        for (unsigned int index = 0; index < object->GetItemCount(); ++index)
        {
            CVXItem* item = object->GetItem(index);
            QueueDisplayItem entry = {};
            entry.icon = item->definition->imageBitmap;
            entry.iconColorKeyEnabled = 1;
            entry.overlayBitmap = item == glowSuspended && glowPhase != 0 ? backGlowImage : backImage;
            entry.displayCount = item->remainingUses ? item->remainingUses : UnlimitedItemUses;
            entry.command = reinterpret_cast<CommandDefinition*>(static_cast<unsigned int>(item->Handle));
            AppendSelectionQueueItem(&entry);
            ++processedCount;
        }
    }

    if (processedCount == 0 && selection->GetObjectCount() == 1)
    {
        CVXScriptObj* object = selection->GetFirstObject();
        CVXUnit* unit = object && (object->dwFlags & UnitObjectFlag) ? static_cast<CVXUnit*>(object) : nullptr;
        specialsControl->SetUnit(unit);
    }
    else
    {
        specialsControl->Hide();
    }
}

int ItemInventoryControl::HandleEvent(void* event)
{
    const unsigned int code = static_cast<WindowEvent*>(event)->notificationCode;
    if (code >= SelectionChanged && code <= SelectionUpdated)
    {
        const bool active = reinterpret_cast<SelectionRequirement*>(&displaySettings)->MatchesSelection() != 0;
        if (active)
            ModifyFlags(0, HiddenWindowFlag, 1);

        items.clear();
        itemSequence = 0;
        if (active)
            PopulateSelectedObjectItems();
        else
            ModifyFlags(HiddenWindowFlag, 0, 1);

        Invalidate(nullptr, 1);
        if (!active)
            specialsControl->Hide();
    }
    else if (code == RefreshItemGlow)
    {
        for (int index = 0; index < GetItemCount(); ++index)
        {
            QueueDisplayItem* item = GetItem(index);
            if (ResolveHandle(GetInventoryItemHandle(*item)))
                return CUIControl::HandleEvent(event);

            if (!glowSuspended)
            {
                glowPhase = glowPhase == 0;
                item->overlayBitmap = glowPhase ? backGlowImage : backImage;
                Invalidate(nullptr, 1);
            }
        }
        const unsigned int now = g_keyboardInput->GetEventStamp();
        if (now - glowStartTime < glowPeriod)
            PostNotification(this, RefreshItemGlow, 0, 0, glowInterval);
    }
    return CUIControl::HandleEvent(event);
}

void ItemInventoryControl::HandleItemEvent(unsigned int index, unsigned int event)
{
    if (HasEnabledGameSettingsFlag())
        return;
    if (g_game->currentPlayer->status != ActivePlayerState)
        return;

    if (event == UseItem || event == ActivateItem)
    {
        ObjectSelection* selection = g_userInput->GetSelection();
        if (selection->CanControl())
        {
            QueueDisplayItem* entry = GetItem(index);
            CVXItem* item = static_cast<CVXItem*>(ResolveHandle(GetInventoryItemHandle(*entry)));
            if (!item)
                return;

            selection = g_userInput->GetSelection();
            CVXScriptObj* selectedObject = selection->GetFirstObject();
            if (selectedObject && (selectedObject->dwFlags & InventoryUseFlag) &&
                (item->HasFlag(2) || item->HasFlag(1) || item->HasFlag(0)))
            {
                CVXCmdUseItem* command = new CVXCmdUseItem;
                command->Submit(g_game->currentPlayer);
                command->handle = item->Handle;
                g_userInput->SetPendingCommand(command);
            }
        }
    }

    if (event == ShowInterfaceHelp)
    {
        stl::string helpText;
        const char* help = g_gameplayConfiguration->GetString("GamePlay", "UpperInterfaceHelp");
        if (help)
        {
            helpText = help;
            if (parent)
            {
                CVXInterfaceWnd* interfaceWindow =
                    static_cast<CVXInterfaceWnd*>(parent->CastTo(g_cvxInterfaceWndClassName));
                if (interfaceWindow && interfaceWindow->IsInputIdle())
                    ShowHelp(helpText.c_str(), nullptr);
            }
        }
    }

    if (index == static_cast<unsigned int>(-1))
    {
        itemDescription[0] = 0;
    }
    else
    {
        QueueDisplayItem* entry = GetItem(index);
        const unsigned int itemId = (index & 0xffff0000u) | GetInventoryItemHandle(*entry);
        CHandleObject* object = static_cast<CHandleObject*>(ResolveHandle(itemId));
        if (!object)
            return;

        CVXItem* item = static_cast<CVXItem*>(object->CastTo(kItemClassToken));
        if (!item)
            return;

        TranslateFormat(g_gameLocalization, itemDescription, "%s1\n%s2",
                        item->definition->id.c_str(), item->definition->description.c_str());
    }

    ConsoleTextLine* helpWindow = g_game->helpText;
    if (helpWindow && strcmp(helpWindow->text, itemDescription) != 0)
        helpWindow->SetText(itemDescription);
}

const char* ItemInventoryControl::GetText(int unused)
{
    return itemDescription;
}

CDDObject* InventoryDragSource::CreateDragObject(Point16* position)
{
    CVXScriptObj* holder = g_userInput->GetSelection()->GetFirstObject();
    if (!holder->definition->inventoryVisible)
    {
        return nullptr;
    }
    if (!(holder->player->diplomacyFlags[g_game->currentPlayer->playerIndex] & DiplomacyShareControl))
    {
        return nullptr;
    }

    ItemInventoryControl* control = CONTAINING_RECORD(this, ItemInventoryControl, selectionDisplayId);
    int itemIndex = control->HitTestItem(position);
    if (itemIndex == -1)
    {
        return nullptr;
    }
    CVXItem* item = static_cast<CVXItem*>(ResolveHandle(control->GetItem(itemIndex)->GetItemHandle()));
    if (!item || item->definition->auxiliaryValue)
    {
        return nullptr;
    }

    CCursor& cursor = control->dragCursor;
    CBitmap* bitmap = item->definition->imageBitmap->GetBitmap();
    cursor.image = bitmap;
    cursor.hotspotX = bitmap->width / 2;
    cursor.hotspotY = bitmap->height / 2;
    cursor.transparentIndex = bitmap->GetPixel(0, 0);

    CDDObject* dragObject = new CDDObject(reinterpret_cast<unsigned int>("Item"), &cursor,
                                          reinterpret_cast<unsigned int>(item), item->owner->Handle);
    unsigned int currentCursor = g_keyboardInput->GetCursorResourceId();
    dragObject->noTargetCursor = currentCursor;
    dragObject->rejectedDropCursor = currentCursor;
    dragObject->acceptedDropCursor = currentCursor;
    return dragObject;
}

void InventoryDragSource::CompleteDrag(void* object)
{
    CDDObject* dragObject = static_cast<CDDObject*>(object);
    static_cast<GameDesktop*>(g_uiRootWindow)->SubmitTranslatedDragBitmapBounds(
        reinterpret_cast<DragBitmapPlacement*>(dragObject->payloadArgument));
}

int ItemInventoryControl::DispatchToMatchingChild(int query)
{
    const unsigned int mask = displaySettings.flags;
    CVXScriptObj* selectedObject = g_userInput->GetFirstSelectedObject();
    if ((!selectedObject ||
         !(selectedObject->player->diplomacyFlags[g_game->currentPlayer->playerIndex] & mask)) &&
        !(mask & UnrestrictedSelectionMask))
    {
        if (!selectedObject || !(selectedObject->dwFlags & BuildingFlag))
        {
            return 0;
        }

        CVXBuilding* building = static_cast<CVXBuilding*>(selectedObject);
        CVXMapObj* settlement = static_cast<CVXMapObj*>(ResolveHandle(building->settlementId));
        if (settlement->dwFlags != 0)
        {
            return 0;
        }
    }
    return reinterpret_cast<int>(&selectionDisplayId);
}

int InventoryDragTarget::CanAcceptDrop(CDDObject* dragObject)
{
    InfoBarManager* infoBar = GetInfoBarManager();
    if (infoBar)
    {
        infoBar->DispatchPanelMouseEvent(0, reinterpret_cast<int*>(&dragObject->currentPosition));
        if (g_userInput->previewHidden)
            return 0;
    }

    highlightedObject = nullptr;
    Point32 projectedCursor;
    CVXMapObj* hitObject = FindObjectUnderCursor(dragObject->GetCursorPosition(), &projectedCursor);
    CVXScriptObj* target = AsScriptObject(hitObject);
    CVXScriptObj* giver = static_cast<CVXScriptObj*>(ResolveHandle(dragObject->GetDragType()));
    CVXItem* item = reinterpret_cast<CVXItem*>(dragObject->ReadFirstStoredDragWord());
    CVXScriptObj* unit = AsUnit(hitObject);
    CVXItemHolder* holder = AsItemHolder(hitObject);
    if (IsNullOrDead(giver))
        return 0;

    bool dropOnGround = false;
    if (AsItemHolder(giver))
    {
        if (!CanTakeFromHolder(unit))
            return 0;
    }
    else
    {
        if (unit && !CanReceiveItem(unit))
            return 0;
        dropOnGround = !unit && !holder;
        if (!dropOnGround && (IsNullOrDead(giver) || item->owner != giver || target == giver))
            return 0;
    }

    CVXCmdGiveItem* command = new CVXCmdGiveItem;
    command->Submit(g_game->currentPlayer);
    command->hGiver = giver->Handle;
    command->hItem = item->Handle;
    if (dropOnGround)
    {
        Point32 groundPosition(0, 0);
        command->destination = *UnprojectTerrainPoint(&groundPosition, projectedCursor.x, projectedCursor.y);
    }
    else
    {
        command->hTaker = target->Handle;
    }
    g_game->EnqueueLocalCommand(command);
    return 1;
}

int InventoryDragTarget::UpdateDragFeedback(CDDObject* dragObject)
{
    if (CompareStrings(reinterpret_cast<const unsigned char*>(dragObject->GetDragPayload()),
                       reinterpret_cast<const unsigned char*>(kDraggedItemPayload)) != 0)
        return 0;

    Point32 projectedCursor;
    CVXMapObj* hitObject = FindObjectUnderCursor(dragObject->GetCursorPosition(), &projectedCursor);
    CVXScriptObj* recipient = AsUnit(hitObject);
    const char* caption = "Give item to this unit";
    if (IsNullOrDead(recipient) || !GrantsToCurrentPlayer(recipient, kAlliedRelation))
    {
        recipient = AsItemHolder(hitObject);
        caption = recipient ? "Put item in holder" : "Drop item on the ground";
    }

    if (recipient && highlightedObject != hitObject)
        ApplyObjectHighlightSettings(recipient);
    highlightedObject = recipient ? hitObject : nullptr;

    g_game->helpText->SetText(g_gameLocalization->TranslateNoteText(caption, "").c_str());
    return recipient != nullptr;
}

void InitializeSharedInventoryDragEndpoint()
{
    new (&g_sharedInventoryDragEndpointVtable) InventoryDragTarget;
    atexit(DestroySharedInventoryDragEndpointAtExit);
}

void DestroySharedInventoryDragEndpointAtExit()
{
    g_sharedInventoryDragEndpointVtable.DragTargetEndpoint::~DragTargetEndpoint();
}
