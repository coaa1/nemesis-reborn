#include "ui/ScriptInterface.h"

#include "app/Application.h"
#include "app/GameSession.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "base/Strings.h"
#include "editor/ConversationEditor.h"
#include "editor/EntityImport.h"
#include "editor/MapEditorGame.h"
#include "editor/TranslationExport.h"
#include "engine/Environment.h"
#include "engine/ScriptArguments.h"
#include "engine/ScriptBuiltins.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/AdventureGame.h"
#include "game/AnnouncementTable.h"
#include "game/ArmySquad.h"
#include "game/Building.h"
#include "game/Command.h"
#include "game/CommandRegistry.h"
#include "game/Gaika.h"
#include "game/GameSoundManager.h"
#include "game/GlobalAI.h"
#include "game/Hero.h"
#include "game/MessageCommand.h"
#include "game/ObjectSelection.h"
#include "game/Query.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptExecution.h"
#include "game/ScriptGaika.h"
#include "game/ScriptGame.h"
#include "game/ScriptItems.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjects.h"
#include "game/ScriptPlayers.h"
#include "game/ScriptQueries.h"
#include "game/ScriptSettlements.h"
#include "game/ScriptSquads.h"
#include "game/ScriptStrategicMap.h"
#include "game/ScriptUnits.h"
#include "game/ScriptUtilities.h"
#include "game/ScriptWaits.h"
#include "game/Settlement.h"
#include "game/Unit.h"
#include "game/Wagon.h"
#include "graphics/Bitmap.h"
#include "graphics/CursorManager.h"
#include "graphics/MemoryDC.h"
#include "platform/DirectoryEnumerator.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "ui/BasicGame.h"
#include "ui/ChooseDialog.h"
#include "ui/Dialog.h"
#include "ui/GameConsole.h"
#include "ui/InfoBar.h"
#include "ui/IngameChat.h"
#include "ui/MapDebugOverlay.h"
#include "ui/MapView.h"
#include "ui/MapViewportWindow.h"
#include "ui/MediaWindow.h"
#include "ui/MiniMapWindow.h"
#include "ui/NotesWindow.h"
#include "ui/NotificationManager.h"
#include "ui/SelectionController.h"
#include "ui/StatusVisible.h"
#include "ui/UserInput.h"
#include "ui/Window.h"
#include "world/MapObject.h"
#include "world/Path.h"
#include "world/TerrainView.h"
#include "world/Visible.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/list.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
enum SelectedObjectFlag
{
    SelectedUnitFlag = 1u << 22,
    SelectedBuildingFlag = 1u << 23
};

const short ScreenshotPixelFormat = 3;

enum ScriptValueType
{
    kScriptStringValue = 0x0b,
    kScriptObjectListValue = 0x17
};

#pragma pack(push, 1)
// An object list as it lies on the script stack: a temporary list belongs to no object, so its reference is null.
struct ScriptObjectListValue
{
    ScriptObjectReference owner;
    ScriptObjectList* objects;
};
#pragma pack(pop)

void PushNewString(ScriptStack& stack, const char* text)
{
    stack.Push(CreateScriptString(text));
    stack.PushCleanupRecord(kScriptStringValue);
}

enum
{
    ScriptValueString = 0x0b,
    ScreenshotCopyExtent = 32000
};

const unsigned int DefaultBitmapOptions = 0xffffffff;

// Only objects of this kind carry commands.
bool IsScriptObject(CObject* object)
{
    return object && object->CastTo(g_scriptObjClassName);
}

// The given text of the command that the running script's object executes, empty when there is none.
const char* GetRunningCommandText(const stl::string CommandDefinition::*commandText)
{
    const char* text = kEmptyTextLiteral;
    if (IsScriptObject(g_currentScriptObject))
    {
        const CVXCmd* running = static_cast<CVXScriptObj*>(g_currentScriptObject)->commands[0];
        if (running->command)
            text = (running->command->*commandText).c_str();
    }
    return text;
}

CBitmap* GetScreenBitmap()
{
    return static_cast<CDesktop*>(g_uiRootWindow)->owner->backingBitmap;
}

// Out of line so that the null check is kept although the object has been used before.
template<class T> static __declspec(noinline) void DeleteIfCreated(T* object)
{
    delete object;
}

constexpr int kPlayerCount = 16;
constexpr int kUpdateSelection = 1;
constexpr int kTerrainProjectionScale = 181;
constexpr int kTerrainProjectionShift = 8;
constexpr int kViewportAlignment = 4;
constexpr unsigned int kMusicPriority = 500;
constexpr unsigned int kSoundPriority = 300;
constexpr unsigned int kMusicCategory = 1;
constexpr unsigned int kSoundCategory = 6;
constexpr unsigned int kFullVolume = 100;
constexpr int kNonSpatialCoordinate = -1;

PlayerState* GetScriptPlayer(int playerNumber)
{
    int index = static_cast<int>(static_cast<unsigned int>(playerNumber) - 1u);
    return index < kPlayerCount ? &g_game->players[index] : nullptr;
}

bool IsWithinWorldBounds(const Point32& position)
{
    const Rect32& bounds = g_world->bounds;
    return position.x >= bounds.left && position.x <= bounds.right &&
        position.y >= bounds.top && position.y <= bounds.bottom;
}

Point32 GetRectangleCenter(const Rect32& rectangle)
{
    Point32 center;
    center.x = static_cast<int>(static_cast<unsigned int>(rectangle.left) + rectangle.right) / 2;
    center.y = static_cast<int>(static_cast<unsigned int>(rectangle.top) + rectangle.bottom) / 2;
    return center;
}

void OffsetRectangle(Rect32& rectangle, int dx, int dy)
{
    rectangle.left += dx;
    rectangle.right += dx;
    rectangle.top += dy;
    rectangle.bottom += dy;
}

void AlignViewport(Rect32& rectangle)
{
    int adjustment = static_cast<int>(0u - static_cast<unsigned int>(rectangle.left)) % kViewportAlignment;
    rectangle.left += adjustment;
    rectangle.right += adjustment;
}

int ProjectTerrainY(int y, int height)
{
    int projected = static_cast<int>(static_cast<unsigned int>(y) * kTerrainProjectionScale)
        >> kTerrainProjectionShift;
    return static_cast<int>(static_cast<unsigned int>(projected) - static_cast<unsigned int>(height));
}

enum : unsigned int
{
    UnitObjectFlag = 0x400000,
    HeroObjectFlag = 0x1000000,
    InvalidFollowedUnitId = 0xffff,
    GoldCargoType = 0
};

const int kFoodCargoType = 1;
const int kLastScriptPlayer = 16;
const unsigned int kMovieWindowFlag = 0x400;
const int kMovieWidth = 640;
const int kMovieHeight = 480;

enum
{
    ScriptVoid = 0,
    ScriptInteger = 1,
    ScriptPoint = 6,
    ScriptBoolean = 7,
    ScriptRectangle = 8,
    ScriptText = 11,
    ScriptUnit = 21,
    ScriptFollowList = 34
};

void ShowScriptAnnouncement(AnnouncementTable& table, ScriptString* key, ScriptString* value)
{
    stl::string valueText(value ? value->text : kEmptyTextLiteral);
    stl::string keyText(key->text);
    table.ShowAnnouncement(&keyText, &valueText);
}

void HideScriptAnnouncement(AnnouncementTable& table, const ScriptString* key)
{
    stl::string keyText(key->text);
    auto announcement = table.announcements.find(keyText);
    if (announcement != table.announcements.end())
        announcement->second.hidden = 1;
}

template<class Callback>
static unsigned int EncodeScriptCallback(Callback callback)
{
    return reinterpret_cast<unsigned int>(callback);
}

void RegisterScriptSignature(ScriptBindingRegistry* registry, unsigned int callback,
    const char* name, const char* signature)
{
    registry->RegisterFunctionFromSignature(callback, name, reinterpret_cast<const unsigned char*>(signature));
}

const int kMissingNotificationCoordinate = -1;
const unsigned int kMapProjectionScale = 181;
const int kMapProjectionShift = 8;
const unsigned int kUserNotificationFlags = ~0u;

void RegisterScriptBinding(
    ScriptBindingRegistry* registry, int (*callback)(ScriptStack&), const char* name, const char* signature)
{
    registry->RegisterFunctionFromSignature(
        reinterpret_cast<unsigned int>(callback), name, reinterpret_cast<const unsigned char*>(signature));
}

const unsigned int kUnitObjectFlag = 1u << 22;
const unsigned short NullScriptObjectHandle = 0xffff;
constexpr unsigned int unitObjectFlag = 0x400000;
constexpr unsigned int integerDrawingArgument = 1;
constexpr unsigned int dangerDrawingValue = 8;
constexpr int feedbackPlayer = 15;

enum
{
    DebugCommandStringValueType = 11,
    IntegerArgumentType = 1,
    DangerDisplayValue = 8,
    PointTypeShiftMask = 31,
    FeedbackPlayer = 15
};

const unsigned short ScriptStringValueType = 11;
const unsigned int kSelectionUpdate = 1;
const unsigned short kScriptString = 0xb;

void SelectSquadMembers(ArmySquad* squad)
{
    for (unsigned short handle : squad->units.objectIds)
    {
        CVXScriptObj* member = static_cast<CVXScriptObj*>(ResolveHandle(handle));
        if (member)
        {
            g_userInput->AddToSelection(member, kSelectionUpdate);
        }
    }
}

enum : unsigned int
{
    kScriptVoid = 0,
    kScriptInt = 1,
    kScriptBool = 7,
    kScriptSettlement = 27,
    kScriptSquadList = 40,
    kScriptSquad = 41,
    kScriptGaika = 42
};

constexpr int kChooseLatentParameter = 4;
constexpr int kViewportUpdateInterval = 50;
constexpr int kNearbyViewportDistance = 4096;

void OffsetViewport(Rect32& viewport, int dx, int dy)
{
    viewport.left += dx;
    viewport.top += dy;
    viewport.right += dx;
    viewport.bottom += dy;
}

using ScriptCallback = int (*)(ScriptStack&);

unsigned int ScriptCallbackAddress(ScriptCallback callback)
{
    return reinterpret_cast<unsigned int>(callback);
}

void RegisterScriptSignature(
    ScriptBindingRegistry& registry, ScriptCallback callback, const char* name, const char* signature)
{
    registry.RegisterFunctionFromSignature(
        ScriptCallbackAddress(callback), name, reinterpret_cast<const unsigned char*>(signature));
}

const unsigned int kUpdateSelectionOnClear = 1;

void AddSquadToSelection(const ArmySquad& squad)
{
    const stl::deque<unsigned short>& memberIds = squad.units.objectIds;
    for (stl::deque<unsigned short>::const_iterator memberId = memberIds.begin(); memberId != memberIds.end();
         ++memberId)
    {
        CVXUnit* member = static_cast<CVXUnit*>(ResolveHandle(*memberId));
        if (member)
        {
            g_userInput->AddToSelection(member, kUpdateSelectionOnClear);
        }
    }
}

enum AIScriptBindingType
{
    AIBindingVoid = 0,
    AIBindingInt = 1,
    AIBindingPoint = 6,
    AIBindingBool = 7,
    AIBindingString = 11,
    AIBindingObject = 20,
    AIBindingUnit = 21,
    AIBindingBuilding = 22,
    AIBindingObjectList = 23,
    AIBindingSettlement = 27,
    AIBindingSquadList = 40,
    AIBindingSquad = 41,
    AIBindingGaika = 42,
    AIBindingGate = 43,
    AIBindingTransportShip = 45,
    AIBindingIntReference = 0x101,
    AIBindingSquadListReference = 0x128
};

const unsigned short AIScriptValueAttributes = 4;
const int AIScrollLatentParameter = 12;

template<class Callback>
static unsigned int ScriptBindingCallback(Callback callback)
{
    return reinterpret_cast<unsigned int>(callback);
}

const unsigned char* ScriptBindingSignature(const char* signature)
{
    return reinterpret_cast<const unsigned char*>(signature);
}
}

int Script_MiniMap(ScriptStack& stack)
{
    if (g_miniMapWindow)
    {
        g_miniMapWindow->Invalidate(nullptr, 0);
        delete g_miniMapWindow;
        return 0;
    }

    CVXCmdMessage* message = new CVXCmdMessage;
    message->Submit(g_game->currentPlayer);
    message->text = kMiniMapCheatMessage;
    g_game->EnqueueLocalCommand(message);
    new MiniMapWindow(reinterpret_cast<unsigned int>(g_uiRootWindow));
    return 0;
}

