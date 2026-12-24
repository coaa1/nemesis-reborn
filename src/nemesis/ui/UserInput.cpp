#include "ui/UserInput.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "editor/DefaultTool.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptStack.h"
#include "game/CommandPump.h"
#include "game/CommandRegistry.h"
#include "game/GameSettings.h"
#include "game/GameSoundManager.h"
#include "game/Hero.h"
#include "game/Item.h"
#include "game/MultiplayerGame.h"
#include "game/ObjectSelection.h"
#include "game/PlayerScripts.h"
#include "game/PlayerState.h"
#include "game/Query.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "game/ScriptObjects.h"
#include "game/ScriptQueries.h"
#include "game/ScriptWaits.h"
#include "game/SelectionCommand.h"
#include "game/Unit.h"
#include "game/UserCommand.h"
#include "game/Wagon.h"
#include "game/WaitManager.h"
#include "graphics/CursorManager.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "ui/BasicGame.h"
#include "ui/CommandInterface.h"
#include "ui/DiplomacyWindow.h"
#include "ui/GameConsole.h"
#include "ui/GameMenu.h"
#include "ui/HelpViewer.h"
#include "ui/InfoBar.h"
#include "ui/IngameChat.h"
#include "ui/InterfaceCommand.h"
#include "ui/InterfaceWindow.h"
#include "ui/LoadGameDialog.h"
#include "ui/MapView.h"
#include "ui/MultiplayerLobby.h"
#include "ui/NotesWindow.h"
#include "ui/ObjectHighlight.h"
#include "ui/ObjectPicking.h"
#include "ui/OptionsDialog.h"
#include "ui/SaveGameDialog.h"
#include "ui/ScriptConversation.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/StatisticsWindow.h"
#include "ui/Window.h"
#include "ui/ZoomMapView.h"
#include "world/Area.h"
#include "world/EntityResource.h"
#include "world/MapObject.h"
#include "world/Path.h"
#include "world/RandomMapGenerator.h"
#include "world/TerrainPassability.h"
#include "world/Visible.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/list.h"
#include "stl/map.h"
#include "stl/memory.h"
#include "stl/string.h"

namespace
{
enum
{
    GaulFaction,
    RomanFaction,
    CarthaginianFaction,
    IberianFaction,
    ControllerEventKind = 3,
    InterfaceRefreshInterval = 400,
    SelectionRefreshNotificationCode = 0x17050012,
    InterfaceRefreshNotification = 0x17050014,
    InterfaceBarHeight = 80,
    CommandBarHeight = 54
};

const char* GetTextEnd(const char* text)
{
    while (*text)
    {
        ++text;
    }
    return text;
}

const char* GetEmptySelectionMenuFile(unsigned int faction)
{
    switch (faction)
    {
    case RomanFaction:
        return kRomanEmptySelectionMenuFile;
    case CarthaginianFaction:
        return kCarthaginianEmptySelectionMenuFile;
    case IberianFaction:
        return kIberianEmptySelectionMenuFile;
    default:
        return kGaulEmptySelectionMenuFile;
    }
}

struct FactionInterfaceFiles
{
    const char* imageDirectory;
    const char* infoBarFile;
    const char* commandBarFile;
};

FactionInterfaceFiles GetFactionInterfaceFiles(int faction)
{
    FactionInterfaceFiles files;
    switch (faction)
    {
    case RomanFaction:
        files.imageDirectory = kRomanCommandBarImageDirectory;
        files.commandBarFile = kRomanCommandBarFile;
        files.infoBarFile = kRomanInfoBarFile;
        break;
    case CarthaginianFaction:
        files.imageDirectory = kCarthaginianCommandBarImageDirectory;
        files.commandBarFile = kCarthaginianCommandBarFile;
        files.infoBarFile = kCarthaginianInfoBarFile;
        break;
    case IberianFaction:
        files.imageDirectory = kIberianCommandBarImageDirectory;
        files.commandBarFile = kIberianCommandBarFile;
        files.infoBarFile = kIberianInfoBarFile;
        break;
    default:
        files.imageDirectory = kGaulCommandBarImageDirectory;
        files.commandBarFile = kGaulCommandBarFile;
        files.infoBarFile = kGaulInfoBarFile;
        break;
    }
    return files;
}

enum
{
    ActionRefreshNotification = 0x17050013,
    RestoredPlayerState = 1,
    RestoredSelectionSoundPriority = 4500,
    RestoredSelectionSoundCategory = 7,
    RestoredSelectionSoundVolume = 100
};

#pragma pack(push, 1)
struct UserInputTimedEvent
{
    unsigned short sourceType;
    UserInput* source;
    unsigned short targetType;
    UserInput* target;
    unsigned int message;
    unsigned int argument;
    unsigned int extra;
    unsigned int startTime;
    unsigned int endTime;
};
#pragma pack(pop)

enum : unsigned int
{
    ShowInterfaceBars = 0x17050002,
    HideInterfaceBars = 0x17050003,
    RepeatMapInput = 0x17050012,
    RefreshActions = 0x17050013,
    RepeatMapAndZoomInput = 0x17050014,
    RefreshSelection = 0x17050015,
    CloseGameMenu = 0x17050016,
    OpenGameMenu = 0x17050017,
    ControllerSourceKind = 3,
    InputRepeatDelay = 400,
    PlacementPreviewFlag = 0x10000,
    PlacementCircleColor = 0x6318,
    SelectionSoundPriority = 4500,
    SelectionSoundCategory = 7,
    FullSoundVolume = 100,
    ClosestCatapultBuilderCount = 10,
    MaximumSquaredDistance = 0x7fffffff,
    AnimationThreadId = 27,
    StableAnimationBase = 28
};

void RemovePlacementPreview(CVXMapObj*& preview)
{
    if (!preview)
        return;

    preview->RefreshVisibleObject();
    delete preview;
    preview = nullptr;
}

const char* ChooseCatapultPlacementClass(ObjectSelection& selection, Point32& position)
{
    static const char* const classNames[] =
    {
        "gcatapult_placing", "rcatapult_placing", "ccatapult_placing", "icatapult_placing"
    };

    stl::map<int, int> factionCounts;
    ScriptObjectList selectedObjects;
    ScriptObjectList closestObjects;
    selection.selection.CopySelectedObjectIds(&selectedObjects);
    SelectClosestObjects(&selectedObjects, &closestObjects, &position, ClosestCatapultBuilderCount);
    for (unsigned short handle : closestObjects.objectIds)
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(handle));
        if (object)
            ++factionCounts[static_cast<int>(object->GetSelectionClass()->extensionWord)];
    }

    int largestCount = -1;
    int faction = 0;
    for (const auto& entry : factionCounts)
    {
        if (entry.second > largestCount)
        {
            largestCount = entry.second;
            faction = entry.first;
        }
    }

    return faction >= 0 && faction < 4 ? classNames[faction] : classNames[0];
}

constexpr unsigned int kSelectedObjectFlag = 0x00010000;
constexpr unsigned int kBuildingObjectFlag = 0x00800000;
constexpr unsigned int kHeroObjectFlag = 0x01000000;
constexpr unsigned int kSelectionSoundPriority = 4500;
constexpr unsigned int kSelectionSoundCategory = 7;
constexpr unsigned int kFullSoundVolume = 100;
constexpr unsigned short kCallbackArgumentTag = 3;
constexpr unsigned int kSelectionRefreshEvent = 0x17050013;

#pragma pack(push, 1)
struct SelectionRefreshNotification
{
    unsigned short sourceTag;
    ApplicationCallback* source;
    unsigned short targetTag;
    ApplicationCallback* target;
    unsigned int code;
    unsigned int firstArgument;
    unsigned int secondArgument;
    unsigned int timestamp;
    unsigned int orderingKey;
};
#pragma pack(pop)

void PlayPendingSelectionSound(CVXMapObj* object)
{
    if (!object)
    {
        return;
    }

    const Point32 position = object->position;
    const ScriptClassDefinition* definition = object->definition;
    if (!definition->selectionSound.empty())
    {
        g_soundManager->PlaySound(definition->selectionSound.c_str(), kSelectionSoundPriority, kSelectionSoundCategory,
                                 position.x, position.y, 0, kFullSoundVolume);
    }
}

void RefreshSelectedArmy(CVXScriptObj* object)
{
    if (!(object->dwFlags & kHeroObjectFlag))
    {
        return;
    }

    CVXHero* hero = static_cast<CVXHero*>(object);
    for (auto member = hero->army.objectIds.begin(); member != hero->army.objectIds.end(); ++member)
    {
        CVXMapObj* unit = static_cast<CVXMapObj*>(ResolveHandle(*member));
        if (unit)
        {
            unit->RefreshVisibleObject();
        }
    }
}

constexpr unsigned int kSimilarSelectionUnitFlag = 0x00400000;
constexpr unsigned int kExcludedFromSimilarSelection = 0x08000000;
constexpr unsigned short kInvalidObjectId = 0xffff;

PlayerState* CurrentPlayerState()
{
    return static_cast<PlayerState*>(static_cast<void*>(g_game->currentPlayer));
}

int CurrentPlayerArrayIndex()
{
    return static_cast<int>(g_game->currentPlayer - g_game->players);
}

enum MapInputMessage
{
    MapPointerEntered = 0x1,
    MapPointerLeft = 0x2,
    MapPointerMoved = 0x101,
    MapPrimaryPressed = 0x111,
    MapPrimaryReleased = 0x112,
    MapPrimaryDoubleClicked = 0x113,
    MapSecondaryPressed = 0x121,
    MapMiddleReleased = 0x132,
    MapCycleUnitRequested = 0x1200,
    MapSelectionVisibilityUpdated = 0x17050012,
    MapCommandHintUpdated = 0x17050014,
    MapPlacementRefreshRequested = 0x19a87453
};

const int CommandInputPlayerState = 1;
const unsigned short NoTargetHandle = 0xffff;
const unsigned int MapInputSelectionSoundPriority = 4500;
const unsigned int MapInputSelectionSoundCategory = 7;
const unsigned int SelectionSoundVolume = 100;

bool IsMapInputMessage(unsigned int message)
{
    switch (message)
    {
    case MapPointerEntered:
    case MapPointerMoved:
    case MapPrimaryPressed:
    case MapPrimaryReleased:
    case MapPrimaryDoubleClicked:
    case MapSecondaryPressed:
    case MapMiddleReleased:
    case MapCycleUnitRequested:
    case MapSelectionVisibilityUpdated:
    case MapCommandHintUpdated:
    case MapPlacementRefreshRequested:
        return true;
    default:
        return false;
    }
}

bool CarriesPointerPosition(unsigned int message)
{
    return message != MapPlacementRefreshRequested && message != MapSelectionVisibilityUpdated &&
           message != MapCommandHintUpdated;
}

bool CurrentPlayerCanCommand()
{
    return g_game->currentPlayer->status == CommandInputPlayerState;
}

void ClampToRectangle(Point32& point, const Rect32& bounds)
{
    if (point.x < bounds.left)
    {
        point.x = bounds.left;
    }
    if (point.x > bounds.right)
    {
        point.x = bounds.right;
    }
    if (point.y < bounds.top)
    {
        point.y = bounds.top;
    }
    if (point.y > bounds.bottom)
    {
        point.y = bounds.bottom;
    }
}

Rect32 RectangleBetween(const Point32& start, const Point32& end)
{
    return Rect32(stl::min(start.x, end.x), stl::min(start.y, end.y), stl::max(start.x, end.x),
                  stl::max(start.y, end.y));
}

void PlayDefinitionSelectionSound(const CVXScriptObj* object)
{
    const ScriptClassDefinition* definition = object->definition;
    if (!definition->selectionSound.empty())
    {
        g_soundManager->PlaySound(definition->selectionSound.c_str(), MapInputSelectionSoundPriority, MapInputSelectionSoundCategory,
                                  object->position.x, object->position.y, 0, SelectionSoundVolume);
    }
}

void TrackPointer(UserInput& input, unsigned int packedPoint)
{
    input.projectedCursorPosition = g_mapView->ViewToProjectedMapPoint(
        static_cast<short>(LOWORD(packedPoint)), static_cast<short>(HIWORD(packedPoint)));
    ClampToRectangle(input.projectedCursorPosition, g_mapView->viewport);

    Point32 mapPosition;
    input.placementPosition =
        *UnprojectTerrainPoint(&mapPosition, input.projectedCursorPosition.x, input.projectedCursorPosition.y);
}

void DiscardSelection(UserInput& input)
{
    input.pendingSelection.Clear();
    input.pendingSelectionAdditions.Clear();
    input.availableActions.clear();
    input.UpdateSelection(1);
}

void BeginSelectionDrag(UserInput& input)
{
    input.draggingSelection = 1;
    SelectCursor("default");
    input.projectedDragStart = input.projectedCursorPosition;
    input.mapDragStart = input.placementPosition;

    const bool extendSelection = g_keyboardInput->IsKeyDown(VK_SHIFT) != 0;
    if (!extendSelection)
    {
        DiscardSelection(input);
    }

    input.PickSelectableScriptObject(&input.projectedCursorPosition);
    CVXScriptObj* target = input.commandTarget;
    if (!target || !target->visibleObject)
    {
        return;
    }

    const unsigned short targetId = target->Handle;
    if (extendSelection && input.currentSelection.IsObjectSelected(&targetId))
    {
        input.RemoveFromSelection(target, 1);
    }
    else
    {
        input.AddToSelection(target, 1);
    }
}

void IssuePendingCommandAtCursor(UserInput& input)
{
    if (!input.currentSelection.selectionKind || !input.currentSelection.CanControl())
    {
        return;
    }

    CVXMapObj* hit = g_mapView->FindObjectNearProjectedPoint(&input.projectedCursorPosition, IsSelectableObject);
    CVXScriptObj* target = hit ? static_cast<CVXScriptObj*>(hit->CastTo(g_scriptObjClassName)) : nullptr;
    const bool targetAccepted = CanTargetVisibleObjectAtExploredPoint(target, &input.projectedCursorPosition);
    unsigned short targetId = targetAccepted && target ? target->Handle : NoTargetHandle;
    input.IssuePendingCommandAt(&input.placementPosition, &targetId);
}