int Script_GetSelection(ScriptStack& stack)
{
    ScriptObjectList* selectedObjects = new ScriptObjectList();
    stl::list<unsigned short>& selectedIds = g_userInput->GetSelection()->GetObjectIds();
    for (stl::list<unsigned short>::iterator id = selectedIds.begin(); id != selectedIds.end(); ++id)
        selectedObjects->objectIds.push_back(*id);
    ++selectedObjects->referenceCount;

    ScriptObjectListValue selection;
    selection.owner.handle = 0xffff;
    selection.owner.offset = 0;
    selection.objects = selectedObjects;
    stack.Push(selection);
    stack.PushCleanupRecord(kScriptObjectListValue);
    return 0;
}

int __fastcall Script_cmdparam(ScriptStack& stack, ...)
{
    const char* text = g_commandParameterOverride.c_str();
    if (g_commandParameterOverride == kEmptyTextLiteral)
        text = GetRunningCommandText(&CommandDefinition::requirements);

    PushNewString(stack, text);
    return 0;
}

int __fastcall Script_rollover(ScriptStack& stack, ...)
{
    const char* text = g_rolloverTextOverride.c_str();
    if (g_rolloverTextOverride == kEmptyTextLiteral)
        text = GetRunningCommandText(&CommandDefinition::controlText);

    PushNewString(stack, text);
    return 0;
}

int Script_Obj_Select(ScriptStack& stack)
{
    int playerNumber = stack.Pop<int>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::Select' called for an uninitialized or invalid object.");
        return 0;
    }
    if (object->IsDead())
    {
        ReportScriptError("The function 'Obj::Select' called for a dead object");
        return 0;
    }
    if (g_game->currentPlayer == GetScriptPlayer(playerNumber))
    {
        g_userInput->AddToSelection(object, kUpdateSelection);
    }
    return 0;
}

int Script_Obj_Deselect(ScriptStack& stack)
{
    int playerNumber = stack.Pop<int>();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::Deselect' called for an uninitialized or invalid object.");
        return 0;
    }
    if (g_game->currentPlayer == GetScriptPlayer(playerNumber))
    {
        g_userInput->RemoveFromSelection(object, kUpdateSelection);
    }
    return 0;
}

int Script_Obj_Deselect_2(ScriptStack& stack)
{
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'Obj::Deselect(all)' called for an uninitialized or invalid object.");
        return 0;
    }
    g_userInput->RemoveFromSelection(object, kUpdateSelection);
    return 0;
}

int Script_ClearSelection(ScriptStack& stack)
{
    const int playerIndex = static_cast<int>(static_cast<unsigned int>(stack.Pop<int>()) - 1u);
    PlayerState* player = playerIndex < 16 ? &g_game->players[playerIndex] : nullptr;
    if (g_game->currentPlayer == player)
    {
        g_userInput->ClearSelection(1u);
    }
    return 0;
}

int Script_ViewPos(ScriptStack& stack)
{
    Point32 center = GetRectangleCenter(g_mapView->viewport);
    Point32 position;
    stack.Push(*UnprojectTerrainPoint(&position, center.x, center.y));
    return 0;
}

void CenterViewOnWorldPoint(int x, int y, unsigned int lock)
{
    Point32 position = {x, y};
    if (!IsWithinWorldBounds(position))
    {
        return;
    }

    Rect32 viewport = g_mapView->viewport;
    int height = g_world->SampleHeight(&position);
    Point32 center = GetRectangleCenter(viewport);
    OffsetRectangle(viewport, position.x - center.x, ProjectTerrainY(position.y, height) - center.y);
    AlignViewport(viewport);
    g_mapView->SetViewport(viewport, 0);
    g_viewLocked = lock;
}

int Script_View(ScriptStack& stack)
{
    unsigned char lock = stack.Pop<unsigned char>();
    Point32 position = stack.Pop<Point32>();
    if (!IsWithinWorldBounds(position))
    {
        return 0;
    }

    Rect32 viewport = g_mapView->viewport;
    Point32 target = position;
    int height = g_world->SampleHeight(&target);
    int targetX = target.x;
    target.y = ProjectTerrainY(target.y, height);
    Point32 center;
    viewport.GetCenter(&center);
    viewport.Offset(targetX - center.x, target.y - center.y);
    AlignViewport(viewport);
    g_mapView->SetViewport(viewport, 0);
    g_viewLocked = lock;
    return 0;
}

int Script_PlayMusic(ScriptStack& stack)
{
    ScriptString* sound = stack.PopString();
    if (g_soundManager && sound->text[0])
    {
        g_soundManager->PlaySound(sound->text, kMusicPriority, kMusicCategory,
            kNonSpatialCoordinate, kNonSpatialCoordinate, 0, kFullVolume);
    }
    ReleaseScriptString(sound);
    return 0;
}

int Script_PlaySound(ScriptStack& stack)
{
    ScriptString* sound = stack.PopString();
    if (g_soundManager && sound->text[0])
    {
        g_soundManager->PlaySound(sound->text, kSoundPriority, kSoundCategory,
            kNonSpatialCoordinate, kNonSpatialCoordinate, 0, kFullVolume);
    }
    ReleaseScriptString(sound);
    return 0;
}

int Script_PlaySound_2(ScriptStack& stack)
{
    ScriptString* sound = stack.PopString();
    unsigned int playerIndex = stack.Pop<unsigned int>() - 1u;
    if (g_soundManager && sound->text[0] && playerIndex == g_game->currentPlayer->playerIndex)
    {
        g_soundManager->PlaySound(sound->text, 0, 0, -1, -1, 0, 100);
    }
    ReleaseScriptString(sound);
    return 0;
}

int Script_MusicPlaying(ScriptStack& stack)
{
    stack.Push<bool>(g_soundManager && static_cast<short>(g_soundManager->CountOccupiedSoundEntriesByType(1)) != 0);
    return 0;
}

int Script_ToggleFPS(ScriptStack& stack)
{
    g_showFpsStatus = !g_showFpsStatus;
    return 0;
}

int Script_BlockUserInput(ScriptStack& stack)
{
    g_userInput->SetInputEnabled(1, 1);
    if (GetInfoBarManager())
    {
        GetInfoBarManager()->RefreshPanels();
    }
    DestroyInfoBarManager();
    return 0;
}

int Script_UnblockUserInput(ScriptStack& stack)
{
    g_userInput->SetInputEnabled(0, 1);
    CreateInfoBarManager(g_statusFont);
    return 0;
}

int Script_SelAvgLevel(ScriptStack& stack)
{
    unsigned int totalLevel = 0;
    unsigned int unitCount = 0;
    ScriptObjectList selection;
    g_userInput->GetSelection()->CopySelectedObjectIds(&selection);
    for (unsigned short objectId : selection.objectIds)
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(objectId));
        if (object && (object->dwFlags & UnitObjectFlag))
        {
            totalLevel += static_cast<CVXUnit*>(object)->GetLevel();
            ++unitCount;
        }
    }
    stack.Push<unsigned int>(unitCount ? (totalLevel + (unitCount >> 1)) / unitCount : 1);
    return 0;
}

int Script_SelAvgFood(ScriptStack& stack)
{
    unsigned int totalFood = 0;
    unsigned int unitCount = 0;
    ScriptObjectList selection;
    g_userInput->GetSelection()->CopySelectedObjectIds(&selection);
    for (unsigned short objectId : selection.objectIds)
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(objectId));
        if (!object)
        {
            continue;
        }
        unsigned int flags = object->dwFlags;
        if (flags & UnitObjectFlag)
        {
            totalFood += static_cast<CVXUnit*>(object)->food;
            ++unitCount;
        }
        if (flags & HeroObjectFlag)
        {
            CVXHero* hero = static_cast<CVXHero*>(object);
            for (unsigned short memberId : hero->army.objectIds)
            {
                CVXUnit* member = static_cast<CVXUnit*>(ResolveHandle(memberId));
                if (member)
                {
                    totalFood += member->food;
                    ++unitCount;
                }
            }
        }
    }
    stack.Push<unsigned int>(unitCount ? (totalFood + (unitCount >> 1)) / unitCount : 0);
    return 0;
}

int Script_LockView(ScriptStack& stack)
{
    g_viewLocked = 1;
    return 0;
}

int Script_UnlockView(ScriptStack& stack)
{
    g_viewLocked = 0;
    return 0;
}

int Script_IsViewLocked(ScriptStack& stack)
{
    stack.Push<bool>(g_viewLocked != 0);
    return 0;
}

int Script_StartViewFollow(ScriptStack& stack)
{
    CVXUnit* unit = stack.PopObject<CVXUnit>();
    if (!unit)
    {
        ReportScriptError("Parameter #1 in function 'StartViewFollow' is uninitialized or invalid object.");
        return 0;
    }
    g_viewLocked = 1;
    g_followedUnitId = unit->Handle;
    return 0;
}

int Script_StartViewFollow_2(ScriptStack& stack)
{
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'StartViewFollow' called for an uninitialized or invalid object.");
        return 0;
    }
    ScriptObjectList* objects = static_cast<ScriptObjectList*>(query->GetResults());
    CVXMapObj* firstObject = static_cast<CVXMapObj*>(ResolveHandle(objects->objectIds[0]));
    CObject* objectInterface = firstObject;
    CVXUnit* unit = objectInterface ? static_cast<CVXUnit*>(objectInterface->CastTo(g_unitClassName)) : 0;
    if (IsNullOrDead(unit))
    {
        ReportScriptError("StartViewFollow: Named object is dead");
        g_followedUnitId = InvalidFollowedUnitId;
        return 0;
    }
    g_viewLocked = 1;
    g_followedUnitId = unit->Handle;
    query->Release();
    return 0;
}

int Script_StopViewFollow(ScriptStack& stack)
{
    g_viewLocked = 0;
    g_followedUnitId = InvalidFollowedUnitId;
    return 0;
}

int Script_SelectionGold(ScriptStack& stack)
{
    unsigned int totalGold = 0;
    if (g_userInput)
    {
        ObjectSelection* selection = g_userInput->GetSelection();
        if (selection->GetObjectCount() != 0)
        {
            auto selected = g_userInput->GetSelection()->objectIds.begin();
            while (selected != g_userInput->GetSelection()->objectIds.end())
            {
                CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(*selected));
                CObject* objectInterface = object;
                if (objectInterface)
                {
                    CVXWagon* wagon = static_cast<CVXWagon*>(objectInterface->CastTo(g_cvxWagonClassName));
                    if (wagon && wagon->cargoType == GoldCargoType)
                    {
                        totalGold += wagon->cargoAmount;
                    }
                }
                ++selected;
            }
        }
    }
    stack.Push<unsigned int>(totalGold);
    return 0;
}

int Script_SelectionFood(ScriptStack& stack)
{
    unsigned int totalFood = 0;
    if (g_userInput && g_userInput->GetSelection()->GetObjectCount() > 0)
    {
        for (auto selected = g_userInput->GetSelection()->objectIds.begin();
             selected != g_userInput->GetSelection()->objectIds.end(); ++selected)
        {
            CHandleObject* object = static_cast<CHandleObject*>(ResolveHandle(*selected));
            if (!object)
                continue;

            CVXWagon* wagon = static_cast<CVXWagon*>(object->CastTo(g_cvxWagonClassName));
            if (wagon && wagon->cargoType == kFoodCargoType)
                totalFood += wagon->cargoAmount;
        }
    }
    stack.Push(totalFood);
    return 0;
}