void EndSelectionDrag(UserInput& input, unsigned int message)
{
    input.draggingSelection = 0;
    g_mapView->InvalidateRectangleOutline(&g_mapView->selectionOutline);
    g_mapView->selectionOutline = Rect32(0, 0, -1, -1);

    if (!input.pendingSelectionAdditions.CanControl())
    {
        return;
    }

    CVXScriptObj* object = input.pendingSelectionAdditions.GetFirstObject();
    if (message != MapPrimaryDoubleClicked)
    {
        PlaySelectionSound(object);
    }
    else if (object)
    {
        PlayDefinitionSelectionSound(object);
    }
}

void AcceptDraggedSelection(UserInput& input)
{
    if (g_keyboardInput->IsKeyDown(VK_CONTROL))
    {
        input.BuildSimilarUnitSelection();
    }
    input.pendingSelection.Revalidate();
    input.pendingSelection.AddSelection(&input.pendingSelectionAdditions);
    input.pendingSelectionAdditions.Clear();
}

void DiscardHiddenForeignSelection(UserInput& input)
{
    ObjectSelection& selection = input.currentSelection;
    if (!selection.CanControl() && selection.GetObjectCount() == 1 &&
        !selection.GetFirstObject()->IsVisibleTo(g_game->currentPlayer))
    {
        DiscardSelection(input);
    }
}

void UpdateSelectionDrag(UserInput& input)
{
    Rect32& outline = g_mapView->selectionOutline;
    g_mapView->InvalidateRectangleOutline(&outline);
    outline = RectangleBetween(input.projectedDragStart, input.projectedCursorPosition);
    g_mapView->InvalidateRectangleOutline(&outline);

    ObjectSelection& additions = input.pendingSelectionAdditions;
    additions.Clear();

    RectangleSelectionCollector collector;
    collector.selection = &additions.selection;
    collector.CollectSelectableObjectsInRectangle(outline.left, outline.top, outline.right, outline.bottom);

    if (additions.CanControl())
    {
        additions.GetObjectCount();
    }
    else
    {
        additions.Clear();
    }
    input.UpdateSelection(1);
}

constexpr unsigned int kObjectExcludedFromSelection = 0x08000000;
constexpr unsigned int kSelectionSoundDiplomacy = 0x20;
constexpr unsigned int kCurrentTickNotification = 0x17050016;
constexpr unsigned int kNextTickNotification = 0x17050017;
constexpr unsigned short kControllerEventKind = 3;
constexpr unsigned int kSelectionSoundVolume = 100;
constexpr unsigned int kAllObjectFlags = ~0u;
constexpr unsigned int kProjectionNumerator = 181;
constexpr int kProjectionShift = 8;

void EnqueueControllerEvent(UserInput* controller, unsigned int notificationCode, unsigned int delay)
{
    ControllerEvent event;
    event.source = controller;
    event.target = controller;
    event.sourceKind = kControllerEventKind;
    event.targetKind = kControllerEventKind;
    event.notificationCode = notificationCode;
    unsigned int stamp = g_keyboardInput->GetEventStamp() + delay;
    event.firstStamp = stamp;
    event.secondStamp = stamp;
    g_eventDispatcher->CopyAndEnqueueTaggedRecord(&event);
}

ObjectSelection& GetObjectSelection(PlayerSelection& selection)
{
    return reinterpret_cast<ObjectSelection&>(selection);
}

int LocalPlayerArrayIndex()
{
    return static_cast<int>(stl::distance(g_game->players, g_game->currentPlayer));
}

int ProjectSelectionY(int y)
{
    return static_cast<int>(static_cast<unsigned int>(y) * kProjectionNumerator) >> kProjectionShift;
}

enum ZoomMapMouseMessage
{
    ZoomMapSelectPressed = 0x111,
    ZoomMapCommandPressed = 0x121
};

const unsigned int UnselectableObjectFlag = 0x08000000;
const unsigned int SharedControlDiplomacyFlag = 0x20;

enum SelectionObjectFlags : unsigned int
{
    SelectedObjectFlag = 0x00010000,
    TransferableObjectFlag = 0x00400000,
    HeroObjectFlag = 0x01000000,
    ExcludedFromPlayerSelectionFlag = 0x08000000
};

const unsigned int SelectionSoundDiplomacyFlag = 0x20;
const unsigned int AvailableActionsChangedEvent = 0x17050002;

const char* GetCommandCursor(const CommandDefinition* command)
{
    return command->cursorName.empty() ? "default" : command->cursorName.c_str();
}

const unsigned int kItemTargetsLocation = 1;
const unsigned int kItemTargetsObject = 2;

void SetCommandHintIfChanged(const char* text)
{
    if (strcmp(text, g_game->helpText->text) != 0)
    {
        g_game->helpText->SetText(text);
    }
}

void ClearCommandHint()
{
    if (g_game->helpText->text[0])
    {
        g_game->helpText->SetText(kEmptyTextLiteral);
    }
}

void SubmitPendingCommand(UserInput& input, CVXCmdUser* command)
{
    input.SynchronizeSelectionCommands();
    input.UpdateCommandModifiers();
    g_game->EnqueueLocalCommand(command);
    input.currentAction = nullptr;
    input.pendingCommand = nullptr;
}

enum class EmptySelectionCommand : unsigned int
{
    SubmitControllerState = 0x1001,
    OpenNotes = 0x1002,
    Quicksave = 0x1003,
    Quickload = 0x1004,
    OpenDiplomacy = 0x1005,
    OpenChat = 0x1006,
    OpenZoomMap = 0x1007,
    OpenHelp = 0x1008,
    SelectParty = 0x1009
};

const unsigned int PlayerCommandChecksFlag = 1u << 23;
const unsigned int kWindowVisibleFlag = 2;
const unsigned int kInterfaceBarAutohideFlag = 0x100;
const unsigned int kInterfaceBarRefreshEvent = 0x17050002;
const unsigned int kInterfaceBarSelectionChangedEvent = 0x17050012;
const int kQuitReplacementInputState = 1;

void LogInterfaceConfigurationError(const char* message)
{
    if (!g_logger)
    {
        g_logger = new Logger();
    }
    if (g_logger->reportInvalidThread)
    {
        LogFormatted(g_logger, "\r\n ");
        LogFormattedWithContinuationPrefix(g_logger, message);
    }
}

void SetInterfaceBarVisibility(CVXInterfaceWnd* bar, bool visible)
{
    for (CWindow* child = bar->lastChild; child; child = child->previousSibling)
    {
        child->ModifyFlags(visible ? kWindowVisibleFlag : 0, visible ? 0 : kWindowVisibleFlag, 1);
    }
    bar->ModifyFlags(visible ? kWindowVisibleFlag : 0, visible ? 0 : kWindowVisibleFlag, 1);
    bar->initiallyVisible = visible;
}

constexpr unsigned int ShowInterfaceBarsEvent = 0x17050002;
constexpr unsigned int HideInterfaceBarsEvent = 0x17050003;
constexpr unsigned short CallbackArgumentTag = 3;

#pragma pack(push, 1)
struct InterfaceBarEvent
{
    unsigned short sourceTag;
    UserInput* source;
    unsigned short targetTag;
    UserInput* target;
    unsigned int eventId;
    unsigned int arguments[2];
    unsigned int startTime;
    unsigned int endTime;
};
#pragma pack(pop)

constexpr int kKeyPressed = 0x201;
constexpr int kKeyReleased = 0x202;
constexpr unsigned int kSelectionExcludedFlag = 0x08000000;
constexpr unsigned int kSelectionSoundDiplomacyFlag = 0x20;
constexpr unsigned int kCloseMenuNotification = 0x17050016;

enum SelectionKind
{
    kSingleUnitSelection = 1,
    kUnitGroupSelection = 2,
    kMultipleUnitsSelection = 3,
    kSingleObjectSelection = 4,
    kMultipleObjectsSelection = 5
};

CVXMapObj* ResolveSelectionObject(unsigned short objectId)
{
    return static_cast<CVXMapObj*>(ResolveHandle(objectId));
}

CVXUnit* AsSelectionUnit(CVXMapObj* object)
{
    return object ? static_cast<CVXUnit*>(object->CastTo(g_unitClassName)) : nullptr;
}

unsigned int SelectionDistanceSquared(const Point32& left, const Point32& right)
{
    const unsigned int dx = static_cast<unsigned int>(left.x) - static_cast<unsigned int>(right.x);
    const unsigned int dy = static_cast<unsigned int>(left.y) - static_cast<unsigned int>(right.y);
    return dx * dx + dy * dy;
}

void CenterSelectionPoint(Point32 position)
{
    const unsigned int height = g_world->SampleHeight(&position);
    position.y = ((position.y * 181) >> 8) - height;
    g_mapView->CenterOn(position.x, position.y, 0);
}

void HandleControllerMenuKey(UserInput& input)
{
    if (g_suppressNextControllerStateEvent)
    {
        g_suppressNextControllerStateEvent = 0;
        return;
    }
    if (input.gameMenu)
    {
        input.SubmitCurrentTickControllerEvent();
    }
    else
    {
        input.SubmitNextTickControllerEvent();
    }
}

void PlayInlineSelectionSound(CVXMapObj* object, bool getPosition)
{
    Point32 position;
    if (getPosition)
    {
        object->GetPosition(&position);
    }
    else
    {
        position = object->position;
    }
    ScriptClassDefinition* definition = object->definition;
    if (!definition->selectionSound.empty())
    {
        g_soundManager->PlaySound(definition->selectionSound.c_str(), kSelectionSoundPriority,
                                 kSelectionSoundCategory, position.x, position.y, 0, 100);
    }
}

bool IsSelectionObjectEligible(CVXMapObj* object)
{
    return object->IsVisibleTo(g_game->currentPlayer)
        && !(object->dwFlags & kSelectionExcludedFlag);
}

void AddFilteredSelectionObject(UserInput& input, CVXScriptObj* object, bool inlineSound,
                                      bool getPosition)
{
    if (!IsSelectionObjectEligible(object))
    {
        return;
    }
    if (object->player->diplomacyFlags[g_game->currentPlayer->playerIndex] & kSelectionSoundDiplomacyFlag)
    {
        if (inlineSound)
        {
            PlayInlineSelectionSound(object, getPosition);
        }
        else
        {
            PlaySelectionSound(object);
        }
    }
    unsigned short objectId = object->Handle;
    input.pendingSelection.AddObject(&objectId);
    input.UpdateSelection(1);
}

void FilterSelectionByKeyboard(UserInput& input, unsigned short key)
{
    PlayerSelection saved = input.pendingSelection.selection;
    DiscardSelection(input);
    CVXMapObj* first = ResolveSelectionObject(saved.unitHandles.front());
    CVXHero* hero = first ? static_cast<CVXHero*>(first->CastTo(g_heroClassName)) : nullptr;
    if (hero && saved.unitHandles.size() == 1)
    {
        saved.unitHandles.clear();
        for (auto member = hero->army.objectIds.begin(); member != hero->army.objectIds.end(); ++member)
        {
            saved.unitHandles.push_back(*member);
        }
    }

    if (g_keyboardInput->IsKeyDown(VK_CONTROL))
    {
        int extremeLevel = key == VK_DELETE ? 999999 : -1;
        if (key == VK_INSERT || key == VK_DELETE)
        {
            for (unsigned short objectId : saved.unitHandles)
            {
                CVXUnit* unit = AsSelectionUnit(ResolveSelectionObject(objectId));
                if (!unit)
                {
                    continue;
                }
                const int level = static_cast<int>(unit->GetLevel());
                if ((key == VK_INSERT && level > extremeLevel) || (key == VK_DELETE && level < extremeLevel))
                {
                    extremeLevel = static_cast<int>(unit->GetLevel());
                }
            }
        }
        for (unsigned short objectId : saved.unitHandles)
        {
            CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveSelectionObject(objectId));
            if (key == VK_INSERT || key == VK_DELETE)
            {
                object = AsSelectionUnit(object);
            }
            if (!object)
            {
                continue;
            }
            if (key == VK_PRIOR && object->health < (object->maxhealth * 2) / 3)
            {
                continue;
            }
            if (key == VK_NEXT && object->health > object->maxhealth / 3)
            {
                continue;
            }
            if (key == VK_INSERT && static_cast<int>(static_cast<CVXUnit*>(object)->GetLevel()) < extremeLevel)
            {
                continue;
            }
            if (key == VK_DELETE && static_cast<int>(static_cast<CVXUnit*>(object)->GetLevel()) > extremeLevel)
            {
                continue;
            }
            AddFilteredSelectionObject(input, object, key == VK_DELETE, true);
        }
        return;
    }

    saved.unitHandles.sort([key](unsigned short left, unsigned short right)
    {
        switch (key)
        {
        case VK_PRIOR:
            return EncodeResolvedRatioDescendingComparison(&left, &right) != 0;
        case VK_NEXT:
            return CompareResolvedRatiosAscending(&left, &right);
        case VK_INSERT:
            return CompareUnitLevelsDescending(&left, &right);
        default:
            return CompareUnitLevelsAscending(&left, &right);
        }
    });
    unsigned int remaining = static_cast<unsigned int>(saved.unitHandles.size()) / 2;
    for (auto member = saved.unitHandles.begin(); remaining && member != saved.unitHandles.end();
         --remaining, ++member)
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveSelectionObject(*member));
        if (object)
        {
            AddFilteredSelectionObject(input, object, key == VK_DELETE, false);
        }
    }
}