int Script_PlayMovie(ScriptStack& stack)
{
    ScriptString* movie = stack.PopString();
    if (g_ingameChatWindow)
        g_ingameChatWindow->Close();

    g_game->OnPlayerJoined(0);
    g_game->VisitDirtyRegionMask();
    g_userInput->SetInputEnabled(1, 1);
    g_userInput->ScheduleInterfaceBarsHide();
    if (g_soundManager)
        g_soundManager->StopAllSoundSlots();

    CDesktop* desktop = static_cast<CDesktop*>(g_uiRootWindow);
    CMemoryDC* surface = static_cast<CMemoryDC*>(desktop->owner->AcquireDrawingSurface(1));
    surface->FillRect(desktop->bounds, 0);
    desktop->owner->ReleaseDrawingSurface(surface,
        reinterpret_cast<const Rect16*>(desktop->bounds), 1);

    const bool addedWindowFlag = !desktop->HasFlags(kMovieWindowFlag);
    if (addedWindowFlag)
        desktop->ModifyFlags(kMovieWindowFlag, 0, 0);

    const int displayWidth = g_displayWidth;
    const int displayHeight = g_displayHeight;
    ConfigureDisplayViewport(1, kMovieWidth, kMovieHeight);
    const bool played = PlayMovie(movie->text) != 0;
    ConfigureDisplayViewport(1, displayWidth, displayHeight);

    if (addedWindowFlag)
        desktop->ModifyFlags(0, kMovieWindowFlag, 1);

    desktop->SetFocus(g_mapViewport);
    g_userInput->ScheduleInterfaceBarsShow();
    g_userInput->SetInputEnabled(0, 1);
    g_game->OnPlayerLeft(0);
    ReleaseScriptString(movie);
    stack.Push(played);
    return 0;
}

int RegisterGameScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_ViewPos), "ViewPos", "point");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_View), "View", "void, point ptWhere, bool bLock");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_PlayMusic), "PlayMusic", "void, str sound");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_PlaySound), "PlaySound", "void, str sound");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_PlaySound_2),
        "PlaySound", "void, int player, str sound");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_MusicPlaying), "MusicPlaying", "bool");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_SetSpeed), "SetSpeed", "void, int speed");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_GetSpeed), "GetSpeed", "int");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_TogglePause), "TogglePause", "void");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_Run), "_Run", "bool, str script");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_Run_2), "Run", "void, str script");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_Run_3), "Run", "void, str script, int i1");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_Run_4), "Run", "void, str script, int i1, int i2");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_Run_5),
        "Run", "void, str script, int i1, int i, int i3");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_Run_6),
        "Run", "void, str script, int i1, int i2, int i3, int i4");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_Run_7),
        "Run", "void, str script, int i1, int i2, int i3, int i4, int i5");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_Settlement_Run),
        "Settlement::Run", "void, Settlement set, str script");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_IRun), "IRun", "int, str script");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_IRun_2), "IRun", "int, str script, int i1");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_IRun_3), "IRun", "int, str script, int i1, int i2");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_IRun_4),
        "IRun", "int, str script, int i1, int i, int i3");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_IRun_5),
        "IRun", "int, str script, int i1, int i2, int i3, int i4");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_IRun_6),
        "IRun", "int, str script, int i1, int i2, int i3, int i4, int i5");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_ToggleFPS), "ToggleFPS", "void");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_GetConst), "GetConst", "int, str id");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_GetConstStr), "GetConstStr", "str, str id");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_rand), "rand", "int, int max");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_BlockUserInput), "BlockUserInput", "void");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_UnblockUserInput), "UnblockUserInput", "void");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_ExploreCircle),
        "ExploreCircle", "void, int PlayerID, point ptCenter, int radius");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_ExploreArea),
        "ExploreArea", "void, int PlayerID, str area");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_Party), "Party", "ObjList");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_GetTime), "GetTime", "int");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_EndGame), "EndGame", "void, int player, bool lose");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_IsMultiplayer), "IsMultiplayer", "bool");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_SelAvgLevel), "SelAvgLevel", "int");
    RegisterScriptSignature(registry, EncodeScriptCallback(Script_SelAvgFood), "SelAvgFood", "int");

    RegisterScriptFunction(registry, EncodeScriptCallback(Script_LockView), "LockView", ScriptVoid, 0);
    RegisterScriptFunction(registry, EncodeScriptCallback(Script_UnlockView), "UnlockView", ScriptVoid, 0);
    RegisterScriptFunction(registry, EncodeScriptCallback(Script_IsViewLocked), "IsViewLocked", ScriptBoolean, 0);
    RegisterScriptFunction(registry, EncodeScriptCallback(Script_StartViewFollow),
        "StartViewFollow", ScriptVoid, 1, ScriptUnit);
    RegisterScriptFunction(registry, EncodeScriptCallback(Script_StopViewFollow), "StopViewFollow", ScriptVoid, 0);
    RegisterScriptFunction(registry, EncodeScriptCallback(Script_StartViewFollow_2),
        "StartViewFollow", ScriptVoid, 1, ScriptFollowList);
    RegisterScriptFunction(registry, EncodeScriptCallback(Script_SetDifficulty),
        "SetDifficulty", ScriptVoid, 1, ScriptInteger);
    RegisterScriptFunction(registry, EncodeScriptCallback(Script_GetDifficulty), "GetDifficulty", ScriptInteger, 0);
    RegisterScriptFunction(registry, EncodeScriptCallback(Script_GetMapRect), "GetMapRect", ScriptRectangle, 0);
    RegisterScriptFunction(registry, EncodeScriptCallback(Script_MapName), "MapName", ScriptText, 0);
    RegisterLatentScriptFunction(registry, EncodeScriptCallback(Script_ChangeMap),
        "ChangeMap", 0, ScriptVoid, 2, ScriptText, ScriptText);
    RegisterScriptFunction(registry, EncodeScriptCallback(Script_SetNextSeason),
        "SetNextSeason", ScriptVoid, 1, ScriptText);
    RegisterScriptFunction(registry, EncodeScriptCallback(Script_GetTeamMilitaryScore),
        "GetTeamMilitaryScore", ScriptInteger, 1, ScriptInteger);
    RegisterScriptFunction(registry, EncodeScriptCallback(Script_GetTeamPowerScore),
        "GetTeamPowerScore", ScriptInteger, 1, ScriptInteger);
    RegisterScriptFunction(registry, EncodeScriptCallback(Script_GetTeamAchievementsScore),
        "GetTeamAchievementsScore", ScriptInteger, 1, ScriptInteger);
    RegisterScriptFunction(registry, EncodeScriptCallback(Script_GetTeamOverallScore),
        "GetTeamOverallScore", ScriptInteger, 1, ScriptInteger);
    RegisterScriptFunction(registry, EncodeScriptCallback(Script_GetVec),
        "GetVec", ScriptPoint, 3, ScriptPoint, ScriptPoint, ScriptInteger);
    RegisterScriptFunction(registry, EncodeScriptCallback(Script_IsPassable),
        "IsPassable", ScriptBoolean, 1, ScriptPoint);
    RegisterScriptFunction(registry, EncodeScriptCallback(Script_IsPassable3x3),
        "IsPassable3x3", ScriptBoolean, 1, ScriptPoint);
    RegisterScriptFunction(registry, EncodeScriptCallback(Script_SelectionGold), "SelectionGold", ScriptInteger, 0);
    RegisterScriptFunction(registry, EncodeScriptCallback(Script_SelectionFood), "SelectionFood", ScriptInteger, 0);
    RegisterScriptFunction(registry, EncodeScriptCallback(Script_NoTents), "NoTents", ScriptBoolean, 0);
    RegisterScriptFunction(registry, EncodeScriptCallback(Script_RandomOffset),
        "RandomOffset", ScriptPoint, 1, ScriptInteger);
    RegisterScriptFunction(registry, EncodeScriptCallback(Script_PlayMovie), "PlayMovie", ScriptBoolean, 1, ScriptText);
    RegisterScriptFunction(registry, EncodeScriptCallback(Script_Translate), "Translate", ScriptText, 1, ScriptText);
    RegisterScriptFunction(registry, EncodeScriptCallback(Script_Translatef),
        "Translatef", ScriptText, 2, ScriptText, ScriptText);
    RegisterScriptFunction(registry, EncodeScriptCallback(Script_Translatef_2),
        "Translatef", ScriptText, 3, ScriptText, ScriptText, ScriptText);
    RegisterScriptFunction(registry, EncodeScriptCallback(Script_Translatef_3),
        "Translatef", ScriptText, 4, ScriptText, ScriptText, ScriptText, ScriptText);
    RegisterLatentScriptFunction(registry, EncodeScriptCallback(Script_SaveAdventure),
        "SaveAdventure", 0, ScriptVoid, 1, ScriptText);
    return 0;
}

int Script_ShowAnnouncement(ScriptStack& stack)
{
    ScriptString* value = stack.PopString();
    ScriptString* key = stack.PopString();
    ShowScriptAnnouncement(g_announcementTables[0], key, value);
    ReleaseScriptString(key);
    ReleaseScriptString(value);
    return 0;
}

int Script_HideAnnouncement(ScriptStack& stack)
{
    ScriptString* key = stack.PopString();
    if (key)
        HideScriptAnnouncement(g_announcementTables[0], key);
    ReleaseScriptString(key);
    return 0;
}

int Script_ShowAnnouncement_2(ScriptStack& stack)
{
    ScriptString* value = stack.PopString();
    ScriptString* key = stack.PopString();
    const int player = stack.Pop<int>();
    if (player > 0 && player <= kLastScriptPlayer)
        ShowScriptAnnouncement(g_announcementTables[player], key, value);
    ReleaseScriptString(key);
    ReleaseScriptString(value);
    return 0;
}

int Script_HideAnnouncement_2(ScriptStack& stack)
{
    ScriptString* key = stack.PopString();
    const int player = stack.Pop<int>();
    if (key && player > 0 && player <= kLastScriptPlayer)
        HideScriptAnnouncement(g_announcementTables[player], key);
    ReleaseScriptString(key);
    return 0;
}

int RegisterAnnouncementAndPlayerStatusScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterScriptBinding(registry, Script_ShowAnnouncement, "ShowAnnouncement", "void, str key, str value");
    RegisterScriptBinding(registry, Script_HideAnnouncement, "HideAnnouncement", "void, str key");
    RegisterScriptBinding(registry, Script_ShowAnnouncement_2, "ShowAnnouncement", "void, int player, str key, str value");
    RegisterScriptBinding(registry, Script_HideAnnouncement_2, "HideAnnouncement", "void, int player, str key");
    RegisterScriptBinding(registry, Script_SetPlayerStatus, "SetPlayerStatus", "void, int player, int key, str value, bool important");
    RegisterScriptBinding(registry, Script_SetPlayerStatus_2, "SetPlayerStatus", "void, int player, int key, bool important");
    return 0;
}

int Script_ShowNotes(ScriptStack& stack)
{
    ShowNotes(stl::string(kEmptyTextLiteral));
    return 0;
}

int Script_ShowLastNotificationPos(ScriptStack& stack)
{
    if (!g_notificationManager)
    {
        return 0;
    }

    Point32 position = g_notificationManager->lastNotificationPosition;
    if (position.x == kMissingNotificationCoordinate || position.y == kMissingNotificationCoordinate)
    {
        return 0;
    }

    int height = g_world->SampleHeight(&position);
    position.y = (static_cast<int>(static_cast<unsigned int>(position.y) * kMapProjectionScale)
        >> kMapProjectionShift) - height;
    g_mapView->CenterOn(position.x, position.y, 0);
    return 0;
}

int Script_UserNotification(ScriptStack& stack)
{
    unsigned int player = stack.Pop<unsigned int>();
    Point32 position = stack.Pop<Point32>();
    ScriptString* message = stack.PopString();
    ScriptString* title = stack.PopString();
    if (player - 1 == static_cast<unsigned int>(g_game->currentPlayer->playerIndex))
    {
        ShowNotification(stl::string(title->text), stl::string(message->text),
            position.x, position.y, kUserNotificationFlags);
    }
    ReleaseScriptString(message);
    ReleaseScriptString(title);
    return 0;
}

int RegisterNotificationScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterScriptFunction(registry, reinterpret_cast<unsigned int>(Script_ShowLastNotificationPos), "ShowLastNotificationPos", ScriptVoid, 0);
    RegisterScriptFunction(
        registry, reinterpret_cast<unsigned int>(Script_UserNotification), "UserNotification", ScriptVoid, 4,
        ScriptText, ScriptText, ScriptPoint, ScriptInteger);
    return 0;
}

int Script_GenTransGame(ScriptStack& stack)
{
    ScriptString* language = stack.PopString();
    ExportGameTranslationTables(language->text);
    return 0;
}

int Script_MousePtm(ScriptStack& stack)
{
    stack.Push(g_userInput->placementPosition);
    return 0;
}

int Script_Goto(ScriptStack& stack)
{
    int y = stack.Pop<int>();
    int x = stack.Pop<int>();
    CenterViewOnWorldPoint(x, y, 0);
    return 0;
}