unsigned int CommandHotkeyCharacter(unsigned short key, unsigned int keyData)
{
    if (key >= 'A' && key <= 'Z')
    {
        return keyData;
    }
    switch (key)
    {
    case VK_OEM_1: return ';';
    case VK_OEM_PLUS: return '=';
    case VK_OEM_COMMA: return ',';
    case VK_OEM_MINUS: return '-';
    case VK_OEM_PERIOD: return '.';
    case VK_OEM_2: return '/';
    case VK_OEM_3: return '`';
    case VK_OEM_4: return '[';
    case VK_OEM_5: return '\\';
    case VK_OEM_6: return ']';
    case VK_OEM_7: return '\'';
    default: return 0;
    }
}
}

// Compiler gap: not proven equal to the original (different: 12 of 13 trials agree. First difference: original: return ; rebuilt: fault access to 0xe8f18b56 (after 0 calls)). The game runs the original machine code for this function.
UserInput::UserInput()
{
    interfaceBar = nullptr;
    commandBar = nullptr;
    interfaceBarsVisible = 0;
    pendingCommand = nullptr;
    currentAction = nullptr;
    secondaryInputEnabled = 0;
    inputEnabled = 0;
    draggingSelection = 0;
    actionRefreshState = 0;
    zoomMapInputActive = 0;
    selectionRefreshPending = 1;
    commandTarget = nullptr;
    mapInputActive = 0;
    placementPosition = Point32(0, 0);
    projectedCursorPosition = Point32(0, 0);
    placementPreview = nullptr;
    gameMenu = nullptr;
    emptySelectionMenu = nullptr;
}

UserInput::~UserInput()
{
    DestroyInterfaceWindows();
    delete gameMenu;
    gameMenu = nullptr;
    DestroyStatisticsWindow();
}

void UserInput::InitializeInterface()
{
    stl::string filename;
    const char* filenameText = GetEmptySelectionMenuFile(g_game->currentPlayer->race);

    const char* filenameEnd = GetTextEnd(filenameText);
    stl::string(filenameText, filenameEnd).swap(filename);

    delete emptySelectionMenu;
    emptySelectionMenu = nullptr;
    emptySelectionMenu = new CVXUIEmptySelectionMenu(g_uiRootWindow, filename.c_str());
    emptySelectionMenu->Initialize();
    InitializeForPlayer(g_game->currentPlayer);

    const short top = interfaceBar->bounds[1];
    const int containerWidth = static_cast<short>(
        interfaceBar->bounds[2] - interfaceBar->bounds[0] + 1);
    const int menuWidth = static_cast<short>(
        emptySelectionMenu->bounds[2] - emptySelectionMenu->bounds[0] + 1);
    const unsigned int width = static_cast<unsigned short>(
        emptySelectionMenu->bounds[2] - emptySelectionMenu->bounds[0]) + 1u;
    const unsigned int height = static_cast<unsigned short>(
        emptySelectionMenu->bounds[3] - emptySelectionMenu->bounds[1]) + 1u;
    const int left = (containerWidth - menuWidth) / 2;

    Rect16 menuBounds;
    menuBounds.left = static_cast<short>(left);
    menuBounds.top = top;
    menuBounds.right = static_cast<short>(left + width - 1);
    menuBounds.bottom = static_cast<short>(top + height - 1);
    emptySelectionMenu->SetBounds(&menuBounds, 1, 1);
    g_uiRootWindow->BringChildToFront(emptySelectionMenu, 1);

    int setting = top;
    g_gameplayConfiguration->ReadInteger("GamePlay", "UserInputCenterSelectionWaitTime", &setting);
    g_userInputCenterSelectionWaitTime = setting;
    g_gameplayConfiguration->ReadInteger("GamePlay", "UserInputViewDontChangeLimit", &setting);
    g_userInputViewDontChangeLimit = setting;

    ControllerEvent event;
    event.notificationCode = SelectionRefreshNotificationCode;
    event.target = this;
    event.source = this;
    event.targetKind = ControllerEventKind;
    event.sourceKind = ControllerEventKind;
    event.firstStamp = g_keyboardInput->GetEventStamp();
    event.secondStamp = event.firstStamp + InterfaceRefreshInterval;
    g_eventDispatcher->CopyAndEnqueueTaggedRecord(&event);

    event.notificationCode = InterfaceRefreshNotification;
    event.target = this;
    event.source = this;
    event.targetKind = ControllerEventKind;
    event.sourceKind = ControllerEventKind;
    event.firstStamp = g_keyboardInput->GetEventStamp();
    event.secondStamp = event.firstStamp + InterfaceRefreshInterval;
    g_eventDispatcher->CopyAndEnqueueTaggedRecord(&event);
}

void UserInput::InitializeForPlayer(PlayerState* player)
{
    oneTimeCommands.usedCommands.clear();
    pendingSelection.Clear();
    pendingSelectionAdditions.Clear();
    availableActions.clear();
    UpdateSelection(1);
    sentSelection.Clear();
    pendingSelection.SetPlayer(player);
    pendingSelectionAdditions.SetPlayer(player);
    currentSelection.SetPlayer(player);
    sentSelection.SetPlayer(player);
    if (player)
    {
        RebuildPlayerSelection();
    }
    sentSelection.Assign(&pendingSelection);
    const unsigned short left = g_uiRootWindow->bounds[0];
    const unsigned short top = g_uiRootWindow->bounds[1];
    const unsigned short right = g_uiRootWindow->bounds[2];
    const unsigned short bottom = g_uiRootWindow->bounds[3];
    const int faction = player->race;
    const FactionInterfaceFiles files = GetFactionInterfaceFiles(faction);
    const char* directory = files.imageDirectory;
    const char* interfaceFile = files.infoBarFile;
    const char* commandFile = files.commandBarFile;
    const char* directoryEnd = GetTextEnd(directory);
    g_commandCatalog->ReloadButtonImages(stl::string(directory, directoryEnd));
    Rect16 interfaceBounds;
    interfaceBounds.left = left;
    interfaceBounds.top = top;
    interfaceBounds.right = right;
    interfaceBounds.bottom = static_cast<unsigned short>(top + InterfaceBarHeight - 1);
    Rect16 commandBounds;
    commandBounds.left = left;
    commandBounds.top = static_cast<unsigned short>(bottom - CommandBarHeight + 1);
    commandBounds.right = right;
    commandBounds.bottom = bottom;
    CreateInterfaceBars(interfaceBounds, commandBounds, interfaceFile, commandFile);
    if (commandBar && interfaceBar)
    {
        UpdateInterfaceBars();
    }
}

void UserInput::Persist(CVXPersistStream* stream)
{
    PersistTagScope scope(stream, "UserInput");
    if (!stream->loading)
    {
        pendingSelection.selection.Persist(stream);
        currentSelection.selection.Persist(stream);
        sentSelection.Persist(stream);
        stream->SerializeUnsignedInt(&inputEnabled, nullptr);
    }
    else
    {
        pendingSelection.Clear();
        pendingSelectionAdditions.Clear();
        availableActions.clear();
        UpdateSelection(1);
        pendingSelection.selection.Persist(stream);
        currentSelection.selection.Persist(stream);
        sentSelection.Persist(stream);
        pendingSelectionAdditions.Clear();
        zoomMapInputActive = 0;
        mapInputActive = 0;
        selectionRefreshPending = 1;
        stream->SerializeUnsignedInt(&inputEnabled, nullptr);

        if (g_game->currentPlayer->status == RestoredPlayerState)
        {
            inputEnabled = inputEnabled != 0;
            secondaryInputEnabled = inputEnabled != 0;
            if (interfaceBar)
            {
                interfaceBar->SetControlsDisabled(inputEnabled);
            }
            if (commandBar)
            {
                commandBar->SetControlsDisabled(inputEnabled);
            }
            g_zoomMap->SetInputEnabled(inputEnabled);
            draggingSelection = 0;
            g_mapView->InvalidateRectangleOutline(&g_mapView->selectionOutline);
            g_mapView->selectionOutline.right = -1;
            g_mapView->selectionOutline.bottom = -1;
            g_mapView->selectionOutline.left = 0;
            g_mapView->selectionOutline.top = 0;
            if (pendingSelectionAdditions.CanControl())
            {
                CVXScriptObj* selected = pendingSelectionAdditions.GetFirstObject();
                if (selected)
                {
                    Point32 position;
                    selected->GetPosition(&position);
                    ScriptClassDefinition* definition = selected->definition;
                    if (!definition->selectionSound.empty())
                    {
                        g_soundManager->PlaySound(definition->selectionSound.c_str(), RestoredSelectionSoundPriority,
                            RestoredSelectionSoundCategory, position.x, position.y, 0, RestoredSelectionSoundVolume);
                    }
                }
            }
            static_cast<CDesktop*>(g_uiRootWindow)->SetMouseCapture(nullptr);
            UpdateInterfaceBars();
        }

        if (!actionRefreshState)
        {
            actionRefreshState = 1;
            ControllerEvent event;
            event.notificationCode = ActionRefreshNotification;
            event.secondArgument = 0;
            event.firstArgument = 0;
            const unsigned int stamp = g_keyboardInput->GetEventStamp();
            event.secondStamp = stamp;
            event.firstStamp = stamp;
            event.targetKind = ControllerEventKind;
            event.sourceKind = ControllerEventKind;
            event.target = this;
            event.source = this;
            g_eventDispatcher->CopyAndEnqueueTaggedRecord(&event);
        }
    }
    oneTimeCommands.Persist(stream);
}

void UserInput::SetCatapultPlacementPreviewEnabled(int enabled)
{
    previewHidden = enabled != 0;
    UpdateCatapultPlacementPreview();
}

bool UserInput::HasPlacementPreview()
{
    return placementPreview != nullptr;
}

void UserInput::UpdateCatapultPlacementPreview()
{
    if ((!mapInputActive && !g_zoomMap->IsVisible()) || !currentAction)
    {
        RemovePlacementPreview(placementPreview);
        return;
    }

    if (strcmp(static_cast<const stl::string*>(static_cast<const void*>(
            currentAction->nameSource->CVXGroupQuery::GetResults()))->data(), g_catapultBuildActionName) != 0)
    {
        RemovePlacementPreview(placementPreview);
    }
    else
    {
        const char* className = ChooseCatapultPlacementClass(currentSelection, placementPosition);
        bool matches = false;
        if (placementPreview)
        {
            const stl::string expectedName(className);
            ScriptClassDefinition* definition = placementPreview->GetSelectionClass();
            matches = definition->className == expectedName || definition->alias == expectedName;
        }

        if (!matches)
        {
            RemovePlacementPreview(placementPreview);
            auto found = g_objectClassRegistry->classes.find(stl::string(className));
            ScriptClassDefinition* definition =
                found == g_objectClassRegistry->classes.end() ? nullptr : found->second;
            if (!definition)
            {
                if (!g_logger)
                    g_logger = new Logger;
                if (!g_logger->reportInvalidThread)
                    return;
                if (!g_logger)
                    g_logger = new Logger;
                LogFormatted(g_logger, "\r\n ");
                if (!g_logger)
                    g_logger = new Logger;
                LogFormattedWithContinuationPrefix(g_logger, "Can't find class catapult place feedback class");
                return;
            }

            placementPreview = new CVXMapObj(
                definition, 1, 0, g_game->threadManagers[0]);
            placementPreview->Initialize();
        }

        placementPreview->SetPosition(&placementPosition, 1, 1);
        placementPreview->dwFlags |= PlacementPreviewFlag;
        if (placementPreview->spatialCell)
            placementPreview->spatialCell->objectFlags |= PlacementPreviewFlag;

        if (placementPreview->visibleObject)
        {
            CVXVisibleObj* visible = static_cast<CVXVisibleObj*>(
                placementPreview->visibleObject->CastTo(g_cvxVisibleObjClassName));
            if (visible)
                visible->SetSelectionCircleColor(PlacementCircleColor);
        }

        placementPreview->RefreshVisibleObject();
        int buildDistance;
        g_gameplayConfiguration->ReadInteger("GamePlay", "CatapultBuildDistance", &buildDistance);
        const NearestObjectDistance nearest = FindNearestObjectSquaredDistance(
            currentSelection.selection.unitHandles.begin(), currentSelection.selection.unitHandles.end(),
            placementPosition, MaximumSquaredDistance);

        bool valid = false;
        const unsigned int unsignedDistance = static_cast<unsigned int>(buildDistance);
        if (nearest.distanceSquared <= static_cast<int>(unsignedDistance * unsignedDistance))
        {
            auto found = g_objectClassRegistry->classes.find(stl::string("Catapult"));
            ScriptClassDefinition* definition =
                found == g_objectClassRegistry->classes.end() ? nullptr : found->second;
            EntityResource* resource = definition->GetEntityResource();
            if (CanPlaceResourceFootprint(resource, placementPosition.x, placementPosition.y))
            {
                const unsigned int playerIndex = static_cast<unsigned int>(g_game->currentPlayer - g_game->players);
                valid = g_world->explorationMap->IsPointExplored(&placementPosition, playerIndex);
            }
        }

        placementPreview->SetAnimationState(valid ? 0 : 1, 0);
    }

    if (placementPreview && placementPreview->visibleObject)
        placementPreview->visibleObject->SetHiddenState(previewHidden != 0);
}

int UserInput::IsCatapultBuildActionActive()
{
    if (!currentAction)
        return 0;

    return strcmp(static_cast<const stl::string*>(static_cast<const void*>(
            currentAction->nameSource->CVXGroupQuery::GetResults()))->data(), g_catapultBuildActionName) == 0;
}

void UserInput::SetInputEnabled(int enabled, int secondaryEnabled)
{
    if (g_game->currentPlayer->status != 1)
        return;

    inputEnabled = enabled != 0;
    secondaryInputEnabled = inputEnabled && secondaryEnabled != 0;
    if (interfaceBar)
        interfaceBar->SetControlsDisabled(inputEnabled);
    if (commandBar)
        commandBar->SetControlsDisabled(inputEnabled);
    g_zoomMap->SetInputEnabled(inputEnabled);

    draggingSelection = 0;
    g_mapView->InvalidateRectangleOutline(&g_mapView->selectionOutline);
    g_mapView->selectionOutline = Rect32(0, 0, -1, -1);

    if (pendingSelectionAdditions.selection.CanControl())
    {
        CVXScriptObj* selected = pendingSelectionAdditions.GetFirstObject();
        if (selected)
        {
            const stl::string& sound = selected->GetSelectionClass()->selectionSound;
            if (!sound.empty())
            {
                g_soundManager->PlaySound(sound.c_str(), SelectionSoundPriority, SelectionSoundCategory,
                    selected->position.x, selected->position.y, 0, FullSoundVolume);
            }
        }
    }

    static_cast<CDesktop*>(g_uiRootWindow)->SetMouseCapture(nullptr);
    UpdateInterfaceBars();
}

void UserInput::ClearZoomMapSelectionSlots()
{
    zoomMapInputActive = 0;
    mapInputActive = 0;
}

void UserInput::CommitPendingSelection()
{
    draggingSelection = 0;
    g_mapView->InvalidateRectangleOutline(&g_mapView->selectionOutline);
    g_mapView->selectionOutline.right = -1;
    g_mapView->selectionOutline.bottom = -1;
    g_mapView->selectionOutline.left = 0;
    g_mapView->selectionOutline.top = 0;

    if (pendingSelectionAdditions.selection.CanControl())
    {
        PlayPendingSelectionSound(pendingSelectionAdditions.GetFirstObject());
    }

    pendingSelection.Revalidate();
    pendingSelection.AddSelection(&pendingSelectionAdditions.selection);
    pendingSelectionAdditions.selection.Clear();
    zoomMapInputActive = 1;
    static_cast<CDesktop*>(g_uiRootWindow)->SetMouseCapture(nullptr);
    SelectCursor("default");
}

void UserInput::ClearSelection(int immediate)
{
    g_mapView->InvalidateRectangleOutline(&g_mapView->selectionOutline);
    pendingSelection.Revalidate();
    pendingSelectionAdditions.selection.Revalidate();
    UpdateSelection(immediate);
}

void UserInput::UpdateSelection(int immediate)
{
    stl::list<unsigned short> oldObjects;
    stl::list<unsigned short> newObjects;
    oldObjects = currentSelection.unitHandles;

    if (GetInfoBarManager() && immediate)
    {
        GetInfoBarManager()->RefreshPanels();
    }

    for (unsigned short handle : currentSelection.unitHandles)
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(handle));
        if (!object)
        {
            continue;
        }

        object->dwFlags &= ~kSelectedObjectFlag;
        if (object->spatialCell)
        {
            RecalculateSpatialCellFlags(object->spatialCell);
        }
        if (g_clickSelectDebugEnabled)
        {
            object->SetDebug(0);
        }

        object->RefreshVisibleObject();
        RefreshSelectedArmy(object);
    }

    currentSelection.Clear();
    currentSelection.AddSelection(&pendingSelection);
    currentSelection.AddSelection(&pendingSelectionAdditions.selection);
    newObjects = currentSelection.unitHandles;

    for (unsigned short handle : currentSelection.unitHandles)
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(handle));
        if (!object)
        {
            continue;
        }

        object->dwFlags |= kSelectedObjectFlag;
        if (object->spatialCell)
        {
            object->spatialCell->objectFlags |= kSelectedObjectFlag;
        }

        object->RefreshVisibleObject();
        RefreshSelectedArmy(object);
        if (g_clickSelectDebugEnabled)
        {
            object->SetDebug(1);
        }
    }

    bool changed = false;
    for (unsigned short handle : newObjects)
    {
        if (stl::find(oldObjects.begin(), oldObjects.end(), handle) != oldObjects.end())
        {
            continue;
        }

        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(handle));
        if (object && (object->dwFlags & kSelectedObjectFlag) &&
            ((object->dwFlags & kBuildingObjectFlag) || object->CastTo(g_cvxItemHolderClassName)))
        {
            ApplyObjectHighlightSettings(object);
        }

        changed = true;
        break;
    }

    if (!changed)
    {
        for (unsigned short handle : oldObjects)
        {
            if (stl::find(newObjects.begin(), newObjects.end(), handle) == newObjects.end())
            {
                changed = true;
                break;
            }
        }
    }

    if (!changed)
    {
        return;
    }

    selectionRefreshPending = 1;
    if (immediate)
    {
        RebuildAvailableActions();
        UpdateInterfaceBars();
        return;
    }
    if (actionRefreshState)
    {
        return;
    }

    actionRefreshState = 1;
    SelectionRefreshNotification notification;
    notification.code = kSelectionRefreshEvent;
    notification.secondArgument = 0;
    notification.firstArgument = 0;
    const unsigned int timestamp = g_keyboardInput->GetEventStamp();
    notification.orderingKey = timestamp;
    notification.timestamp = timestamp;
    notification.target = this;
    notification.source = this;
    notification.targetTag = kCallbackArgumentTag;
    notification.sourceTag = kCallbackArgumentTag;
    g_eventDispatcher->CopyAndEnqueueTaggedRecord(&notification);
}

void UserInput::CommitPendingSelectionAndSendCommand(unsigned char number)
{
    pendingSelection.Revalidate();
    pendingSelection.AddSelection(&pendingSelectionAdditions.selection);
    pendingSelectionAdditions.selection.Clear();
    selectionRefreshPending = 1;
    UpdateSelection(0);
    SynchronizeSelectionCommands();

    CVXCmdSelSetNum* command = new CVXCmdSelSetNum;
    command->Submit(g_game->currentPlayer);
    command->number = number;
    g_game->EnqueueLocalCommand(command);
}

bool UserInput::SelectShortcutGroup(unsigned int groupIndex, int preserveSelection)
{
    draggingSelection = 0;
    g_mapView->InvalidateRectangleOutline(&g_mapView->selectionOutline);
    g_mapView->selectionOutline.right = -1;
    g_mapView->selectionOutline.bottom = -1;
    g_mapView->selectionOutline.left = 0;
    g_mapView->selectionOutline.top = 0;

    if (pendingSelectionAdditions.selection.CanControl())
        PlaySelectionSound(pendingSelectionAdditions.GetFirstObject());

    if (!preserveSelection)
    {
        pendingSelection.selection.Clear();
        pendingSelectionAdditions.selection.Clear();
        availableActions.clear();
        UpdateSelection(1);
    }
    SynchronizeSelectionCommands();

    PlayerSelection& shortcut = CurrentPlayerState()->selectionShortcuts[groupIndex & 0xff];
    if (!shortcut.CanControl())
        return false;

    pendingSelection.selection.AddSelection(&shortcut);
    CVXScriptObj* selectedObject = pendingSelection.GetFirstObject();
    if (selectedObject)
    {
        ScriptClassDefinition* definition = selectedObject->definition;
        if (!definition->selectionSound.empty())
        {
            g_soundManager->PlaySound(definition->selectionSound.c_str(), kSelectionSoundPriority,
                                     kSelectionSoundCategory, selectedObject->position.x,
                                     selectedObject->position.y, 0, kFullSoundVolume);
        }
    }

    selectionRefreshPending = 1;
    UpdateSelection(1);
    CVXCmdSelShortcut* command = new CVXCmdSelShortcut;
    command->Submit(g_game->currentPlayer);
    command->number = static_cast<unsigned char>(groupIndex);
    command->add = preserveSelection != 0;
    g_game->EnqueueLocalCommand(command);
    sentSelection.Assign(&currentSelection);
    return true;
}

CVXScriptObj* UserInput::PickSelectableScriptObject(const Point32* screenPoint)
{
    CVXMapObj* found = g_mapView->FindObjectNearProjectedPoint(screenPoint, IsSelectableObject);
    CObject* query = found;
    commandTarget = query ? static_cast<CVXScriptObj*>(query->CastTo(g_scriptObjClassName)) : nullptr;
    if (!commandTarget || !commandTarget->visibleObject || commandTarget->visibleObject->secondaryHiddenState ||
        commandTarget->visibleObject->hidden)
    {
        commandTarget = nullptr;
        return commandTarget;
    }

    if (!g_game->fog->explorationFogEnabled)
        return commandTarget;

    Point32 mapPoint;
    UnprojectTerrainPoint(&mapPoint, screenPoint->x, screenPoint->y);
    if (mapPoint.x < g_world->bounds.left)
        mapPoint.x = g_world->bounds.left;
    if (mapPoint.x > g_world->bounds.right)
        mapPoint.x = g_world->bounds.right;
    if (mapPoint.y < g_world->bounds.top)
        mapPoint.y = g_world->bounds.top;
    if (mapPoint.y > g_world->bounds.bottom)
        mapPoint.y = g_world->bounds.bottom;

    if (g_world->explorationMap->IsPointExplored(&mapPoint, CurrentPlayerArrayIndex()))
        return commandTarget;

    commandTarget = nullptr;
    return commandTarget;
}

void UserInput::BuildSimilarUnitSelection()
{
    if (!commandTarget || (commandTarget->dwFlags & kExcludedFromSimilarSelection))
        return;

    CVXUnit* selectedUnit = (commandTarget->dwFlags & kSimilarSelectionUnitFlag)
        ? static_cast<CVXUnit*>(commandTarget) : nullptr;
    if (IsNullOrDead(selectedUnit))
        return;

    PlayerSelection& selection = pendingSelectionAdditions.selection;
    if (selectedUnit->attachedHeroId != kInvalidObjectId)
    {
        CVXHero* hero = static_cast<CVXHero*>(ResolveHandle(selectedUnit->attachedHeroId));
        selection.Clear();
        for (const unsigned short& objectId : hero->army.objectIds)
            selection.AddObject(&objectId);
        return;
    }

    const Rect32& viewport = g_mapView->viewport;
    selection.Clear();
    RectangleSelectionCollector collector;
    collector.selection = &selection;
    collector.CollectSelectableObjectsInRectangle(viewport.left, viewport.top, viewport.right, viewport.bottom);
    if (!selection.CanControl())
        selection.Clear();
    else
        pendingSelectionAdditions.GetObjectCount();

    for (auto objectId = selection.unitHandles.begin(); objectId != selection.unitHandles.end();)
    {
        CVXMapObj* candidate = static_cast<CVXMapObj*>(ResolveHandle(*objectId));
        ScriptClassDefinition* definition = commandTarget->definition;
        bool accepted;
        if (definition->unitTemplateName == "**Invalid**")
            accepted = candidate->definition == definition;
        else
            {
            ScriptClassDefinition* candidateDefinition = candidate->definition;
            accepted = candidateDefinition->IsDerivedFromName(candidateDefinition->unitTemplateName.c_str()) != 0;
        }

        if (!candidate || !accepted)
            objectId = selection.unitHandles.erase(objectId);
        else
            ++objectId;
    }
    selection.Revalidate();
}

int UserInput::HandleEvent(void* event)
{
    if (g_editorMode)
        return 0;

    ControllerEvent* notification = static_cast<ControllerEvent*>(event);
    const unsigned int code = notification->notificationCode;
    switch (code)
    {
    case CloseGameMenu:
        delete gameMenu;
        gameMenu = nullptr;
        g_mapView->RedrawMap();
        break;

    case OpenGameMenu:
        if (!gameMenu)
        {
            if (g_game->currentPlayer->status == 1)
            {
                CVXUIGameMenu* menu = new CVXUIGameMenu;
                menu->LoadLayout();
                menu->Initialize();
                gameMenu = menu;
            }
            else
            {
                CVXUIEndGameMenu* menu = new CVXUIEndGameMenu;
                menu->LoadMenu();
                menu->Initialize();
                gameMenu = menu;
            }
        }
        break;

    case ShowInterfaceBars:
        if (commandBar)
            commandBar->Show();
        if (interfaceBar)
            interfaceBar->Show();
        break;

    case HideInterfaceBars:
        if (commandBar)
            commandBar->StartFadeOut();
        if (interfaceBar)
            interfaceBar->StartFadeOut();
        break;

    case RepeatMapInput:
    case RepeatMapAndZoomInput:
        HandleMapInputMessage(code, 0, 0);
        if (code == RepeatMapAndZoomInput && g_zoomMap && g_zoomMap->IsVisible())
        {
            Point32 position;
            unsigned short targetId = 0xffff;
            HandleZoomMapInputMessage(code, &position, &targetId);
        }
        {
            ControllerEvent scheduled;
            scheduled.notificationCode = code;
            scheduled.target = this;
            scheduled.source = this;
            scheduled.targetKind = ControllerSourceKind;
            scheduled.sourceKind = ControllerSourceKind;
            scheduled.firstStamp = g_keyboardInput->GetEventStamp();
            scheduled.secondStamp = notification->firstStamp + InputRepeatDelay;
            g_eventDispatcher->CopyAndEnqueueTaggedRecord(&scheduled);
        }
        break;

    case RefreshActions:
        actionRefreshState = 0;
        RebuildAvailableActions();
        UpdateInterfaceBars();
        break;

    case RefreshSelection:
        g_mapView->InvalidateRectangleOutline(&g_mapView->selectionOutline);
        pendingSelection.selection.Revalidate();
        pendingSelectionAdditions.selection.Revalidate();
        UpdateSelection(0);
        selectionRefreshPending = 1;
        RebuildAvailableActions();
        UpdateInterfaceBars();
        g_eventDispatcher->ClearMatchingArgumentsInCategory(reinterpret_cast<int>(this), RefreshSelection);
        break;
    }

    return 0;
}