int Script_ToggleFD(ScriptStack& stack)
{
    if (ContainsFdEntry(DrawMapBitmaskOverlay))
    {
        RemoveFDEntries(DrawMapBitmaskOverlay);
    }
    else
    {
        AddFDEntry(DrawMapBitmaskOverlay);
    }

    Rect32 viewport = g_mapView->viewport;
    g_world->terrainView->RedrawArea(viewport);
    g_mapView->InvalidateRectangle(&g_mapView->viewport);
    return 0;
}

int Script_Catch(ScriptStack& stack)
{
    stack.PopObject<CVXScriptObj>();
    return 0;
}

int Script_RemakeVis(ScriptStack& stack)
{
    RebuildVisibleDecor();
    return 0;
}

int RegisterGameUtilityScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterScriptBinding(registry, Script_GenTransGame, "GenTransGame", "void, str Language");
    RegisterScriptBinding(registry, Script_MousePtm, "MousePtm", "point");
    RegisterScriptBinding(registry, Script_point_GetGAIKA, "point::GetGAIKA", "GAIKA, point pt");
    RegisterScriptBinding(registry, Script_Goto, "Goto", "void, int x, int y");
    RegisterScriptBinding(registry, Script_ToggleFD, "ToggleFD", "void");
    RegisterScriptBinding(registry, Script_Catch, "Catch", "void, Obj o");
    RegisterScriptBinding(registry, Script_point_ClampToMap, "point::ClampToMap", "point, point pt");
    RegisterScriptBinding(registry, Script_RemakeVis, "RemakeVis", "void");
    RegisterScriptBinding(registry, Script_HeroStats, "HeroStats", "void");
    RegisterScriptBinding(registry, Script_EqualHeroes, "EqualHeroes", "void");
    return 0;
}

int Script_pr(ScriptStack& stack)
{
    ScriptString* text = stack.PopString();
    PrintConsoleFormatted(g_game->console, "%s", text->text);
    ReleaseScriptString(text);
    return 0;
}

int Script_pr_2(ScriptStack& stack)
{
    int value = stack.Pop<int>();
    PrintConsoleFormatted(g_game->console, "%d", value);
    return 0;
}

int Script_pr_3(ScriptStack& stack)
{
    const bool value = stack.Pop<bool>();
    PrintConsoleFormatted(g_game->console, "%s", value ? "true" : "false");
    return 0;
}

int Script_cls(ScriptStack& stack)
{
    g_game->console->Clear();
    return 0;
}

int Script_Black(ScriptStack& stack)
{
    CDesktop* desktop = static_cast<CDesktop*>(g_uiRootWindow);
    g_blackFillPending = 1;
    desktop->InvalidateRect(desktop->bounds, nullptr, 1);
    static_cast<CDesktop*>(g_uiRootWindow)->RedrawInvalidRegions(0);
    return 0;
}

int Script_InvalidateAllToggle(ScriptStack& stack)
{
    g_forceFullViewRedraw = !g_forceFullViewRedraw;
    return 0;
}

int Script_ToggleInvRects(ScriptStack& stack)
{
    g_showDirtyRectangles = !g_showDirtyRectangles;
    return 0;
}

int Script_SetCursor(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    SelectCursor(name->text);
    ReleaseScriptString(name);
    return 0;
}

int Script_ShowSelectedObject(ScriptStack& stack)
{
    const unsigned char initializing = stack.Pop<unsigned char>();
    ChooseDialog** storage = stack.PopStorage<ChooseDialog*>();
    if (!initializing)
    {
        ChooseDialog* dialog = *storage;
        if (dialog->selectedText)
        {
            dialog->Invalidate(nullptr, 0);
            delete dialog;
        }
        return 0;
    }

    stl::string text;
    CVXPersistStreamDump stream(&text);
    g_userInput->GetFirstSelectedObject()->Persist(&stream);
    *storage = new ChooseDialog(g_uiRootWindow, "Selected Object", text.c_str());
    stack.Push(*storage);
    stack.Push(initializing);
    return 1;
}

int Script_SetPlayer(ScriptStack& stack)
{
    const int playerId = stack.Pop<int>();
    g_game->SetCurrentPlayer(playerId - 1);
    return 0;
}

int Script_CurPlayer(ScriptStack& stack)
{
    const int playerId = static_cast<int>(g_game->currentPlayer - g_game->players) + 1;
    stack.Push(playerId);
    return 0;
}

int Script_F5(ScriptStack& stack)
{
    g_mapView->RedrawMap();
    return 0;
}

int Script_Render(ScriptStack& stack)
{
    g_mapViewport->UpdateMapViewportRedraw();
    return 0;
}

int Script_ScreenShot(ScriptStack& stack)
{
    char filename[128];
    sprintf(filename, "frame%04d.bmp", g_screenshotFrameCounter++);

    CBitmap* image = new CBitmap;
    image->Create(GetScreenBitmap()->width, GetScreenBitmap()->height, ScreenshotPixelFormat, nullptr, 1, 0);

    CMemoryDC* canvas = new CMemoryDC(image);
    canvas->DrawBitmapRegion(GetScreenBitmap(), 0, 0, ScreenshotCopyExtent, ScreenshotCopyExtent, 0, 0,
                             DefaultBitmapOptions, 0);
    SaveBitmapToFile(filename, image, -1);

    DeleteIfCreated(canvas);
    DeleteIfCreated(image);
    return 0;
}

int Script_DebugSelected(ScriptStack& stack)
{
    ObjectSelection* selection = g_userInput->GetSelection();
    if (!selection->selectionKind)
    {
        PrintConsoleFormatted(g_game->console, "The first selected object is not an unit!!!");
        return 0;
    }

    CVXScriptObj* object = selection->GetFirstObject();
    if (!object || !(object->dwFlags & UnitObjectFlag))
    {
        PrintConsoleFormatted(g_game->console, "The first selected object is not an unit!!!");
        return 0;
    }

    FormatSharedString("[Hnd:%d, Pos:(%d,%d), Plr:%d, Cls:%s",
                       static_cast<unsigned int>(object->Handle), object->position.x, object->position.y,
                       object->player->playerIndex, object->definition->className.c_str());
    if (!object->GetScriptThreadState(0))
    {
        FormatSharedString(", NO SCRIPT RUNNING!!!]\n");
        return 0;
    }

    const char* scriptName = object->GetScriptThreadState(0)->scriptName;
    const int sourceLine = object->GetScriptThreadState(0)->context->sourceLine;
    FormatSharedString(", Scr:%s, Line:%d]\n", scriptName, sourceLine);
    return 0;
}

int Script_Save(ScriptStack& stack)
{
    CVXSPath path;
    path.IsDestinationFound();
    RequestSaveGame(stl::string(g_scriptLoadFilename));
    return 0;
}

int Script_Load(ScriptStack& stack)
{
    CVXSPath path;
    path.IsDestinationFound();
    RequestLoadGame(stl::string(g_scriptLoadFilename));
    return 0;
}

int Script_MousePos(ScriptStack& stack)
{
    Point16 position;
    g_keyboardInput->ReadCursorAndDispatchWindow(&position);
    PrintConsoleFormatted(g_game->console, "Mouse position: (%d,%d)", int(position.x), int(position.y));
    return 0;
}

int Script_ToggleVis(ScriptStack& stack)
{
    const int hidden = g_debugVisibilityToggle != 0;
    MapView* view = g_mapView;
    for (unsigned int bin = 0; bin < view->zBinCount; ++bin)
    {
        for (VisibleSortNode* node = view->zBinLists[bin]->head; node; node = node->next)
        {
            if (node->layerIndex)
                node->owner->SetHiddenState(hidden);
        }
    }
    g_debugVisibilityToggle = g_debugVisibilityToggle == 0;
    return 0;
}

int Script_Dlg(ScriptStack& stack)
{
    ScriptString* iniName = stack.PopString();
    InterfaceDialog* dialog = new InterfaceDialog(g_uiRootWindow);
    dialog->LoadFromFile(iniName->text, nullptr, nullptr, reinterpret_cast<unsigned int>(kDefaultDialogLoadArgument));
    dialog->Initialize();
    Rect16 bounds = {500, 500, 819, 699};
    dialog->SetBounds(&bounds, 1, 1);
    ReleaseScriptString(iniName);
    return 0;
}

int Script_selu(ScriptStack& stack)
{
    CVXScriptObj* selected = g_userInput->GetFirstSelectedObject();
    unsigned short handle = NullScriptObjectHandle;
    if (selected && (selected->dwFlags & SelectedUnitFlag))
    {
        handle = g_userInput->GetFirstSelectedObject()->Handle;
    }
    stack.PushHandle(handle);
    return 0;
}

int Script_selb(ScriptStack& stack)
{
    CVXScriptObj* selected = g_userInput->GetFirstSelectedObject();
    unsigned short handle = NullScriptObjectHandle;
    if (selected && (selected->dwFlags & SelectedBuildingFlag))
    {
        handle = g_userInput->GetFirstSelectedObject()->Handle;
    }
    stack.PushHandle(handle);
    return 0;
}

int Script_sels(ScriptStack& stack)
{
    CVXScriptObj* selected = g_userInput->GetFirstSelectedObject();
    unsigned short handle = NullScriptObjectHandle;
    if (selected && (selected->dwFlags & SelectedBuildingFlag))
    {
        selected = g_userInput->GetFirstSelectedObject();
        CVXBuilding* building = selected && (selected->dwFlags & SelectedBuildingFlag)
            ? static_cast<CVXBuilding*>(selected) : nullptr;
        CHandleObject* settlement = static_cast<CHandleObject*>(ResolveHandle(building->settlementId));
        handle = settlement->Handle;
    }
    stack.PushHandle(handle);
    return 0;
}

int Script_selsq(ScriptStack& stack)
{
    CVXScriptObj* selected = g_userInput->GetFirstSelectedObject();
    if (!selected || !(selected->dwFlags & unitObjectFlag))
    {
        stack.Push<unsigned int>(0);
        return 0;
    }

    selected = g_userInput->GetFirstSelectedObject();
    CVXUnit* unit = selected && (selected->dwFlags & unitObjectFlag) ? static_cast<CVXUnit*>(selected) : nullptr;
    stack.Push<unsigned int>(unit->squadId);
    return 0;
}

int Script_RedrawAll(ScriptStack& stack)
{
    CDesktop* desktop = static_cast<CDesktop*>(g_uiRootWindow);
    desktop->InvalidateRect(desktop->bounds, nullptr, 1);
    static_cast<CDesktop*>(g_uiRootWindow)->RedrawInvalidRegions(0);
    return 0;
}

int Script_AddFD(ScriptStack& stack)
{
    AddFDEntry(DrawMapBitmaskOverlay);
    g_world->terrainView->RedrawArea(g_mapView->viewport);
    g_mapView->InvalidateRectangle(&g_mapView->viewport);
    return 0;
}

int Script_Splash(ScriptStack& stack)
{
    ScriptString* section = stack.PopString();
    ScriptString* ini = stack.PopString();
    ShowSplash(ini->text, section->text);
    ReleaseScriptString(ini);
    ReleaseScriptString(section);
    return 0;
}

int Script_RemFD(ScriptStack& stack)
{
    RemoveFDEntries(DrawMapBitmaskOverlay);
    g_world->terrainView->RedrawArea(g_mapView->viewport);
    g_mapView->InvalidateRectangle(&g_mapView->viewport);
    return 0;
}

int Script_USR(ScriptStack& stack)
{
    ObjectSelection* selection = g_userInput->GetSelection();
    stl::list<CVXScriptObj*> objects;
    for (unsigned short handle : selection->objectIds)
        objects.push_back(static_cast<CVXScriptObj*>(ResolveHandle(handle)));

    if (objects.empty())
    {
        PrintConsoleFormatted(g_game->console, "UnitScriptRunning: no selection, man!");
        return 0;
    }
    for (CVXScriptObj* object : objects)
    {
        PrintConsoleFormatted(g_game->console, "unit %u(%s) is running %s",
            unsigned(object->Handle), object->definition->className.c_str(), object->method);
    }
    return 0;
}

int Script_ToggleLD(ScriptStack& stack)
{
    if (g_terrainRegionCallbacks)
    {
        for (const TerrainRegionCallback& callback : *g_terrainRegionCallbacks)
        {
            if (callback.invoke == DrawQueriedObjectCircles)
            {
                RemoveFDEntries(DrawQueriedObjectCircles);
                g_mapView->RedrawMap();
                return 0;
            }
        }
    }
    AddFDEntry(DrawQueriedObjectCircles);
    g_mapView->RedrawMap();
    return 0;
}