void UserInput::HandleMapInputMessage(unsigned int message, unsigned int packedPoint, unsigned int argument)
{
    if (message == MapPointerLeft)
    {
        SelectCursor("default");
        mapInputActive = 0;
        return;
    }

    if (inputEnabled || !g_world || !g_mapView || (zoomMapInputActive && message != MapCycleUnitRequested) ||
        g_editorMode || !IsMapInputMessage(message))
    {
        return;
    }

    if (CarriesPointerPosition(message))
    {
        TrackPointer(*this, packedPoint);
    }

    CDesktop* desktop = static_cast<CDesktop*>(g_uiRootWindow);
    switch (message)
    {
    case MapPointerEntered:
        mapInputActive = 1;
        return;

    case MapPrimaryPressed:
        if (!pendingCommand)
        {
            BeginSelectionDrag(*this);
        }
        else if (CurrentPlayerCanCommand())
        {
            IssuePendingCommandAtCursor(*this);
        }
        else
        {
            return;
        }
        desktop->SetMouseCapture(g_mapViewport);
        return;

    case MapPrimaryReleased:
        desktop->SetMouseCapture(nullptr);
        EndSelectionDrag(*this, message);
        AcceptDraggedSelection(*this);
        UpdateSelection(1);
        return;

    case MapPrimaryDoubleClicked:
        EndSelectionDrag(*this, message);
        BuildSimilarUnitSelection();
        UpdateSelection(1);
        return;

    case MapSecondaryPressed:
        if (!CurrentPlayerCanCommand())
        {
            return;
        }
        if (pendingCommand)
        {
            SetPendingCommand(nullptr);
            return;
        }
        EndSelectionDrag(*this, message);
        IssueCommandAtCursor();
        return;

    case MapMiddleReleased:
        g_zoomMap->SetDesktop();
        return;

    case MapCycleUnitRequested:
        SelectLocalPlayerUnit(argument);
        return;

    case MapCommandHintUpdated:
        if (CurrentPlayerCanCommand() && mapInputActive)
        {
            UpdateCommandTargetAndHint(g_keyboardInput->IsKeyDown(VK_CONTROL));
        }
        return;

    case MapSelectionVisibilityUpdated:
        DiscardHiddenForeignSelection(*this);
        break;
    }

    UpdateCatapultPlacementPreview();
    if (draggingSelection)
    {
        UpdateSelectionDrag(*this);
    }
}

void UserInput::SelectLocalPlayerUnit(int direction)
{
    stl::deque<CVXMapObj*> candidates;
    {
        World* world = g_world;
        RectangleArea area(world->bounds);
        int playerIndex = LocalPlayerArrayIndex();
        world = g_world;
        world->CollectFilteredObjectsInArea(&candidates, &area, kAllObjectFlags,
            IsLivingLocalPlayerUnit, 0, playerIndex);

        stl::deque<CVXMapObj*> holders;
        world->CollectObjectsByFlagsInArea(&holders, &area, kAllObjectFlags);
        for (auto holder = holders.begin(); holder != holders.end(); ++holder)
        {
            CVXHolder* unitHolder = reinterpret_cast<CVXHolder*>(*holder);
            for (auto member = unitHolder->containedUnits.objectIds.begin();
                 member != reinterpret_cast<CVXHolder*>(*holder)->containedUnits.objectIds.end(); ++member)
            {
                CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(*member));
                if (IsLivingLocalPlayerUnit(object, 0))
                {
                    candidates.push_back(object);
                }
            }
        }
    }

    if (candidates.empty())
    {
        return;
    }

    bool cycle = false;
    if (GetObjectSelection(currentSelection).GetObjectCount() == 1)
    {
        CVXScriptObj* selected = GetObjectSelection(currentSelection).GetFirstObject();
        if (selected->definition->IsDerivedFromName("Hero"))
        {
            selected = GetObjectSelection(currentSelection).GetFirstObject();
            int playerIndex = LocalPlayerArrayIndex();
            cycle = selected->player->playerIndex == playerIndex;
        }
    }

    CVXMapObj* chosen;
    auto position = candidates.begin();
    if (cycle)
    {
        stl::sort(candidates.begin(), candidates.end(), CompareObjectHandlesDescending);
        CVXMapObj* selected = GetObjectSelection(currentSelection).GetFirstObject();
        position = stl::find(candidates.begin(), candidates.end(), selected);
        if (direction > 0)
        {
            ++position;
            if (position == candidates.end())
            {
                position = candidates.begin();
            }
        }
        else
        {
            if (position == candidates.begin())
            {
                position = candidates.end();
            }
            --position;
        }

        pendingSelection.selection.Clear();
        pendingSelectionAdditions.selection.Clear();
        availableActions.clear();
        UpdateSelection(1);
        chosen = *position;
    }
    else
    {
        unsigned int bestDistance = static_cast<CVXScriptObj*>(*position)->GetDistanceToPoint(
            placementPosition.x, placementPosition.y);
        chosen = *position;
        for (++position; position != candidates.end(); ++position)
        {
            unsigned int distance = static_cast<CVXScriptObj*>(*position)->GetDistanceToPoint(
                placementPosition.x, placementPosition.y);
            if (distance < bestDistance)
            {
                chosen = *position;
                bestDistance = distance;
            }
        }

        pendingSelection.selection.Clear();
        pendingSelectionAdditions.selection.Clear();
        availableActions.clear();
        UpdateSelection(1);
    }

    if (chosen && chosen->IsVisibleTo(g_game->currentPlayer) &&
        !(chosen->dwFlags & kObjectExcludedFromSelection))
    {
        CVXScriptObj* script = static_cast<CVXScriptObj*>(chosen);
        if (script->player->diplomacyFlags[g_game->currentPlayer->playerIndex] & kSelectionSoundDiplomacy)
        {
            PlaySelectionSound(chosen);
        }

        unsigned short objectId = chosen->Handle;
        pendingSelection.selection.AddObject(&objectId);
        UpdateSelection(1);
    }

    Point32 positionBuffer;
    CVXScriptObj* target = static_cast<CVXScriptObj*>(cycle ? *position : chosen);
    Point32 targetPosition = *target->GetTargetPosition(&positionBuffer);
    int height = g_world->SampleHeight(&targetPosition);
    targetPosition.y = ProjectSelectionY(targetPosition.y) - height;
    g_mapView->CenterOn(targetPosition.x, targetPosition.y, 0);
}

void UserInput::HandleZoomMapInputMessage(unsigned int message, Point32* position, unsigned short* targetId)
{
    if (!g_zoomMap->IsVisible())
    {
        return;
    }
    if (message != ZoomMapCommandPressed && message != ZoomMapSelectPressed)
    {
        return;
    }
    if (inputEnabled || !g_world || !g_mapView || !zoomMapInputActive)
    {
        return;
    }

    if (message == ZoomMapCommandPressed)
    {
        if (pendingCommand)
        {
            SetPendingCommand(nullptr);
        }
        else if (CurrentPlayerCanCommand())
        {
            IssueDefaultCommandAt(position, targetId);
        }
        return;
    }

    if (pendingCommand)
    {
        if (CurrentPlayerCanCommand())
        {
            IssuePendingCommandAt(position, targetId);
        }
        return;
    }

    CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*targetId));
    if (object)
    {
        pendingSelection.Clear();
        pendingSelectionAdditions.Clear();
        availableActions.clear();
        UpdateSelection(1);

        if (object->IsVisibleTo(g_game->currentPlayer) && !(object->dwFlags & UnselectableObjectFlag))
        {
            if (object->player->diplomacyFlags[g_game->currentPlayer->playerIndex] & SharedControlDiplomacyFlag)
            {
                PlayDefinitionSelectionSound(object);
            }
            const unsigned short objectId = object->Handle;
            pendingSelection.AddObject(&objectId);
            UpdateSelection(1);
        }
    }
    UpdateSelection(1);
}

void UserInput::AddToSelection(CVXScriptObj* object, int updateArgument)
{
    if (!object || !object->IsVisibleTo(g_game->currentPlayer) ||
        (object->dwFlags & kObjectExcludedFromSelection))
    {
        return;
    }

    if (object->player->diplomacyFlags[g_game->currentPlayer->playerIndex] & kSelectionSoundDiplomacy)
    {
        const stl::string& sound = object->definition->selectionSound;
        if (!sound.empty())
        {
            g_soundManager->PlaySound(sound.c_str(), kSelectionSoundPriority, kSelectionSoundCategory,
                object->position.x, object->position.y, 0, kSelectionSoundVolume);
        }
    }

    unsigned short objectId = object->Handle;
    pendingSelection.selection.AddObject(&objectId);
    UpdateSelection(updateArgument);
}

void UserInput::RemoveFromSelection(CVXScriptObj* object, int updateArgument)
{
    if (!object)
    {
        return;
    }

    unsigned short objectId = object->Handle;
    pendingSelection.selection.RemoveObject(&objectId);
    objectId = object->Handle;
    pendingSelectionAdditions.selection.RemoveObject(&objectId);
    UpdateSelection(updateArgument);
}

void UserInput::ClearSelection(unsigned int updateArgument)
{
    pendingSelection.selection.Clear();
    pendingSelectionAdditions.selection.Clear();
    availableActions.clear();
    UpdateSelection(updateArgument);
}

unsigned int UserInput::ReadSelectionCaptionEventToken()
{
    return static_cast<unsigned int>(currentSelection.selectionKind);
}

ObjectSelection* UserInput::GetSelection()
{
    return &GetObjectSelection(currentSelection);
}

int UserInput::IsObjectSelected(const unsigned short* objectId)
{
    const auto& identifiers = currentSelection.unitHandles;
    return stl::find(identifiers.begin(), identifiers.end(), *objectId) != identifiers.end();
}

void UserInput::SynchronizeSelectionCommands()
{
    sentSelection.Revalidate();
    pendingSelection.Revalidate();
    pendingSelection.AddSelection(&pendingSelectionAdditions.selection);
    pendingSelectionAdditions.selection.Clear();

    CVXCmdSelFilter* filter = new CVXCmdSelFilter;
    filter->Submit(g_game->currentPlayer);
    g_game->EnqueueLocalCommand(filter);

    CVXCmdSelRemove* volatile removed = new CVXCmdSelRemove;
    removed->Submit(g_game->currentPlayer);

    auto& pendingIds = pendingSelection.objectIds;
    auto& sentIds = sentSelection.unitHandles;
    for (auto position = sentIds.begin(); position != sentIds.end();)
    {
        const unsigned short identifier = *position;
        if (stl::find(pendingIds.begin(), pendingIds.end(), identifier) == pendingIds.end())
        {
            removed->handles.push_back(identifier);
            position = sentIds.erase(position);
        }
        else
        {
            ++position;
        }
    }

    if (!removed->handles.empty())
    {
        g_game->EnqueueLocalCommand(removed);
    }
    else
    {
        delete removed;
    }

    CVXCmdSelAdd* volatile added = new CVXCmdSelAdd;
    added->Submit(g_game->currentPlayer);
    for (unsigned short identifier : pendingIds)
    {
        if (stl::find(sentIds.begin(), sentIds.end(), identifier) == sentIds.end())
        {
            added->handles.push_back(identifier);
            sentIds.push_back(identifier);
        }
    }

    if (!added->handles.empty())
    {
        g_game->EnqueueLocalCommand(added);
    }
    else
    {
        delete added;
    }
}

void UserInput::RebuildPlayerSelection()
{
    pendingSelection.selection.Clear();
    pendingSelectionAdditions.selection.Clear();
    availableActions.clear();
    UpdateSelection(1);

    for (unsigned short identifier : g_game->currentPlayer->selection.unitHandles)
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(identifier));
        if (!object)
        {
            continue;
        }

        if (object->IsVisibleTo(g_game->currentPlayer) &&
            !(object->dwFlags & ExcludedFromPlayerSelectionFlag))
        {
            if (object->player->diplomacyFlags[g_game->currentPlayer->playerIndex] & SelectionSoundDiplomacyFlag)
            {
                PlaySelectionSound(object);
            }

            unsigned short selectedId = object->Handle;
            pendingSelection.selection.AddObject(&selectedId);
            UpdateSelection(1);
        }

        if (g_game->colorize && (object->dwFlags & TransferableObjectFlag) &&
            pendingSelection.selection.player != object->player)
        {
            object->SetPlayer(pendingSelection.selection.player->playerIndex);
            object->UpdateVisibleObject();
            object->RefreshVisibleObject();

            if (object->dwFlags & HeroObjectFlag)
            {
                CVXHero* hero = static_cast<CVXHero*>(object);
                for (auto childId = hero->army.objectIds.begin(); childId != hero->army.objectIds.end(); ++childId)
                {
                    CVXScriptObj* child = static_cast<CVXScriptObj*>(ResolveHandle(*childId));
                    child->SetPlayer(pendingSelection.selection.player->playerIndex);
                    child->UpdateVisibleObject();
                    child->RefreshVisibleObject();
                }
            }
        }
    }

    UpdateSelection(1);
}

void UserInput::RebuildAvailableActions()
{
    availableActions.clear();
    if (!currentSelection.CanControl())
    {
        return;
    }

    for (ScriptClassDefinition* definition : currentSelection.objectClasses)
    {
        for (unsigned int command : definition->specificCommands)
        {
            if (stl::find(availableActions.begin(), availableActions.end(), command) != availableActions.end())
            {
                continue;
            }

            for (unsigned short identifier : currentSelection.unitHandles)
            {
                CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(identifier));
                if (object && object->definition == definition &&
                    object->CanExecuteCommand(command))
                {
                    availableActions.push_back(command);
                    break;
                }
            }
        }
    }

    if (!currentSelection.objectClasses.empty())
    {
        ScriptClassDefinition* firstClass = currentSelection.objectClasses.front();
        for (unsigned int command : firstClass->commonCommands)
        {
            bool executableForAll = true;
            for (unsigned short identifier : currentSelection.unitHandles)
            {
                CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(identifier));
                const auto& commands = object->definition->commonCommands;
                if (stl::find(commands.begin(), commands.end(), command) == commands.end() ||
                    !object->CanExecuteCommand(command))
                {
                    executableForAll = false;
                    break;
                }
            }

            if (executableForAll)
            {
                availableActions.push_back(command);
            }
        }
    }

    availableActions.sort([](unsigned int left, unsigned int right)
    {
        return static_cast<int>(left) < static_cast<int>(right);
    });
    if (interfaceBar)
    {
        interfaceBar->SubmitTimedEvent(interfaceBar, AvailableActionsChangedEvent, 0, 0, 0);
    }
}

void UserInput::RemoveObjectFromSelection(CVXMapObj* object)
{
    unsigned short objectId = object->Handle;
    if (currentSelection.IsObjectSelected(&objectId) && currentSelection.GetObjectCount() > 1u)
    {
        currentSelection.selection.RemoveObject(&objectId);
        object->dwFlags &= ~kSelectedObjectFlag;
        if (object->spatialCell)
        {
            RecalculateSpatialCellFlags(object->spatialCell);
        }
        if (g_clickSelectDebugEnabled)
        {
            static_cast<CVXScriptObj*>(object)->SetDebug(0);
        }
    }

    CVXMapObj* volatile objectToRefresh = object;
    if (objectToRefresh)
    {
        objectId = object->Handle;
        pendingSelection.selection.RemoveObject(&objectId);
        objectId = object->Handle;
        pendingSelectionAdditions.selection.RemoveObject(&objectId);
        UpdateSelection(1);
    }
}

void UserInput::UpdateCommandHint(unsigned int x, unsigned int y, CVXScriptObj* target, unsigned int flags)
{
    if (g_mapViewport->lastChild)
    {
        return;
    }

    if (!currentSelection.selection.selectionKind)
    {
        g_game->SetHelpOverlayHiddenState(1);
    }
    if (!currentSelection.selection.selectionKind || !currentSelection.selection.CanControl())
    {
        if (g_game->helpText->text[0])
        {
            g_game->helpText->SetText(kEmptyTextLiteral);
            SelectCursor("default");
        }
        return;
    }

    Point32 point(static_cast<int>(x), static_cast<int>(y));
    if (currentAction)
    {
        CommandDefinition* command = currentAction->commandDefinition;
        ScriptClassDefinition* targetClass = target ? target->GetSelectionClass() : nullptr;
        auto hint = command->targetHints.find(targetClass);
        while (hint == command->targetHints.end() && targetClass)
        {
            targetClass = targetClass->parent;
            hint = command->targetHints.find(targetClass);
        }

        if (hint != command->targetHints.end())
        {
            const char* text = hint->second.first;
            for (ScriptClassDefinition* objectClass : currentSelection.selection.objectClasses)
            {
                unsigned short objectId;
                currentSelection.selection.FindObjectByClass(&objectId, objectClass);
                CVXScriptObj* unit = static_cast<CVXScriptObj*>(ResolveHandle(objectId));
                if (!unit)
                {
                    continue;
                }

                const char* actionName = command->GetActionNameText()->c_str();
                bool usable = targetClass
                    ? unit->IsObjectCommandAllowed(actionName, target)
                    : unit->CheckPointCommandAllowed(actionName, &point) != 0;
                if (usable)
                {
                    SetCommandHintIfChanged(text);
                    SelectCursor("select");
                    return;
                }
            }
        }

        stl::string prompt;
        prompt = g_gameLocalization->TranslateNoteText(command->targetPromptKey, kEmptyTextLiteral);
        g_game->helpText->SetText(prompt.c_str());
        SelectCursor("default");
        return;
    }

    CVXCmdUseItem* useItem = pendingCommand
        ? static_cast<CVXCmdUseItem*>(pendingCommand->CastTo(g_classNameCVXCmdUseItem))
        : nullptr;
    if (useItem)
    {
        CVXItem* item = static_cast<CVXItem*>(ResolveHandle(useItem->handle));
        if (!item)
        {
            return;
        }

        stl::string prompt;
        if (item->HasFlag(kItemTargetsObject))
        {
            prompt = "Select an object to use the item with";
        }
        else if (item->HasFlag(kItemTargetsLocation))
        {
            prompt = "Select a location to use the item on";
        }

        prompt = g_gameLocalization->TranslateNoteText(prompt, kEmptyTextLiteral);
        g_game->helpText->SetText(prompt.c_str());
        return;
    }

    CommandMatch best = {};
    for (ScriptClassDefinition* objectClass : currentSelection.selection.objectClasses)
    {
        unsigned short objectId;
        unsigned short* foundId = currentSelection.selection.FindObjectByClass(&objectId, objectClass);
        CVXScriptObj* unit = static_cast<CVXScriptObj*>(ResolveHandle(*foundId));
        if (!unit)
        {
            continue;
        }

        CommandMatch candidate;
        candidate = g_commandCatalog->FindAvailableCommand(unit, target, &point, &flags);
        if (!candidate.command)
        {
            continue;
        }
        if (best.command && best.command != candidate.command)
        {
            // The selected units would react differently, so no single hint fits.
            ClearCommandHint();
            SelectCursor(GetCommandCursor(best.command->cursorName.empty() ? candidate.command : best.command));
            return;
        }
        if (!best.command || (best.targetClass != candidate.targetClass
            && candidate.targetClass->inheritanceDepth < best.targetClass->inheritanceDepth))
        {
            best = candidate;
        }
    }

    if (best.command)
    {
        ScriptClassDefinition* targetClass = best.targetClass;
        auto hint = best.command->targetHints.find(targetClass);
        while (hint == best.command->targetHints.end() && targetClass && targetClass->parent)
        {
            targetClass = targetClass->parent;
            hint = best.command->targetHints.find(targetClass);
        }
        if (hint != best.command->targetHints.end())
        {
            SetCommandHintIfChanged(hint->second.second);
            SelectCursor(GetCommandCursor(best.command));
            return;
        }
    }

    ClearCommandHint();
}

void UserInput::ResetRegisteredCommandFromArgument(const CommandDefinition* command)
{
    oneTimeCommands.ResetCommand(command->index);
}

bool UserInput::CanIssueUICommand(const CommandDefinition* command)
{
    if (oneTimeCommands.IsCommandUsed(command->index))
        return false;

    if (command->availabilityKey[1])
    {
        CVXScriptObj* object = currentSelection.GetFirstObject();
        if (object && (object->dwFlags & PlayerCommandChecksFlag) &&
            !object->player->CanUseOneTimeCommand(command->index))
            return false;
    }

    return true;
}

void UserInput::SetPendingCommand(CVXCmdUser* command)
{
    if (g_game->game_over)
    {
        delete command;
        return;
    }

    if (pendingCommand)
    {
        delete pendingCommand;
        pendingCommand = nullptr;
    }
    pendingCommand = command;
    currentAction = command ? static_cast<CVXCmdUI*>(command->CastTo(g_cmdUIClassName)) : nullptr;
    if (currentAction)
    {
        const CommandDefinition* definition = currentAction->commandDefinition;
        if (definition->availabilityKey[0])
        {
            if (oneTimeCommands.IsCommandUsed(definition->index))
            {
                currentAction = nullptr;
                pendingCommand = nullptr;
                return;
            }
            oneTimeCommands.MarkCommandUsed(definition->index);
        }

        if (definition->targetlessSubmissionEnabled && definition->immediateSubmissionEnabled)
        {
            SubmitPendingCommand(*this, currentAction);
            return;
        }

        for (ScriptClassDefinition* objectClass : currentSelection.selection.objectClasses)
        {
            const char* actionName = currentAction->commandDefinition->GetActionNameText()->c_str();
            if (objectClass->FindScriptEntryByNameAndPayload(actionName, &g_voidObjectSignature))
            {
                SubmitPendingCommand(*this, pendingCommand);
                return;
            }
        }
    }
    else if (pendingCommand)
    {
        CVXCmdUseItem* useItem = static_cast<CVXCmdUseItem*>(pendingCommand->CastTo(g_classNameCVXCmdUseItem));
        if (useItem && useItem->CanUseWithoutTarget())
        {
            SubmitPendingCommand(*this, pendingCommand);
            return;
        }
    }

    if (mapInputActive)
    {
        bool controlPressed = g_keyboardInput->IsKeyDown(VK_CONTROL) != 0;
        UpdateCommandTargetAndHint(controlPressed);
    }
    else
    {
        SelectCursor("default");
    }
    UpdateInterfaceBars();
    UpdateCatapultPlacementPreview();
}

void UserInput::CreateInterfaceBars(
    Rect16 interfaceBounds, Rect16 commandBounds, const char* interfaceData, const char* commandData)
{
    if (commandBar)
    {
        delete commandBar;
        commandBar = nullptr;
    }
    if (interfaceBar)
    {
        delete interfaceBar;
        interfaceBar = nullptr;
    }

    commandBar = new CVXInterfaceWnd(g_uiRootWindow, interfaceData);
    interfaceBar = new CVXCmdInterface(g_uiRootWindow, &availableActions, commandData);

    int value;
    if (!g_gameplayConfiguration->ReadInteger("UIBars", "UIShowDelay", &value))
    {
        interfaceShowDelay = value;
    }
    else
    {
        LogInterfaceConfigurationError("Can't read UIShowDelay key from const ini");
    }

    if (!g_gameplayConfiguration->ReadInteger("UIBars", "UIHideDelay", &value))
    {
        interfaceHideDelay = value;
    }
    else
    {
        LogInterfaceConfigurationError("Can't read UIHideDelay key from const ini");
    }

    if (!g_gameplayConfiguration->ReadInteger("UIBars", "UIRefreshTime", &value))
    {
        commandBar->updateInterval = value;
        interfaceBar->updateInterval = value;
    }
    else
    {
        LogInterfaceConfigurationError("Can't read UIRefreshTime key from const ini");
    }

    commandBar->Initialize();
    interfaceBar->Initialize();

    if (!g_gameplayConfiguration->ReadInteger("UIBars", "CmdBarMaxButtons", &value))
    {
        if (interfaceBar)
        {
            CVXCmdInterface* commands =
                static_cast<CVXCmdInterface*>(interfaceBar->CastTo(kCVXCmdInterfaceClassName));
            if (commands)
            {
                commands->ResetCommandSlots(value);
            }
        }
    }
    else
    {
        LogInterfaceConfigurationError("Can't read CmdBarMaxButtons key from const ini");
    }

    commandBar->SetBounds(&interfaceBounds, 1, 1);
    interfaceBar->SetBounds(&commandBounds, 1, 1);

    if (!g_gameplayConfiguration->ReadInteger("UIBars", "UIAutohide", &value))
    {
        bool autohide = value != 0;
        commandBar->ModifyFlags(autohide ? kInterfaceBarAutohideFlag : 0,
            autohide ? 0 : kInterfaceBarAutohideFlag, 1);
        interfaceBar->ModifyFlags(autohide ? kInterfaceBarAutohideFlag : 0,
            autohide ? 0 : kInterfaceBarAutohideFlag, 1);
        SetInterfaceBarVisibility(commandBar, !autohide);
        SetInterfaceBarVisibility(interfaceBar, !autohide);
        interfaceBarsVisible = !autohide;
    }
    else
    {
        LogInterfaceConfigurationError("Can't read UIAutohide key from const ini");
    }

    commandBar->SubmitTimedEvent(commandBar, kInterfaceBarRefreshEvent, 0, 0, 0);
    interfaceBar->SubmitTimedEvent(interfaceBar, kInterfaceBarRefreshEvent, 0, 0, 0);
}

void UserInput::DestroyInterfaceWindows()
{
    g_eventDispatcher->ClearMatchingArguments(reinterpret_cast<int>(this));
    if (commandBar)
    {
        delete commandBar;
        commandBar = nullptr;
    }
    if (interfaceBar)
    {
        delete interfaceBar;
        interfaceBar = nullptr;
    }
    if (emptySelectionMenu)
    {
        delete emptySelectionMenu;
        emptySelectionMenu = nullptr;
    }
}

void UserInput::ScheduleInterfaceBarsShow()
{
    if (interfaceBarsVisible)
        return;

    g_eventDispatcher->ClearMatchingArgumentsInCategory(reinterpret_cast<int>(this), HideInterfaceBarsEvent);
    InterfaceBarEvent event;
    event.eventId = ShowInterfaceBarsEvent;
    event.target = this;
    event.source = this;
    event.targetTag = CallbackArgumentTag;
    event.sourceTag = CallbackArgumentTag;
    unsigned int now = g_keyboardInput->GetEventStamp();
    event.startTime = now;
    event.endTime = now + interfaceShowDelay;
    g_eventDispatcher->CopyAndEnqueueTaggedRecord(&event);
    interfaceBarsVisible = 1;
}

void UserInput::ScheduleInterfaceBarsHide()
{
    if (!interfaceBarsVisible)
        return;

    g_eventDispatcher->ClearMatchingArgumentsInCategory(reinterpret_cast<int>(this), ShowInterfaceBarsEvent);
    InterfaceBarEvent event;
    event.eventId = HideInterfaceBarsEvent;
    event.target = this;
    event.source = this;
    event.targetTag = CallbackArgumentTag;
    event.sourceTag = CallbackArgumentTag;
    unsigned int now = g_keyboardInput->GetEventStamp();
    event.startTime = now;
    event.endTime = now + interfaceHideDelay;
    g_eventDispatcher->CopyAndEnqueueTaggedRecord(&event);
    interfaceBarsVisible = 0;
}