int Script_GAIKAFD(ScriptStack& stack)
{
    if (ContainsFdEntry(DrawRegionDebugOverlay))
    {
        RemoveFDEntries(DrawRegionDebugOverlay);
    }
    else
    {
        AddFDEntry(DrawRegionDebugOverlay);
    }

    g_globalAI->SaveDebugBitmap("GAIKA.debug.bmp");
    g_world->terrainView->RedrawArea(g_mapView->viewport);
    g_mapView->InvalidateRectangle(&g_mapView->viewport);
    return 0;
}

int Script_TogglePtDraw(ScriptStack& stack)
{
    const int pointType = stack.Pop<int>();
    g_ptDrawMask ^= 1u << (pointType & PointTypeShiftMask);
    g_mapView->InvalidateRectangle(&g_mapView->viewport);
    return 0;
}

int Script_DisablePtDraw(ScriptStack& stack)
{
    g_ptDrawMask = 0;
    g_mapView->InvalidateRectangle(&g_mapView->viewport);
    return 0;
}

int Script_EnablePtDraw(ScriptStack& stack)
{
    g_ptDrawMask = ~0u;
    g_mapView->InvalidateRectangle(&g_mapView->viewport);
    return 0;
}

int Script_DbgSel(ScriptStack& stack)
{
    CObject* selectedObject = g_userInput->GetFirstSelectedObject();
    if (!selectedObject)
        return 0;

    CVXUnit* selected = static_cast<CVXUnit*>(selectedObject->CastTo(g_unitClassName));
    if (!selected)
        return 0;

    CObject* foeObject = static_cast<CHandleObject*>(ResolveHandle(selected->foeHandle));
    CVXUnit* foe = foeObject ? static_cast<CVXUnit*>(foeObject->CastTo(g_unitClassName)) : nullptr;
    if (foe && foe->visibleObject)
    {
        foe->visibleObject->drawingArguments = TaggedArgumentList{};
        foe->visibleObject->drawingArgumentFlags = 0;
        foe->visibleObject->drawingArguments.Append(integerDrawingArgument, dangerDrawingValue);
        PrintConsoleFormatted(g_game->console, "Danger %d, Foe danger %d",
                              selected->targetSelectionPenalty, foe->targetSelectionPenalty);
    }
    else
    {
        PrintConsoleFormatted(g_game->console, "Danger %d", selected->targetSelectionPenalty);
    }

    CObject* selectedCommand = selected->GetCommand(0);
    if (!selectedCommand)
        return 0;

    CVXCmdPoint* command = static_cast<CVXCmdPoint*>(selectedCommand->CastTo(g_cvxCmdPointClassName));
    if (!command)
        return 0;

    CVXMapObj* feedback;
    g_objectClassRegistry->CreateObjectByName("Feedback", &feedback);
    static_cast<CVXScriptObj*>(feedback)->SetPlayer(feedbackPlayer);
    Point32 position = command->position;
    feedback->SetPosition(&position, 1, 1);
    return 0;
}

int Script_ShowEnvironment(ScriptStack& stack)
{
    ScriptStack suspendedStack = stack;
    bool create = stack.Pop<unsigned char>() != 0;
    ChooseDialog** dialog = stack.PopStorage<ChooseDialog*>();
    ScriptString* filter = stack.PopString();

    if (create)
    {
        *dialog = new ChooseDialog(g_uiRootWindow, "Environment",
                                   FormatEnvironmentEntries(filter->text, false).c_str());
        stack = suspendedStack;
        return 1;
    }

    if (!(*dialog)->selectedText)
    {
        stack = suspendedStack;
        return 1;
    }

    (*dialog)->Invalidate(nullptr, 0);
    delete *dialog;
    ReleaseScriptString(filter);
    return 0;
}

int Script_ShowSettlementEnvironment(ScriptStack& stack)
{
    ScriptStack suspendedStack = stack;
    bool create = stack.Pop<unsigned char>() != 0;
    ChooseDialog** dialog = stack.PopStorage<ChooseDialog*>();
    ScriptString* suffix = stack.PopString();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
        return 0;

    if (create)
    {
        char filter[256];
        sprintf(filter, "/%s/Settlement%d/%s", g_game->name.c_str(), settlement->settlementNumber, suffix->text);
        *dialog = new ChooseDialog(g_uiRootWindow, "Environment", FormatEnvironmentEntries(filter, false).c_str());
        stack = suspendedStack;
        return 1;
    }

    if (!(*dialog)->selectedText)
    {
        stack = suspendedStack;
        return 1;
    }

    (*dialog)->Invalidate(nullptr, 0);
    delete *dialog;
    ReleaseScriptString(suffix);
    return 0;
}

int Script_SearchEnvironment(ScriptStack& stack)
{
    ScriptStack arguments = stack;
    const bool create = arguments.Pop<bool>();
    ChooseDialog** dialog = arguments.PopStorage<ChooseDialog*>();
    ScriptString* searchText = arguments.PopString();
    if (create)
    {
        *dialog = new ChooseDialog(g_uiRootWindow, "Environment", FormatEnvironmentEntries(searchText->text, true).c_str());
        return 1;
    }

    ChooseDialog* completedDialog = *dialog;
    if (!completedDialog->selectedText)
        return 1;

    completedDialog->Invalidate(nullptr, 0);
    delete completedDialog;
    ReleaseScriptString(searchText);
    stack = arguments;
    return 0;
}

int Script_Choose(ScriptStack& stack)
{
    ScriptStack arguments = stack;
    const bool create = arguments.Pop<bool>();
    ChooseDialog** dialog = arguments.PopStorage<ChooseDialog*>();
    ScriptString* secondText = arguments.PopString();
    ScriptString* firstText = arguments.PopString();
    if (create)
    {
        *dialog = new ChooseDialog(g_uiRootWindow, firstText->text, secondText->text);
        ReleaseScriptString(secondText);
        ReleaseScriptString(firstText);
        return 1;
    }

    ChooseDialog* completedDialog = *dialog;
    const char* selectedText = completedDialog->selectedText;
    if (!selectedText)
        return 1;

    stack = arguments;
    stack.Push(CreateScriptString(selectedText));
    stack.PushCleanupRecord(ScriptStringValueType);
    completedDialog->Invalidate(nullptr, 0);
    delete completedDialog;
    return 0;
}

int Script_ListClasses(ScriptStack& stack)
{
    stl::string output(kEmptyTextLiteral);
    ClassListWriter writer;
    writer.output = &output;
    {
        stl::vector<ScriptClassDefinition*> classes;
        for (const auto& entry : g_objectClassRegistry->classes)
        {
            if (entry.first == entry.second->className.c_str())
                classes.push_back(entry.second);
        }
        stl::sort(classes.begin(), classes.end(),
            [](const ScriptClassDefinition* left, const ScriptClassDefinition* right)
            {
                return left->className < right->className;
            });
        for (ScriptClassDefinition* definition : classes)
            writer.AppendClassName(definition->className, definition);
    }
    stack.Push(CreateScriptString(output.c_str()));
    stack.PushCleanupRecord(ScriptStringValueType);
    return 0;
}

int Script_ListTerrains(ScriptStack& stack)
{
    stl::string text(kEmptyTextLiteral);
    for (unsigned int index = 0; index < g_game->terrainLayerCount; ++index)
    {
        text += g_game->terrainLayers[index].name;
        text += kDumpLineBreak;
    }
    stack.Push(CreateScriptString(text.c_str()));
    stack.PushCleanupRecord(ScriptStringValueType);
    return 0;
}

#pragma inline_depth(0)
int Script_ListFolder(ScriptStack& stack)
{
    ScriptString* folder = stack.PopString();
    stl::string names(kEmptyTextLiteral);
    DialogFileSearch search;
    if (!g_findFirst(&search, folder->text))
    {
        do
        {
            if (!names.empty())
            {
                names.append(kDumpLineBreak);
            }
            names.append(search.filename);
        } while (!g_findNext(&search));
    }
    ReleaseScriptString(folder);
    stack.Push(CreateScriptString(names.c_str()));
    stack.PushCleanupRecord(kScriptString);
    return 0;
}
#pragma inline_depth()

#pragma inline_depth(0)
int Script_ListFolderEx(ScriptStack& stack)
{
    ScriptString* suffix = stack.PopString();
    ScriptString* folder = stack.PopString();
    stl::string names(kEmptyTextLiteral);
    const unsigned int suffixLength = strlen(suffix->text);
    DialogFileSearch search;
    const char* status = g_findFirst(&search, folder->text);
    while (!status)
    {
        const unsigned int filenameLength = strlen(search.filename);
        const char* filenameSuffix = search.filename + filenameLength - suffixLength;
        if (CompareStringsIgnoreAsciiCase(
                reinterpret_cast<const unsigned char*>(filenameSuffix),
                reinterpret_cast<const unsigned char*>(suffix->text)) == 0)
        {
            if (!names.empty())
            {
                names.append(kDumpLineBreak);
            }
            names.append(search.filename);
        }
        status = g_findNext(&search);
    }
    ReleaseScriptString(folder);
    ReleaseScriptString(suffix);
    ScriptString* entries = CreateScriptString(names.c_str());
    stack.Push<ScriptString*>(entries);
    stack.PushCleanupRecord(kScriptString);
    return 0;
}
#pragma inline_depth()

int RegisterChoiceAndListingScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterLatentScriptFunction(
        registry, ScriptCallbackAddress(Script_Choose), "_Choose",
        kChooseLatentParameter, kScriptString, 2, kScriptString, kScriptString);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ListClasses), "_ListClasses", kScriptString, 0);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ListFolder), "_ListFolder",
        kScriptString, 1, kScriptString);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ListFolderEx), "_ListFolderEx",
        kScriptString, 2, kScriptString, kScriptString);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ListTerrains), "_ListTerrains", kScriptString, 0);
    return 0;
}

int Script_SelSquad(ScriptStack& stack)
{
    CVXScriptObj* selected = g_userInput->GetFirstSelectedObject();
    if (!selected)
    {
        return 0;
    }
    g_userInput->ClearSelection(kUpdateSelectionOnClear);
    if (!(selected->dwFlags & kUnitObjectFlag))
    {
        return 0;
    }
    const ArmySquad* squad = GetUnitSquad(static_cast<CVXUnit*>(selected));
    if (squad)
    {
        AddSquadToSelection(*squad);
    }
    return 0;
}

int Script_SelSquad_2(ScriptStack& stack)
{
    const unsigned int squadNumber = stack.Pop<unsigned int>();
    const unsigned int playerId = stack.Pop<unsigned int>();
    ArmySquad* squad = GetPlayerSquad(static_cast<int>(playerId - 1), squadNumber);
    if (!squad)
    {
        return 0;
    }

    g_userInput->ClearSelection(1u);
    SelectSquadMembers(squad);
    return 0;
}

int Script_SelSquadLeader(ScriptStack& stack)
{
    CVXScriptObj* selected = g_userInput->GetFirstSelectedObject();
    if (!selected)
    {
        return 0;
    }

    g_userInput->ClearSelection(kSelectionUpdate);
    if (!(selected->dwFlags & kUnitObjectFlag))
    {
        return 0;
    }

    ArmySquad* squad = GetUnitSquad(static_cast<CVXUnit*>(selected));
    if (!squad)
    {
        return 0;
    }

    CVXUnit* leader = squad->GetLeader();
    if (leader)
    {
        g_userInput->AddToSelection(leader, kSelectionUpdate);
    }
    return 0;
}

int Script_ViewGAIKA(ScriptStack& stack)
{
    const Rect32& viewport = g_mapView->viewport;
    const int centerX = (viewport.left + viewport.right) / 2;
    const int centerY = (viewport.top + viewport.bottom) / 2;
    Point32 worldPosition;
    UnprojectTerrainPoint(&worldPosition, centerX, centerY);
    unsigned int gaika = CVXGlobalAI::GetGaikaAtPosition(worldPosition.x, worldPosition.y);
    stack.Push<unsigned int>(static_cast<unsigned short>(gaika));
    return 0;
}