void UserInput::UpdateInterfaceBars()
{
    if (!commandBar || !interfaceBar || !emptySelectionMenu)
    {
        return;
    }

    unsigned int selectionKind = currentSelection.selection.selectionKind;
    int control = currentSelection.selection.CanControl();
    if (secondaryInputEnabled)
    {
        commandBar->ModifyFlags(0, kWindowVisibleFlag, 1);
        interfaceBar->ModifyFlags(0, kWindowVisibleFlag, 1);
        emptySelectionMenu->ModifyFlags(0, kWindowVisibleFlag, 1);
        return;
    }

    commandBar->ModifyFlags(kWindowVisibleFlag, 0, 1);
    interfaceBar->ModifyFlags(kWindowVisibleFlag, 0, 1);
    if (selectionKind == 0)
    {
        emptySelectionMenu->Initialize();
        emptySelectionMenu->ModifyFlags(kWindowVisibleFlag, 0, 1);
        interfaceBar->initiallyVisible = 0;
    }
    else
    {
        emptySelectionMenu->ModifyFlags(0, kWindowVisibleFlag, 1);
        interfaceBar->initiallyVisible = 1;
    }

    if (selectionKind != g_lastSelectionRefreshSelection || control != g_lastSelectionRefreshArgument)
    {
        commandBar->SubmitTimedEvent(commandBar, kInterfaceBarSelectionChangedEvent, 0, 0, 0);
    }

    bool controlsDisabled = g_game->currentPlayer->status != kQuitReplacementInputState || inputEnabled;
    commandBar->SetControlsDisabled(controlsDisabled);
    interfaceBar->SetControlsDisabled(controlsDisabled);
    commandBar->SubmitTimedEvent(commandBar, kInterfaceBarRefreshEvent, selectionRefreshPending == 0, 0, 0);
    interfaceBar->SubmitTimedEvent(interfaceBar, kInterfaceBarRefreshEvent, selectionRefreshPending == 0, 0, 0);
    selectionRefreshPending = 0;
    g_lastSelectionRefreshSelection = selectionKind;
    g_lastSelectionRefreshArgument = control;
}

void UserInput::HandleKeyEvent(int message, unsigned int keyData, unsigned int payload)
{
    const unsigned short key = static_cast<unsigned short>(keyData);
    switch (key)
    {
    case VK_ESCAPE:
        if (message == kKeyReleased && !g_editorMode && !g_ingameChatWindow)
        {
            if (pendingCommand)
            {
                SetPendingCommand(nullptr);
                return;
            }
            if (currentSelection.GetObjectCount())
            {
                DiscardSelection(*this);
                return;
            }
            if (!g_notesWindowBlocksControllerEvents)
            {
                HandleControllerMenuKey(*this);
                return;
            }
        }
        break;
    case VK_OEM_2:
        if (message == kKeyPressed && !g_editorMode && !g_ingameChatWindow)
        {
            if (g_keyboardInput->IsKeyDown(VK_SHIFT))
            {
                g_teamStatus->PreviousScoreMode();
            }
            else
            {
                g_teamStatus->NextScoreMode();
            }
        }
        break;
    case VK_OEM_PERIOD:
        if (message == kKeyPressed && !g_editorMode && !g_ingameChatWindow)
        {
            g_teamStatus->ToggleStatusOnly();
        }
        break;
    case VK_OEM_5:
        if (message == kKeyPressed)
        {
            if (!g_editorMode && !g_ingameChatWindow && !g_entityLayerDimmingEnabled)
            {
                g_entityLayerDimmingEnabled = 1;
                g_mapViewport->Invalidate(nullptr, 1);
            }
        }
        else if (message == kKeyReleased && !g_editorMode && !g_ingameChatWindow
                 && g_entityLayerDimmingEnabled)
        {
            g_entityLayerDimmingEnabled = 0;
            g_mapViewport->Invalidate(nullptr, 1);
        }
        break;
    }

    const bool multiplayer = IsMultiplayerSession() != 0;
    switch (key)
    {
    case VK_F1:
        if (message == kKeyPressed && !g_editorMode && !g_ingameChatWindow)
        {
            ShowHelp(nullptr, nullptr);
        }
        break;
    case VK_F2:
        if (message == kKeyPressed && !g_editorMode && !g_ingameChatWindow && !multiplayer
            && !HasEnabledGameSettingsFlag() && !g_activeConversation && !g_game->game_over)
        {
            OpenSaveDialogForCurrentGame();
            g_suppressNextControllerStateEvent = 1;
        }
        break;
    case VK_F3:
        if (message == kKeyPressed && !g_editorMode && !g_ingameChatWindow && !multiplayer)
        {
            OpenLoadDialogForCurrentGame();
            g_suppressNextControllerStateEvent = 1;
        }
        break;
    case VK_F4:
        if (message == kKeyPressed && !g_editorMode && !g_ingameChatWindow)
        {
            g_teamStatus->NextScoreMode();
        }
        break;
    case VK_F5:
        if (message == kKeyPressed && !g_editorMode && !g_ingameChatWindow && multiplayer
            && !HasEnabledGameSettingsFlag())
        {
            OpenDiplomacyWindow();
        }
        break;
    case VK_F6:
        if (message == kKeyPressed && !g_editorMode && !g_ingameChatWindow && !multiplayer
            && !HasEnabledGameSettingsFlag() && !g_activeConversation && !g_game->game_over)
        {
            Quicksave();
        }
        break;
    case VK_F7:
        if (message == kKeyPressed && !g_editorMode && !g_ingameChatWindow && g_game->savedGameActionsEnabled)
        {
            SelectParty();
        }
        break;
    case VK_F8:
        if (message == kKeyPressed && !g_editorMode && !g_ingameChatWindow && g_game->savedGameActionsEnabled
            && !HasEnabledGameSettingsFlag())
        {
            CVXSPath notesPath;
            notesPath.IsDestinationFound();
            ShowNotes(stl::string(""));
        }
        break;
    case VK_F9:
        if (message == kKeyPressed && !g_editorMode && !g_ingameChatWindow && !multiplayer)
        {
            if (gameMenu)
            {
                ControllerEvent event;
                event.notificationCode = kCloseMenuNotification;
                event.target = this;
                event.source = this;
                event.targetKind = 3;
                event.sourceKind = 3;
                const unsigned int stamp = g_keyboardInput->GetEventStamp();
                event.firstStamp = stamp;
                event.secondStamp = stamp;
                g_eventDispatcher->CopyAndEnqueueTaggedRecord(&event);
            }
            Quickload();
        }
        break;
    case VK_F10:
        if (message == kKeyPressed && !g_editorMode && !g_ingameChatWindow
            && !g_notesWindowBlocksControllerEvents)
        {
            HandleControllerMenuKey(*this);
        }
        break;
    }

    const int selectionKind = currentSelection.selection.selectionKind;
    const bool canControlSelection = currentSelection.CanControl() != 0;
    if (key == VK_HOME)
    {
        if (message == kKeyPressed)
        {
            switch (selectionKind)
            {
            case kSingleUnitSelection:
            case kUnitGroupSelection:
            {
                CVXUnit* unit = AsSelectionUnit(ResolveSelectionObject(pendingSelection.objectIds.front()));
                if (unit)
                {
                    Point32 position;
                    CenterSelectionPoint(*unit->GetTargetPosition(&position));
                }
                break;
            }
            case kMultipleUnitsSelection:
            {
                Point32 total(0, 0);
                int count = 0;
                for (unsigned short objectId : pendingSelection.objectIds)
                {
                    CVXUnit* unit = AsSelectionUnit(ResolveSelectionObject(objectId));
                    if (unit)
                    {
                        Point32 position;
                        unit->GetTargetPosition(&position);
                        total.x += position.x;
                        total.y += position.y;
                        ++count;
                    }
                }
                const Point32 average(total.x / count, total.y / count);
                unsigned int nearestDistance = ~0u;
                Point32 chosen;
                for (unsigned short objectId : pendingSelection.objectIds)
                {
                    CVXUnit* unit = AsSelectionUnit(ResolveSelectionObject(objectId));
                    if (!unit)
                    {
                        continue;
                    }
                    Point32 position;
                    const unsigned int distance =
                        IntegerSquareRoot(SelectionDistanceSquared(*unit->GetTargetPosition(&position), average));
                    if (distance < nearestDistance)
                    {
                        nearestDistance = distance;
                        Point32 target;
                        chosen = *unit->GetTargetPosition(&target);
                    }
                }
                CenterSelectionPoint(chosen);
                break;
            }
            case kSingleObjectSelection:
            case kMultipleObjectsSelection:
            {
                CVXMapObj* object = ResolveSelectionObject(pendingSelection.objectIds.front());
                if (object)
                {
                    CenterSelectionPoint(object->position);
                }
                break;
            }
            }
        }
    }
    else if (key == VK_PRIOR || key == VK_NEXT || key == VK_INSERT || key == VK_DELETE)
    {
        if (message == kKeyPressed && canControlSelection
            && (selectionKind == kMultipleUnitsSelection || selectionKind == kUnitGroupSelection))
        {
            FilterSelectionByKeyboard(*this, key);
        }
    }
    else if (key == VK_OEM_COMMA && message == kKeyPressed && !g_editorMode && !g_ingameChatWindow
             && !g_activeConversation)
    {
        const bool shift = g_keyboardInput->IsKeyDown(VK_SHIFT) != 0;
        SelectLocalPlayerUnit(shift ? 1 : -1);
    }

    if (inputEnabled || g_editorMode || g_game->currentPlayer->status != 1)
    {
        return;
    }
    if (message == kKeyPressed && key >= '0' && key <= '9')
    {
        if (g_keyboardInput->IsKeyDown(VK_CONTROL))
        {
            if (currentSelection.CanControl())
            {
                UserInput* owner = g_userInput;
                owner->pendingSelection.Revalidate();
                owner->pendingSelection.AddSelection(&owner->pendingSelectionAdditions);
                owner->pendingSelectionAdditions.Clear();
                owner->selectionRefreshPending = 1;
                owner->UpdateSelection(0);
                owner->SynchronizeSelectionCommands();
                CVXCmdSelSetNum* command = new CVXCmdSelSetNum;
                command->Submit(g_game->currentPlayer);
                command->number = static_cast<unsigned char>(keyData - '0');
                g_game->EnqueueLocalCommand(command);
            }
        }
        else
        {
            const int preserveSelection = g_keyboardInput->IsKeyDown(VK_SHIFT);
            const unsigned int now = g_keyboardInput->GetEventStamp();
            const int digit = key - '0';
            if (digit == g_lastActivatedShortcutDigit
                && now - g_lastShortcutActivationTime < static_cast<unsigned int>(g_userInputCenterSelectionWaitTime)
                && currentSelection.GetObjectCount())
            {
                const int centerX = (g_mapView->viewport.right + g_mapView->viewport.left) / 2;
                const int centerY = (g_mapView->viewport.bottom + g_mapView->viewport.top) / 2;
                Point32 position;
                UnprojectTerrainPoint(&position, centerX, centerY);
                const unsigned int groupKey =
                    (keyData & 0xffffff00u) | static_cast<unsigned char>(keyData - '0');
                if (g_userInput->SelectShortcutGroup(groupKey, preserveSelection))
                {
                    unsigned int count = static_cast<unsigned int>(currentSelection.objectIds.size());
                    position.x = 0;
                    position.y = 0;
                    if (count)
                    {
                        for (unsigned short objectId : currentSelection.objectIds)
                        {
                            CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveSelectionObject(objectId));
                            if (!object)
                            {
                                --count;
                            }
                            else
                            {
                                Point32 target;
                                Point32* targetPosition = object->GetTargetPosition(&target);
                                position.x += targetPosition->x;
                                position.y += targetPosition->y;
                            }
                        }
                        if (count)
                        {
                            position.x = static_cast<unsigned int>(position.x) / count;
                            position.y = static_cast<unsigned int>(position.y) / count;
                        }
                    }
                }
                Point32 projected = position;
                const unsigned int height = g_world->SampleHeight(&projected);
                position.x = projected.x;
                position.y = ((projected.y * 181) >> 8) - height;
                const Point32 center(centerX, centerY);
                const int distance = static_cast<int>(IntegerSquareRoot(SelectionDistanceSquared(center, position)));
                if (distance <= g_userInputViewDontChangeLimit)
                {
                    return;
                }
                g_mapView->CenterOn(position.x, position.y, 0);
                g_zoomMap->CaptureMapViewCenter();
                return;
            }
            else if (g_userInput->SelectShortcutGroup(static_cast<unsigned char>(keyData - '0'), preserveSelection))
            {
                g_lastShortcutActivationTime = now;
                g_lastActivatedShortcutDigit = digit;
            }
        }
    }
    else if ((message == kKeyPressed || message == kKeyReleased) && key == VK_CONTROL)
    {
        CVXCmdInterface* controls = interfaceBar
            ? static_cast<CVXCmdInterface*>(interfaceBar->CastTo(kCVXCmdInterfaceClassName)) : nullptr;
        if (controls)
        {
            controls->RebuildCommandControls();
        }
    }
    else if (message == kKeyPressed)
    {
        CVXCmdInterface* controls = interfaceBar
            ? static_cast<CVXCmdInterface*>(interfaceBar->CastTo(kCVXCmdInterfaceClassName)) : nullptr;
        if (controls)
        {
            controls->ActivateCommandByHotkey(CommandHotkeyCharacter(key, keyData));
        }
    }
    if (commandBar)
    {
        commandBar->HandleKeyEvent(message, keyData, payload);
    }
}

void UserInput::SubmitNextTickControllerEvent()
{
    EnqueueControllerEvent(this, kNextTickNotification, 1);
}

void UserInput::SubmitCurrentTickControllerEvent()
{
    EnqueueControllerEvent(this, kCurrentTickNotification, 0);
}

void InvokeKeyboardInputRefresh()
{
    g_keyboardInput->ProcessEvents();
}