int Script_vg(ScriptStack& stack)
{
    int gaikaIndex = stack.Pop<int>();
    if (gaikaIndex <= 0 || !g_globalAI)
    {
        return 0;
    }
    GaikaRegion* gaika = g_globalAI->GetGaika(gaikaIndex);
    if (gaika)
    {
        CenterViewOnWorldPoint(gaika->seedPosition.x, gaika->seedPosition.y, 0);
        DumpAISettlement(gaikaIndex);
    }
    return 0;
}

int RegisterAIDebugScriptBindings(ScriptBindingRegistry* registry)
{
    RegisterScriptSignature(*registry, Script_SelSquad, "SelSquad", "void");
    RegisterScriptSignature(*registry, Script_SelSquad_2, "SelSquad", "void, int nPlayerID, int nSquad");
    RegisterScriptSignature(*registry, Script_SelSquadLeader, "SelSquadLeader", "void");
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_GAIKA_Dump), "GAIKA::Dump",
        kScriptVoid, 1, kScriptGaika);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Squad_Dump), "Squad::Dump",
        kScriptVoid, 1, kScriptSquad);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_SquadList_Dump), "SquadList::Dump",
        kScriptVoid, 1, kScriptSquadList);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_NothingToDo), "Breakpoint", kScriptVoid, 0);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_PrGAIKAStrat), "PrGAIKAStrat",
        kScriptVoid, 2, kScriptGaika, kScriptInt);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_ViewGAIKA), "ViewGAIKA", kScriptGaika, 0);
    RegisterScriptSignature(*registry, Script_vg, "vg", "void, int gaika");
    RegisterScriptSignature(*registry, Script_SS_STR, "SS_STR", "str, int state");
    RegisterScriptSignature(*registry, Script_GS_STR, "GS_STR", "str, int strat");
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Settlement_IsTeutonTent), "Settlement::IsTeutonTent",
        kScriptBool, 1, kScriptSettlement);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_AIV), "AIV", kScriptVoid, 1, kScriptInt);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_AIV_2), "AIV",
        kScriptVoid, 2, kScriptInt, kScriptString);
    RegisterScriptSignature(*registry, Script_DbgAI, "DbgAI", "void, int idPlayer");
    RegisterScriptSignature(*registry, Script_DbgArmy, "DbgArmy", "void, int idPlayer");
    RegisterScriptSignature(*registry, Script_dp, "dp", "void, int n");
    RegisterScriptSignature(*registry, Script_LsaStr, "LsaStr", "str, int lsa");
    return 0;
}

int Script_MoveViewport(ScriptStack& stack)
{
    ViewportMoveState* move = stack.PopStorage<ViewportMoveState>();
    if (move->initialize)
    {
        Point32 target = move->target;
        int height = g_world->SampleHeight(&target);
        move->target.x = target.x;
        move->target.y = (target.y * kTerrainProjectionScale >> kTerrainProjectionShift) - height;
        move->origin.x = (g_mapView->viewport.left + g_mapView->viewport.right) / 2;
        move->origin.y = (g_mapView->viewport.top + g_mapView->viewport.bottom) / 2;
        int dx = move->target.x - move->origin.x;
        int dy = move->target.y - move->origin.y;
        int distanceX = dx < 0 ? -dx : dx;
        int distanceY = dy < 0 ? -dy : dy;
        int delay = move->duration;
        if (distanceX <= kNearbyViewportDistance && distanceY <= kNearbyViewportDistance &&
            delay >= kViewportUpdateInterval)
        {
            delay = kViewportUpdateInterval;
        }
        *g_scriptYieldDelay = delay;
        move->startTime = g_game->commandTime;
        stack.Push(*move);
        return 1;
    }

    Rect32 viewport = g_mapView->viewport;
    int elapsed = static_cast<int>(g_game->commandTime - move->startTime);
    if (elapsed >= move->duration)
    {
        int dx = move->target.x - (viewport.left + viewport.right) / 2;
        int dy = move->target.y - (viewport.top + viewport.bottom) / 2;
        viewport.Offset(dx, dy);
        int playerIndex = g_game->currentPlayer->playerIndex;
        if (ParseCurrentScriptDecimalArgument() == playerIndex)
        {
            g_mapView->SetViewport(viewport, 0);
        }
        return 0;
    }

    int x = (move->target.x - move->origin.x) * elapsed / move->duration + move->origin.x;
    int y = (move->target.y - move->origin.y) * elapsed / move->duration + move->origin.y;
    int dx = x - (viewport.left + viewport.right) / 2;
    int dy = y - (viewport.top + viewport.bottom) / 2;
    OffsetViewport(viewport, dx, dy);
    int playerIndex = g_game->currentPlayer->playerIndex;
    if (ParseCurrentScriptDecimalArgument() == playerIndex)
    {
        g_mapView->SetViewport(viewport, 0);
    }
    int delay = move->duration - elapsed;
    if (delay > kViewportUpdateInterval)
    {
        delay = kViewportUpdateInterval;
    }
    *g_scriptYieldDelay = delay;
    stack.Push(*move);
    return 1;
}

int RegisterAIScriptBindings(ScriptBindingRegistry* registry)
{
    registry->RegisterType("Squad", AIBindingSquad, AIScriptValueAttributes,
        ScriptBindingCallback(Script_PushIntZero), ScriptBindingCallback(Script_PushInt),
        ScriptBindingCallback(SubtractFourFromUnsigned), ScriptBindingCallback(Script_PopIntAsBool), 0);
    registry->SetTypeRelatedTypeIndex(AIBindingSquad, AIBindingInt);
    registry->RegisterType("GAIKA", AIBindingGaika, AIScriptValueAttributes,
        ScriptBindingCallback(Script_PushIntZero), ScriptBindingCallback(Script_PushInt),
        ScriptBindingCallback(SubtractFourFromUnsigned), ScriptBindingCallback(Script_PopIntAsBool), 0);
    registry->SetTypeRelatedTypeIndex(AIBindingGaika, AIBindingInt);
    registry->RegisterType("SquadList", AIBindingSquadList, AIScriptValueAttributes,
        ScriptBindingCallback(AppendInvalidTokenAndAdvanceCursor),
        ScriptBindingCallback(CopyUnsignedWordAndAdvanceCursor), ScriptBindingCallback(PopAndReleaseSquadList), 0, 0);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_NumSquads), "NumSquads",
        AIBindingInt, 1, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GetSquad), "GetSquad",
        AIBindingSquad, 2, AIBindingInt, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Unit_GetSquad), "Unit::GetSquad",
        AIBindingSquad, 1, AIBindingUnit);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_Player), "Squad::Player",
        AIBindingInt, 1, AIBindingSquad);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_No), "Squad::No",
        AIBindingInt, 1, AIBindingSquad);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_Eval), "Squad::Eval",
        AIBindingInt, 1, AIBindingSquad);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_State), "Squad::State",
        AIBindingInt, 1, AIBindingSquad);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_SetState), "Squad::SetState",
        AIBindingVoid, 2, AIBindingSquad, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_StateTime), "Squad::StateTime",
        AIBindingInt, 1, AIBindingSquad);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_Size), "Squad::Size",
        AIBindingInt, 1, AIBindingSquad);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_SrcGAIKA), "Squad::SrcGAIKA",
        AIBindingGaika, 1, AIBindingSquad);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_DestGAIKA), "Squad::DestGAIKA",
        AIBindingGaika, 1, AIBindingSquad);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_GAIKAIn), "Squad::GAIKAIn",
        AIBindingGaika, 1, AIBindingSquad);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_Leader), "Squad::Leader",
        AIBindingUnit, 1, AIBindingSquad);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_Units), "Squad::Units",
        AIBindingObjectList, 1, AIBindingSquad);
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Squad_SetState_2),
        "Squad::SetState", ScriptBindingSignature("void, Squad sq, int nState, int nSetFlags, int nClrFlags"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Squad_ClrCmd),
        "Squad::ClrCmd", ScriptBindingSignature("void, Squad sq, int nState, int nSetFlags, int nClrFlags"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Squad_SetCmd),
        "Squad::SetCmd", ScriptBindingSignature("void, Squad sq, int nState, int nSetFlags, int nClrFlags, str cmd"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Squad_SetCmd_2),
        "Squad::SetCmd",
            ScriptBindingSignature("void, Squad sq, int nState, int nSetFlags, int nClrFlags, str cmd, point pt"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Squad_SetCmd_3),
        "Squad::SetCmd",
            ScriptBindingSignature("void, Squad sq, int nState, int nSetFlags, int nClrFlags, str cmd, Obj obj"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_ObjList_Siege),
        "ObjList::Siege", ScriptBindingSignature("void, ObjList ol, Obj target, int max_cats, int nSiegeState"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Squad_Siege),
        "Squad::Siege",
            ScriptBindingSignature("void, Squad sq, Obj target, int max_cats, int nSiegeState, int nAttackState"));
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_SendTo), "Squad::SendTo",
        AIBindingVoid, 3, AIBindingSquad, AIBindingGaika, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_AIDest), "Squad::AIDest",
        AIBindingGaika, 1, AIBindingSquad);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_OrderDest), "Squad::OrderDest",
        AIBindingGaika, 1, AIBindingSquad);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_DelOrder), "Squad::DelOrder",
        AIBindingVoid, 1, AIBindingSquad);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_GetFlags), "Squad::GetFlags",
        AIBindingInt, 1, AIBindingSquad);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_TestFlags), "Squad::TestFlags",
        AIBindingBool, 2, AIBindingSquad, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_SetFlags), "Squad::SetFlags",
        AIBindingVoid, 3, AIBindingSquad, AIBindingInt, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_Lock), "Squad::Lock",
        AIBindingVoid, 1, AIBindingSquad);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_Unlock), "Squad::Unlock",
        AIBindingVoid, 1, AIBindingSquad);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_LastFightTime),
        "Squad::LastFightTime", AIBindingInt, 1, AIBindingSquad);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_InHolder), "Squad::InHolder",
        AIBindingBool, 1, AIBindingSquad);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_pos), "Squad::pos",
        AIBindingPoint, 1, AIBindingSquad);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_health), "Squad::health",
        AIBindingInt, 1, AIBindingSquad);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_maxhealth), "Squad::maxhealth",
        AIBindingInt, 1, AIBindingSquad);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_food), "Squad::food",
        AIBindingInt, 1, AIBindingSquad);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_FoodComing), "Squad::FoodComing",
        AIBindingInt, 1, AIBindingSquad);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_SendFoodWagon),
        "Squad::SendFoodWagon", AIBindingBool, 3, AIBindingSquad, AIBindingInt, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_EvalAttach), "Squad::EvalAttach",
        AIBindingInt, 3, AIBindingSquad, AIBindingUnit, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_Count), "Squad::Count",
        AIBindingInt, 2, AIBindingSquad, AIBindingString);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Squad_HasFreedom), "Squad::HasFreedom",
        AIBindingBool, 1, AIBindingSquad);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKACount), "GAIKACount",
        AIBindingInt, 0);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_ID), "GetGAIKA",
        AIBindingGaika, 1, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GetGAIKA), "GetGAIKA",
        AIBindingGaika, 1, AIBindingObject);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GetGAIKA_2), "GetGAIKA",
        AIBindingGaika, 1, AIBindingPoint);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GetGAIKA_3), "GetGAIKA",
        AIBindingGaika, 2, AIBindingInt, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_LAIKA), "LAIKA", AIBindingGaika,
        2, AIBindingInt, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_ID), "GAIKA::ID",
        AIBindingInt, 1, AIBindingGaika);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_Empty), "GAIKA::Empty",
        AIBindingBool, 1, AIBindingGaika);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_Type), "GAIKA::Type",
        AIBindingInt, 1, AIBindingGaika);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_Center), "GAIKA::Center",
        AIBindingPoint, 1, AIBindingGaika);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_GetDestPoint),
        "GAIKA::GetDestPoint", AIBindingPoint, 2, AIBindingGaika, AIBindingUnit);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_settlement), "GAIKA::settlement",
        AIBindingSettlement, 1, AIBindingGaika);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_GetSquads), "GAIKA::GetSquads",
        AIBindingVoid, 2, AIBindingGaika, AIBindingSquadListReference);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_GetSquads_2), "GAIKA::GetSquads",
        AIBindingVoid, 3, AIBindingGaika, AIBindingSquadListReference, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_GetSquads_3), "GAIKA::GetSquads",
        AIBindingVoid, 4, AIBindingGaika, AIBindingSquadListReference, AIBindingInt, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_GetSquads_4), "GAIKA::GetSquads",
        AIBindingVoid, 5, AIBindingGaika, AIBindingSquadListReference, AIBindingInt, AIBindingInt,
        AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_Eval), "GAIKA::Eval",
        AIBindingInt, 2, AIBindingGaika, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_Eval_2), "GAIKA::Eval",
        AIBindingInt, 3, AIBindingGaika, AIBindingInt, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_Eval_3), "GAIKA::Eval",
        AIBindingInt, 4, AIBindingGaika, AIBindingInt, AIBindingInt, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_Eval_4), "GAIKA::Eval",
        AIBindingVoid, 6, AIBindingGaika, AIBindingInt, AIBindingInt, AIBindingIntReference,
        AIBindingIntReference, AIBindingIntReference);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_EvalNeighbors),
        "GAIKA::EvalNeighbors", AIBindingVoid, 7, AIBindingGaika, AIBindingInt, AIBindingInt,
        AIBindingIntReference, AIBindingIntReference, AIBindingIntReference, AIBindingBool);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_Count), "GAIKA::Count",
        AIBindingVoid, 6, AIBindingGaika, AIBindingInt, AIBindingInt, AIBindingIntReference,
        AIBindingIntReference, AIBindingIntReference);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_GetPriority), "GAIKA::GetPriority",
        AIBindingInt, 2, AIBindingGaika, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_GetLAIKA), "GAIKA::GetLAIKA",
        AIBindingInt, 2, AIBindingGaika, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_CalcPriority),
        "GAIKA::CalcPriority", AIBindingInt, 2, AIBindingGaika, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_SetPriority), "GAIKA::SetPriority",
        AIBindingVoid, 3, AIBindingGaika, AIBindingInt, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_Prioritized), "GAIKA::Prioritized",
        AIBindingBool, 2, AIBindingGaika, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_Explored), "GAIKA::Explored",
        AIBindingBool, 2, AIBindingGaika, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_Explore), "GAIKA::Explore",
        AIBindingVoid, 3, AIBindingGaika, AIBindingInt, AIBindingBool);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_CanExplore), "GAIKA::CanExplore",
        AIBindingBool, 2, AIBindingGaika, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_Revealed), "GAIKA::Revealed",
        AIBindingBool, 2, AIBindingGaika, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_LastSeen), "GAIKA::LastSeen",
        AIBindingInt, 2, AIBindingGaika, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_NoAttack), "GAIKA::NoAttack",
        AIBindingBool, 2, AIBindingGaika, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_SetNoAttack), "GAIKA::SetNoAttack",
        AIBindingVoid, 3, AIBindingGaika, AIBindingInt, AIBindingBool);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_NoRecruit), "GAIKA::NoRecruit",
        AIBindingBool, 2, AIBindingGaika, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_SetNoRecruit),
        "GAIKA::SetNoRecruit", AIBindingVoid, 3, AIBindingGaika, AIBindingInt, AIBindingBool);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_GetDistToPlayers),
        "GAIKA::GetDistToPlayers", AIBindingVoid, 5, AIBindingGaika, AIBindingInt, AIBindingIntReference,
        AIBindingIntReference, AIBindingIntReference);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_GetDistToArmies),
        "GAIKA::GetDistToArmies", AIBindingInt, 2, AIBindingGaika, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GAIKA_Count_2), "GAIKA::Count",
        AIBindingInt, 4, AIBindingGaika, AIBindingInt, AIBindingInt, AIBindingString);
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_GAIKA_MinNeed),
        "GAIKA::MinNeed", ScriptBindingSignature("int, GAIKA g, int idPlayer, int own,  int ally, int enemy"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_GAIKA_MaxNeed),
        "GAIKA::MaxNeed", ScriptBindingSignature("int, GAIKA g, int idPlayer, int own,  int ally, int enemy"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_GAIKA_Recruit),
        "GAIKA::Recruit", ScriptBindingSignature("int, GAIKA g, int idPlayer, int nMin, int nMax, int *nAvail"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_GAIKA_GetStrat),
        "GAIKA::GetStrat", ScriptBindingSignature("int, GAIKA g, int idPlayer"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_GAIKA_StratRunning),
        "GAIKA::StratRunning", ScriptBindingSignature("int, GAIKA g, int idPlayer"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_GAIKA_RunStrat),
        "GAIKA::RunStrat", ScriptBindingSignature("void, GAIKA g, int idPlayer, int Strat"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_GAIKA_AllEnemiesInHolder),
        "GAIKA::AllEnemiesInHolder", ScriptBindingSignature("bool, GAIKA g, int idPlayer"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_GAIKA_MilitaryPresence),
        "GAIKA::MilitaryPresence", ScriptBindingSignature("bool, GAIKA g, int idPlayer"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_GAIKA_Neighbors),
        "GAIKA::Neighbors", ScriptBindingSignature("int, GAIKA g"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_GAIKA_Neighbor),
        "GAIKA::Neighbor", ScriptBindingSignature("GAIKA, GAIKA g, int idx"));
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_SetNoAttack), "SetNoAttack",
        AIBindingVoid, 3, AIBindingString, AIBindingInt, AIBindingBool);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_SetNoRecruit), "SetNoRecruit",
        AIBindingVoid, 3, AIBindingString, AIBindingInt, AIBindingBool);
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_SetMAIKA), "SetMAIKA",
        ScriptBindingSignature("void, GAIKA gSrc, GAIKA gDst, GAIKA gMAIKA"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_DumpMAIKA), "DumpMAIKA",
        ScriptBindingSignature("void, int Src, int gDst, int gMAIKA"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_UnitsInHolderEval),
        "Settlement::UnitsInHolderEval", ScriptBindingSignature("int, Settlement s"));
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_SquadList_IsValid), "SquadList::IsValid",
        AIBindingBool, 1, AIBindingSquadList);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_SquadList_EOL), "SquadList::EOL",
        AIBindingBool, 1, AIBindingSquadList);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_SquadList_Rewind), "SquadList::Rewind",
        AIBindingBool, 1, AIBindingSquadList);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_SquadList_Next), "SquadList::Next",
        AIBindingBool, 1, AIBindingSquadList);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_SquadList_Cur), "SquadList::Cur",
        AIBindingSquad, 1, AIBindingSquadList);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_SquadList_Size), "SquadList::Size",
        AIBindingInt, 1, AIBindingSquadList);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_SquadList_Eval), "SquadList::Eval",
        AIBindingInt, 1, AIBindingSquadList);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_SquadList_Lock), "SquadList::Lock",
        AIBindingVoid, 1, AIBindingSquadList);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_SquadList_Unlock), "SquadList::Unlock",
        AIBindingVoid, 1, AIBindingSquadList);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_SquadList_Add), "SquadList::Add",
        AIBindingVoid, 2, AIBindingSquadListReference, AIBindingSquad);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_SquadList_Select), "SquadList::Select",
        AIBindingVoid, 2, AIBindingSquadList, AIBindingInt);
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_SquadList_Train),
        "SquadList::Train",
            ScriptBindingSignature("int, SquadList SL, int nTrainState, int nEnterState, int nStopOn, "
                "int nStartOn, Obj objEnter"));
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Settlement_NumTowers),
        "Settlement::NumTowers", AIBindingInt, 1, AIBindingSettlement);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Settlement_NumTowersBroken),
        "Settlement::NumTowersBroken", AIBindingInt, 1, AIBindingSettlement);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Settlement_NumGates),
        "Settlement::NumGates", AIBindingInt, 1, AIBindingSettlement);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Settlement_NumGatesBroken),
        "Settlement::NumGatesBroken", AIBindingInt, 1, AIBindingSettlement);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Settlement_EvalDefences),
        "Settlement::EvalDefences", AIBindingInt, 1, AIBindingSettlement);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Settlement_FindCatapultSpot),
        "Settlement::FindCatapultSpot", AIBindingPoint, 2, AIBindingSettlement, AIBindingPoint,
        AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Settlement_BestGate),
        "Settlement::BestGate", AIBindingGate, 2, AIBindingSettlement, AIBindingPoint);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Settlement_OpenAllGates),
        "Settlement::OpenAllGates", AIBindingVoid, 1, AIBindingSettlement);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Settlement_IdleAllGates),
        "Settlement::IdleAllGates", AIBindingVoid, 1, AIBindingSettlement);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Building_IsVeryBroken),
        "Building::IsVeryBroken", AIBindingBool, 1, AIBindingBuilding);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Settlement_CanBeCaptured_2),
        "Settlement::CanBeCaptured", AIBindingBool, 1, AIBindingSettlement);
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_IsStronghold),
        "Settlement::IsStronghold", ScriptBindingSignature("bool, Settlement s"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_IsVillage),
        "Settlement::IsVillage", ScriptBindingSignature("bool, Settlement s"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_IsOutpost),
        "Settlement::IsOutpost", ScriptBindingSignature("bool, Settlement s"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_IsShipyard),
        "Settlement::IsShipyard", ScriptBindingSignature("bool, Settlement s"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_IsAlly),
        "Settlement::IsAlly", ScriptBindingSignature("bool, Settlement s, int idPlayer"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_IsEnemy),
        "Settlement::IsEnemy", ScriptBindingSignature("bool, Settlement s, int idPlayer"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_IsOwn),
        "Settlement::IsOwn", ScriptBindingSignature("bool, Settlement s, int idPlayer"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_IsIndependent),
        "Settlement::IsIndependent", ScriptBindingSignature("bool, Settlement s"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_GetRel),
        "Settlement::GetRel", ScriptBindingSignature("int,  Settlement s, int idPlayer"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_MaxPopulation),
        "Settlement::MaxPopulation", ScriptBindingSignature("int,  Settlement s"));
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Settlement_SupplyCount),
        "Settlement::SupplyCount", AIBindingInt, 2, AIBindingSettlement, AIBindingString);
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_BestToSupply),
        "Settlement::BestToSupply", ScriptBindingSignature("Settlement, Settlement s"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_SettlementCount_2),
        "SettlementCount", ScriptBindingSignature("int,  point around, int dist, str class"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_FindRuins), "FindRuins",
        ScriptBindingSignature("Obj,  point around, int dist, int level"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Unit_BestTargetInGAIKA),
        "Unit::BestTargetInGAIKA", ScriptBindingSignature("Obj,  Unit u"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Unit_AI), "Unit::AI",
        ScriptBindingSignature("bool, Unit u"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_AIRun), "AIRun",
        ScriptBindingSignature("int,        str script"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_AIExecCmd), "AIExecCmd",
        ScriptBindingSignature("void,       Obj obj, str signature"));
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_IsAIShow), "IsAIShow",
        AIBindingVoid, 0);
    RegisterLatentScriptFunction(registry, ScriptBindingCallback(Script_MoveViewport),
        "ScrollTo", AIScrollLatentParameter, AIBindingVoid, 2, AIBindingPoint, AIBindingInt);
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_BestBarrack),
        "Settlement::BestBarrack", ScriptBindingSignature("Barrack,    Settlement s,   int nMinQueue"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_GetGaikaCenter),
        "GetGaikaCenter", ScriptBindingSignature("point,      int nGaika"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_GetSquadCenter),
        "GetSquadCenter", ScriptBindingSignature("point,      int nPlayerID,  int nSquad"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_FindBuilding),
        "Settlement::FindBuilding", ScriptBindingSignature("Building,   Settlement s, str base_class"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_FindResearchLab),
        "Settlement::FindResearchLab", ScriptBindingSignature("Building,   Settlement s, str strTech"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Building_IsBarrack),
        "Building::IsBarrack", ScriptBindingSignature("bool,       Building b"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_SetToIdx), "SetToIdx",
        ScriptBindingSignature("int,        Settlement pSet"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_IdxToSet), "IdxToSet",
        ScriptBindingSignature("Settlement, int nSetIdx"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_MaxSetIdx), "MaxSetIdx",
        ScriptBindingSignature("int"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_AIH_UnitBuilt),
        "AIH_UnitBuilt", ScriptBindingSignature("void,       Unit unit"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_AIGetPlayer),
        "AIGetPlayer", ScriptBindingSignature("int"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_AIO_SendSquad),
        "AIO_SendSquad", ScriptBindingSignature("void, int nSquad, int nGAIKA, int nWeight"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_AIO_Train), "AIO_Train",
        ScriptBindingSignature("void, int nSetIdx, str UnitType, int nCount, int nWeight"));
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_ViewSlot), "ViewSlot",
        AIBindingPoint, 0);
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Squadize), "Squadize",
        ScriptBindingSignature("void, ObjList ol, SquadList *sl, int nState"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_IsResearched),
        "IsResearched", ScriptBindingSignature("bool, Settlement set, str research"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_IsResearched_2),
        "IsResearched", ScriptBindingSignature("bool, int idPlayer,   str research"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_IsResearching),
        "IsResearching", ScriptBindingSignature("bool, Settlement set, str research"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_IsResearching_2),
        "IsResearching", ScriptBindingSignature("bool, int idPlayer,   str research"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_GetCmdCost), "GetCmdCost",
        ScriptBindingSignature("bool, str cmd,        int *gold, int *food"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_CanAfford),
        "Settlement::CanAfford", ScriptBindingSignature("bool, Settlement set, int gold,  int food"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_CanAfford_2),
        "Settlement::CanAfford", ScriptBindingSignature("bool, Settlement set, str cmd"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_CanAfford_3),
        "Settlement::CanAfford", ScriptBindingSignature("bool, Settlement set, str cmd,   int nCount"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_MaxAffordCount),
        "Settlement::MaxAffordCount", ScriptBindingSignature("int,  Settlement set, str cmd"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_CanResearch),
        "Settlement::CanResearch", ScriptBindingSignature("bool, Settlement set, str research"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_Research),
        "Settlement::Research", ScriptBindingSignature("void, Settlement set, str research"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_Reserve),
        "Settlement::Reserve", ScriptBindingSignature("int, Settlement set"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_StopReserving),
        "Settlement::StopReserving", ScriptBindingSignature("void, Settlement set"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_ReserveFor),
        "Settlement::ReserveFor", ScriptBindingSignature("bool, Settlement set, str tech, int percent"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_GoldSpentOnArmy),
        "Settlement::GoldSpentOnArmy", ScriptBindingSignature("int,  Settlement set"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_SpentGoldOnArmy),
        "Settlement::SpentGoldOnArmy", ScriptBindingSignature("void, Settlement set, int amount"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_GoldSpentOnTech),
        "Settlement::GoldSpentOnTech", ScriptBindingSignature("int,  Settlement set"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_SpentGoldOnTech),
        "Settlement::SpentGoldOnTech", ScriptBindingSignature("void, Settlement set, int amount"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_CheckTechBudget),
        "Settlement::CheckTechBudget", ScriptBindingSignature("bool, Settlement set, str tech, int budget"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_WaterLsa),
        "Settlement::WaterLsa", ScriptBindingSignature("int, Settlement set"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Settlement_LandLsa),
        "Settlement::LandLsa", ScriptBindingSignature("int, Settlement set"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_MilUnits), "MilUnits",
        ScriptBindingSignature("int, int idPlayer"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_MilEval), "MilEval",
        ScriptBindingSignature("int, int idPlayer"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_AllyMilUnits),
        "AllyMilUnits", ScriptBindingSignature("int, int idPlayer"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_AllyMilEval),
        "AllyMilEval", ScriptBindingSignature("int, int idPlayer"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_EnemyMilUnits),
        "EnemyMilUnits", ScriptBindingSignature("int, int idPlayer"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_EnemyMilEval),
        "EnemyMilEval", ScriptBindingSignature("int, int idPlayer"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_EnemyPlayersEval),
        "EnemyPlayersEval", ScriptBindingSignature("int, int idPlayer, int *pMinEval, int *pMaxEval, int *pAverEval"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Strongholds),
        "Strongholds", ScriptBindingSignature("int, int idPlayer"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_AllyStrongholds),
        "AllyStrongholds", ScriptBindingSignature("int, int idPlayer"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_EnemyStrongholds),
        "EnemyStrongholds", ScriptBindingSignature("int, int idPlayer"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Villages), "Villages",
        ScriptBindingSignature("int, int idPlayer"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_AllyVillages),
        "AllyVillages", ScriptBindingSignature("int, int idPlayer"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_EnemyVillages),
        "EnemyVillages", ScriptBindingSignature("int, int idPlayer"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Outposts), "Outposts",
        ScriptBindingSignature("int, int idPlayer"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_AllyOutposts),
        "AllyOutposts", ScriptBindingSignature("int, int idPlayer"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_EnemyOutposts),
        "EnemyOutposts", ScriptBindingSignature("int, int idPlayer"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Count), "Count",
        ScriptBindingSignature("int, int idPlayer, str class"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_AllyCount), "AllyCount",
        ScriptBindingSignature("int, int idPlayer, str class"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_EnemyCount), "EnemyCount",
        ScriptBindingSignature("int, int idPlayer, str class"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_GAIKA_LSA), "GAIKA::LSA",
        ScriptBindingSignature("int, GAIKA gaika"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_LSA_2), "LSA",
        ScriptBindingSignature("int, int x, int y"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_LSA_3), "LSA",
        ScriptBindingSignature("int, point pt"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Obj_LSA), "Obj::LSA",
        ScriptBindingSignature("int, Obj obj"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_CheckLsaPath),
        "CheckLsaPath", ScriptBindingSignature("int, int lsaSrc,   int lsaDst, int playerId"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Ships), "Ships",
        ScriptBindingSignature("int, int idPlayer, int lsa"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_EnemyShips), "EnemyShips",
        ScriptBindingSignature("int, int idPlayer, int lsa"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_AllyShips), "AllyShips",
        ScriptBindingSignature("int, int idPlayer, int lsa"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_ShipNeeds), "ShipNeeds",
        ScriptBindingSignature("int, int idPlayer, int lsa"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_ClrShipNeeds),
        "ClrShipNeeds", ScriptBindingSignature("void, int idPlayer, int lsa"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_IncShipNeeds),
        "IncShipNeeds", ScriptBindingSignature("void, int idPlayer, int lsa"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_IsWaterLsa), "IsWaterLsa",
        ScriptBindingSignature("bool, int lsa"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_AIAssist), "AIAssist",
        ScriptBindingSignature("void"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_AIStart), "AIStart",
        ScriptBindingSignature("void, int player"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_AIStart_2), "AIStart",
        ScriptBindingSignature("void, int player, str profile"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_AIStart_3), "AIStart",
        ScriptBindingSignature("void, int player, str profile, int difficulty"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_AIStop), "AIStop",
        ScriptBindingSignature("void, int player"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_NearestHospital),
        "NearestHospital", ScriptBindingSignature("GAIKA,      Squad sq"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_NearestStronghold),
        "NearestStronghold", ScriptBindingSignature("Settlement, point pt, int idPlayer, int fltPlayer"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_NearestStronghold_2),
        "NearestStronghold", ScriptBindingSignature("Settlement, point pt, int idPlayer"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_NearestStronghold_3),
        "NearestStronghold", ScriptBindingSignature("Settlement, point pt"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_NearestSet), "NearestSet",
        ScriptBindingSignature("Settlement, point pt, str type, int idPlayer, int fltPlayer"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_NearestSet_2),
        "NearestSet", ScriptBindingSignature("Settlement, point pt, str type, int idPlayer"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_NearestSet_3),
        "NearestSet", ScriptBindingSignature("Settlement, point pt"));
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GetSettlements), "GetSettlements",
        AIBindingObjectList, 2, AIBindingString, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Settlement_GetEconomyScript),
        "Settlement::GetEconomyScript", AIBindingInt, 2, AIBindingSettlement, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Settlement_RunEconomyScript),
        "Settlement::RunEconomyScript", AIBindingVoid, 2, AIBindingSettlement, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Settlement_EconomyScript),
        "Settlement::EconomyScript", AIBindingInt, 1, AIBindingSettlement);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Settlement_GetGaika),
        "Settlement::GetGaika", AIBindingGaika, 1, AIBindingSettlement);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Settlement_CancelSupply),
        "Settlement::CancelSupply", AIBindingVoid, 1, AIBindingSettlement);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Gate_Inside), "Gate::Inside",
        AIBindingBool, 2, AIBindingGate, AIBindingSquad);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Gate_Outside), "Gate::Outside",
        AIBindingBool, 2, AIBindingGate, AIBindingSquad);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Settlement_UpgradeBestBarrack),
        "Settlement::UpgradeBestBarrack", AIBindingBool, 2, AIBindingSettlement, AIBindingInt);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_Settlement_RepairAll),
        "Settlement::RepairAll", AIBindingVoid, 1, AIBindingSettlement);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_PrepareAiTransportShip),
        "PrepareAiTransportShip", AIBindingTransportShip, 5, AIBindingInt, AIBindingInt,
        AIBindingInt, AIBindingString, AIBindingPoint);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_CheckLP), "CheckLP",
        AIBindingVoid, 0);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_SendSquadToLsaX), "SendSquadToLsaX",
        AIBindingVoid, 0);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GetMouseXY), "GetMouseXY",
        AIBindingVoid, 0);
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_UType), "UType",
        ScriptBindingSignature("str,  int nType, int nRace"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_UTech), "UTech",
        ScriptBindingSignature("str,  int nType, int nRace"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_UTrainCmd), "UTrainCmd",
        ScriptBindingSignature("str,  int nType, int nRace"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_UEnabled), "UEnabled",
        ScriptBindingSignature("bool, int mask,  int bit"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_CheckUEnabled),
        "CheckUEnabled", ScriptBindingSignature("bool, int *mask, int idPlayer, int max, int nType, int nRace"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Squad_CalcGoAround),
        "Squad::CalcGoAround", ScriptBindingSignature("bool, Squad sq"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Squad_TakeNearbyItems),
        "Squad::TakeNearbyItems", ScriptBindingSignature("bool, Squad sq, int range"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Obj_HasItem),
        "Obj::HasItem", ScriptBindingSignature("bool, Obj obj,  str name"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Obj_UseItem),
        "Obj::UseItem", ScriptBindingSignature("bool, Obj obj,  str name"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_FindTeleport),
        "FindTeleport", ScriptBindingSignature("Obj, int player, point ptSrc, point ptDst"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Squad_UseTeleport),
        "Squad::UseTeleport", ScriptBindingSignature("bool, Squad sq, Obj tel, int state, str cmd, point pt"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Squad_InvadeThroughGate),
        "Squad::InvadeThroughGate", ScriptBindingSignature("void, Squad sq, Obj gate, int state"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Eval), "Eval",
        ScriptBindingSignature("void, int idPlayer, point pt, int range, int *own, int *ally, int *enemy"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_EvalGroup), "EvalGroup",
        ScriptBindingSignature("int, str group"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Unit_BestMDPos),
        "Unit::BestMDPos",
            ScriptBindingSignature("point, Unit this, int MDRange, int MinRange, int MaxRange, "
                "int MinEval, bool bProtectFriendly"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_Unit_BestProtPos),
        "Unit::BestProtPos",
            ScriptBindingSignature("Obj, Unit this, int Range, int MinRange, int MaxRange, int MinEval"));
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_IsProtected),
        "IsProtected", ScriptBindingSignature("bool, int player, point pos, str class"));
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_NeedTraining), "NeedTraining",
        AIBindingBool, 1, AIBindingInt);
    registry->RegisterFunctionFromSignature(ScriptBindingCallback(Script_GetCounterUnits),
        "GetCounterUnits", ScriptBindingSignature("void, Settlement pSet, IntArray *pW"));
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GetClassHealt), "GetClassHealt",
        AIBindingInt, 1, AIBindingString);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_GetTrainGold), "GetTrainGold",
        AIBindingInt, 1, AIBindingString);
    RegisterScriptFunction(registry, ScriptBindingCallback(Script_IsAIPlayer), "IsAIPlayer",
        AIBindingBool, 1, AIBindingInt);
    RegisterAIDebugScriptBindings(registry);
    Script_NothingToDo(*reinterpret_cast<ScriptStack*>(registry));
    Script_NothingToDo(*reinterpret_cast<ScriptStack*>(registry));
    RegisterAIConstantsAndScriptBindings();
    return 0;
}

int Script_IsAIShow(ScriptStack& stack)
{
    const int shownPlayerIndex = g_game->currentPlayer->playerIndex;
    const unsigned int requestedPlayerIndex = ParseCurrentScriptDecimalArgument();
    stack.Push<bool>(requestedPlayerIndex == static_cast<unsigned int>(shownPlayerIndex));
    return 0;
}