int Script_ViewSlot(ScriptStack& stack)
{
    constexpr int MapCoordinateScale = 128;
    const int centerX = static_cast<int>(static_cast<unsigned int>(g_mapView->viewport.right)
        + static_cast<unsigned int>(g_mapView->viewport.left)) / 2;
    const int centerY = static_cast<int>(static_cast<unsigned int>(g_mapView->viewport.bottom)
        + static_cast<unsigned int>(g_mapView->viewport.top)) / 2;
    Point32 terrainPosition;
    UnprojectTerrainPoint(&terrainPosition, centerX, centerY);
    stack.Push<Point32>({centerX / MapCoordinateScale, centerY / MapCoordinateScale});
    return 0;
}

int Script_GetMouseXY(ScriptStack& stack)
{
    Point16 cursorPosition;
    g_keyboardInput->ReadCursorAndDispatchWindow(&cursorPosition);
    Point32 terrainPosition;
    UnprojectTerrainPoint(&terrainPosition, cursorPosition.x, cursorPosition.y);
    PrintConsoleFormatted(g_game->console, "Mouse at %d : %d", cursorPosition.x, cursorPosition.y);
    return 0;
}

namespace
{
ScriptClassDefinition* FindSelectionDisplayClass(const char* name)
{
    const auto entry = g_objectClassRegistry->classes.find(stl::string(name));
    if (entry == g_objectClassRegistry->classes.end())
    {
        return nullptr;
    }
    return entry->second;
}

const unsigned short NoObjectHandle = 0xffff;

enum ItemTargetFlag
{
    LocationTarget = 1,
    ObjectTarget = 2
};

CVXScriptObj* PickCommandTarget(const Point32& projectedPosition)
{
    CVXMapObj* object = g_mapView->FindObjectNearProjectedPoint(&projectedPosition, IsSelectableObject);
    CObject* objectInterface = object;
    return objectInterface ? static_cast<CVXScriptObj*>(objectInterface->CastTo(g_scriptObjClassName)) : nullptr;
}

void SetSelectionHintIfChanged(const char* message)
{
    if (strcmp(message, g_game->helpText->text) != 0)
        g_game->helpText->SetText(message);
}

void SelectCommandCursor(const CommandDefinition& command)
{
    SelectCursor(command.cursorName.empty() ? "default" : command.cursorName.c_str());
}

int ReadMultipleTrainingCount()
{
    int multipleCount;
    g_gameplayConfiguration->ReadInteger("GamePlay", "TrainMultipleCount", &multipleCount);
    return multipleCount;
}

const unsigned short InvalidObjectHandle = 0xffff;
const int InterfaceRandomGenerator = 1;
const int BlockedPlacementAnimation = 1;

void ShowPositionFeedback(Point32* position)
{
    CVXFeedback* feedback = new CVXFeedback(position);
    feedback->Initialize();
}

void HighlightLivingTarget(unsigned short targetId)
{
    CVXScriptObj* target = static_cast<CVXScriptObj*>(ResolveHandle(targetId));
    if (!IsNullOrDead(target))
    {
        ApplyObjectHighlightSettings(target);
    }
}

void PlayRandomAcknowledgement(stl::list<unsigned short>& unitHandles)
{
    if (unitHandles.empty())
    {
        return;
    }

    const int unitCount = static_cast<int>(unitHandles.size());
    const int speakerIndex = g_game->randomGenerators[InterfaceRandomGenerator].NextInt(0, unitCount - 1);

    stl::list<unsigned short>::iterator speaker = unitHandles.begin();
    stl::advance(speaker, speakerIndex);
    PlayUnitTalkSound(static_cast<CVXUnit*>(ResolveHandle(*speaker)));
}

// User commands share the queue with every other command but only have CObject as a common base.
void EnqueueUserCommand(CVXCmdUser* command)
{
    g_game->EnqueueLocalCommand(static_cast<CVXCmdBase*>(static_cast<CObject*>(command)));
}
}

ScriptClassDefinition* UserInput::GetSelectionDisplayClass()
{
    if (currentSelection.GetObjectCount() == 0)
    {
        return FindSelectionDisplayClass("Empty");
    }

    if (currentSelection.GetObjectCount() > 1)
    {
        auto* definition = static_cast<ScriptClassDefinition*>(currentSelection.GetCommonClass());
        return FindSelectionDisplayClass(definition->IsDerivedFromName("Wagon") ? "Wagons" : "Multi");
    }

    if ((currentSelection.GetFirstObject()->definition)->IsDerivedFromName("Hero"))
    {
        CVXScriptObj* object = currentSelection.GetFirstObject();
        CVXHero* hero = object && (object->dwFlags & HeroObjectFlag) ? static_cast<CVXHero*>(object) : nullptr;
        if (hero->army.objectIds.empty())
        {
            return FindSelectionDisplayClass("Unit");
        }
    }

    if (!(currentSelection.GetFirstObject()->definition)->IsDerivedFromName("Wagon"))
    {
        return currentSelection.GetFirstObject()->definition;
    }

    CVXWagon* wagon = static_cast<CVXWagon*>(currentSelection.GetFirstObject());
    return FindSelectionDisplayClass(wagon->cargoType ? "WagonFood" : "WagonGold");
}

void UserInput::UpdateCommandTargetAndHint(unsigned int argument)
{
    if (!g_mapViewport->IsAreaUnobscured(nullptr) || g_mapViewport->lastChild)
        return;

    if (!currentSelection.selection.selectionKind)
        g_game->SetHelpOverlayHiddenState(1);

    if (previewHidden)
    {
        if (GetInfoBarManager())
            GetInfoBarManager()->RefreshSelectedPanelTooltip();
        return;
    }

    if (!currentSelection.selection.selectionKind || !currentSelection.selection.CanControl())
    {
        if (StringLength(g_game->helpText->text))
        {
            g_game->helpText->SetText(kEmptyTextLiteral);
            SelectCursor("default");
        }
        return;
    }

    commandTarget = PickCommandTarget(projectedCursorPosition);
    if (!CanTargetVisibleObjectAtExploredPoint(commandTarget, &projectedCursorPosition))
        commandTarget = nullptr;

    if (commandTarget)
    {
        ScriptObjectList candidates;
        currentSelection.CopySelectedObjectIds(&candidates);
        unsigned short targetId = commandTarget->Handle;
        g_waitManager->HasMatchingObjectPair(&targetId, &candidates);
    }

    if (currentAction)
    {
        ScriptClassDefinition* targetClass = commandTarget
            ? reinterpret_cast<ScriptClassDefinition*>(commandTarget->definition) : nullptr;
        CommandDefinition* command = currentAction->commandDefinition;
        auto hint = command->targetHints.find(targetClass);
        while (hint == command->targetHints.end() && targetClass)
        {
            targetClass = targetClass->parent;
            hint = command->targetHints.find(targetClass);
        }

        if (hint != command->targetHints.end())
        {
            for (ScriptClassDefinition* selectedClass : currentSelection.selection.objectClasses)
            {
                unsigned short objectId;
                currentSelection.FindObjectByClass(&objectId, selectedClass);
                CVXScriptObj* actor = static_cast<CVXScriptObj*>(ResolveHandle(objectId));
                if (!actor)
                    continue;

                bool allowed;
                if (targetClass)
                    allowed = actor->IsObjectCommandAllowed(command->GetActionNameText()->c_str(), commandTarget);
                else
                    allowed = actor->CheckPointCommandAllowed(command->GetActionNameText()->c_str(),
                                                              &placementPosition) != 0;
                if (allowed)
                {
                    SetSelectionHintIfChanged(hint->second.first);
                    SelectCursor("select");
                    return;
                }
            }
        }

        stl::string message;
        message = g_gameLocalization->TranslateNoteText(command->targetPromptKey, "");
        g_game->helpText->SetText(message.c_str());
        SelectCursor("default");
        return;
    }

    CVXCmdUseItem* useItem = pendingCommand
        ? static_cast<CVXCmdUseItem*>(pendingCommand->CastTo(g_classNameCVXCmdUseItem)) : nullptr;
    if (useItem)
    {
        CVXItem* item = static_cast<CVXItem*>(ResolveHandle(static_cast<unsigned short>(useItem->handle)));
        if (!item)
            return;

        stl::string message;
        if (item->HasFlag(ObjectTarget))
            message = "Select an object to use the item with";
        else if (item->HasFlag(LocationTarget))
            message = "Select a location to use the item on";

        message = g_gameLocalization->TranslateNoteText(message, "");
        g_game->helpText->SetText(message.c_str());
        return;
    }

    CommandMatch chosen = {};
    for (ScriptClassDefinition* selectedClass : currentSelection.selection.objectClasses)
    {
        unsigned short objectId;
        unsigned short* selectedId = currentSelection.FindObjectByClass(&objectId, selectedClass);
        CVXScriptObj* actor = static_cast<CVXScriptObj*>(ResolveHandle(*selectedId));
        if (!actor)
            continue;

        CommandMatch candidate = g_commandCatalog->FindAvailableCommand(actor, commandTarget,
                                                                       &placementPosition, &argument);
        if (!candidate.command)
            continue;
        if (!chosen.command)
        {
            chosen = candidate;
            continue;
        }
        if (chosen.command != candidate.command)
        {
            if (g_game->helpText->text[0])
                g_game->helpText->SetText(kEmptyTextLiteral);
            if (!chosen.command->cursorName.empty())
                SelectCursor(chosen.command->cursorName.c_str());
            else
                SelectCommandCursor(*candidate.command);
            return;
        }
        if (chosen.targetClass != candidate.targetClass &&
            chosen.targetClass->inheritanceDepth > candidate.targetClass->inheritanceDepth)
            chosen = candidate;
    }

    if (chosen.command)
    {
        auto hint = chosen.command->targetHints.end();
        if (chosen.targetClass)
        {
            hint = chosen.command->targetHints.find(chosen.targetClass);
            while (hint == chosen.command->targetHints.end())
            {
                chosen.targetClass = chosen.targetClass->parent;
                if (!chosen.targetClass)
                    break;
                hint = chosen.command->targetHints.find(chosen.targetClass);
            }
        }
        else
        {
            hint = chosen.command->targetHints.find(nullptr);
        }

        if (hint != chosen.command->targetHints.end())
        {
            SetSelectionHintIfChanged(hint->second.second);
            SelectCommandCursor(*chosen.command);
            return;
        }
    }

    if (g_game->helpText->text[0])
        g_game->helpText->SetText(kEmptyTextLiteral);
}

void UserInput::UpdateCommandModifiers()
{
    pendingCommand->modifier0 = g_keyboardInput->IsKeyDown(VK_CONTROL) != 0;
    if (currentAction && currentAction->commandDefinition->multipleTrainingEnabled)
    {
        if (pendingCommand->modifier0)
        {
            CVXCmdUIMultiple* replacement =
                new CVXCmdUIMultiple(*currentAction, ReadMultipleTrainingCount());
            delete pendingCommand;
            replacement->Submit(g_game->currentPlayer);
            currentAction = replacement;
            pendingCommand = replacement;
        }
        pendingCommand->modifier1 = 0;
        return;
    }

    pendingCommand->modifier1 = g_keyboardInput->IsKeyDown(VK_SHIFT) == 0;
}

void UserInput::IssueCommandAtCursor()
{
    if (!currentSelection.selection.selectionKind || !currentSelection.selection.CanControl())
        return;

    CVXScriptObj* target = PickCommandTarget(projectedCursorPosition);
    if (!CanTargetVisibleObjectAtExploredPoint(target, &projectedCursorPosition))
        target = nullptr;
    else if (target)
    {
        ScriptObjectList candidates;
        currentSelection.CopySelectedObjectIds(&candidates);
        unsigned short targetId = target->Handle;
        if (g_waitManager->TryIssuePairedAction(&targetId, &candidates))
            return;
    }

    unsigned short targetId = target ? target->Handle : NoObjectHandle;
    IssueDefaultCommandAt(&placementPosition, &targetId);
}

void UserInput::IssueDefaultCommandAt(Point32* position, unsigned short* targetId)
{
    if (!currentSelection.selectionKind || !currentSelection.CanControl())
    {
        return;
    }

    SynchronizeSelectionCommands();

    CVXCmdDefault* command = new CVXCmdDefault;
    command->Submit(g_game->currentPlayer);
    command->handle = *targetId;
    command->x = *position;
    command->modifier1 = !g_keyboardInput->IsKeyDown(VK_SHIFT);

    const bool controlPressed = g_keyboardInput->IsKeyDown(VK_CONTROL) != 0;
    command->modifier0 = controlPressed;

    if (*targetId != InvalidObjectHandle)
    {
        HighlightLivingTarget(*targetId);
    }
    else if (HasMatchingCommandForSelection(&currentSelection, position, controlPressed))
    {
        ShowPositionFeedback(position);
    }

    PlayRandomAcknowledgement(currentSelection.unitHandles);
    EnqueueUserCommand(command);
}

void UserInput::IssuePendingCommandAt(Point32* position, unsigned short* targetId)
{
    if (!pendingCommand)
    {
        return;
    }
    if (placementPreview && (placementPreview->GetAnimationState() == BlockedPlacementAnimation ||
                             zoomMapInputActive || previewHidden))
    {
        return;
    }
    if (!currentSelection.selectionKind || !currentSelection.CanControl())
    {
        return;
    }

    SynchronizeSelectionCommands();

    if (*targetId != InvalidObjectHandle)
    {
        HighlightLivingTarget(*targetId);
    }
    else
    {
        ShowPositionFeedback(position);
    }

    PlayRandomAcknowledgement(currentSelection.unitHandles);

    pendingCommand->handle = *targetId;
    pendingCommand->x = *position;
    UpdateCommandModifiers();
    EnqueueUserCommand(pendingCommand);

    // The queue owns the command now, so it must not be released when the pending command is reset.
    pendingCommand = nullptr;
    SetPendingCommand(nullptr);
}

unsigned int UserInput::IsSecondaryInputEnabled()
{
    return secondaryInputEnabled;
}
