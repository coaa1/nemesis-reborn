#include "ui/SelectionController.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "base/Strings.h"
#include "editor/DefaultTool.h"
#include "engine/ScriptObjectList.h"
#include "game/CommandRegistry.h"
#include "game/CommandSubmission.h"
#include "game/GameSoundManager.h"
#include "game/Hero.h"
#include "game/Item.h"
#include "game/ObjectSelection.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjects.h"
#include "game/ScriptQueries.h"
#include "game/ScriptWaits.h"
#include "game/Unit.h"
#include "game/UserCommand.h"
#include "game/Wagon.h"
#include "game/WaitManager.h"
#include "graphics/CursorManager.h"
#include "resource/HandleObject.h"
#include "ui/BasicGame.h"
#include "ui/InfoBar.h"
#include "ui/InterfaceCommand.h"
#include "ui/InterfaceWindow.h"
#include "ui/MapView.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ObjectHighlight.h"
#include "ui/ScriptInterface.h"
#include "ui/UserInput.h"
#include "world/Area.h"
#include "world/MapObject.h"
#include "world/ObjectFeedback.h"
#include "world/RandomMapGenerator.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/list.h"
#include "stl/memory.h"
#include "stl/string.h"

namespace
{
constexpr unsigned int kUnitObjectFlag = 0x00400000;
constexpr unsigned int kBuildingObjectFlag = 0x00800000;
constexpr unsigned int kHeroObjectFlag = 0x01000000;
constexpr unsigned int kUnselectableUnitFlag = 0x00800000;
constexpr unsigned int kSelectionSoundPriority = 4500;
constexpr unsigned int kSelectionSoundCategory = 7;
constexpr unsigned int kTalkSoundPriority = 3000;
constexpr unsigned int kTalkSoundCategory = 3;
constexpr unsigned int kFullSoundVolume = 100;
constexpr int kArmyTalkThreshold = 40;
constexpr unsigned int kLowByteMask = 0xffu;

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

constexpr unsigned int kObjectExcludedFromSelection = 0x08000000;
constexpr unsigned int kUnitObject = 0x00400000;
constexpr unsigned int kUnitExcludedFromRectangle = 1u << 23;
constexpr unsigned int kItemAddedNotification = 0x17050003;
constexpr unsigned int kItemRemovedNotification = 0x17050004;
constexpr unsigned int kCurrentTickNotification = 0x17050016;
constexpr unsigned int kNextTickNotification = 0x17050017;
constexpr unsigned short kControllerEventKind = 3;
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

int ProjectSelectionY(int y)
{
    return static_cast<int>(static_cast<unsigned int>(y) * kProjectionNumerator) >> kProjectionShift;
}

constexpr unsigned int kLivingUnitFlag = 0x01000000;
constexpr int kSelectionQueryMargin = 512;
constexpr int kSpatialCellSize = 256;
constexpr int kSpatialGridColumns = 128;
constexpr int kPartialRectangleOverlap = 1;
constexpr int kContainedRectangleOverlap = 2;
constexpr unsigned int kHealthRatioScale = 1000;
constexpr unsigned int kRetainedRatioBytes = 0xffffff00;

struct AvailableCommandResult
{
    unsigned int payload[3];
    int matched;
};

int CurrentPlayerArrayIndex()
{
    return static_cast<int>(g_game->currentPlayer - g_game->players);
}

CVXUnit* ResolveSelectionUnit(unsigned short objectId)
{
    CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(objectId));
    CObject* query = object;
    return query ? static_cast<CVXUnit*>(query->CastTo(g_unitClassName)) : nullptr;
}

int ScaledHealthRatio(const CVXScriptObj& object)
{
    return static_cast<int>(static_cast<unsigned int>(object.health) * kHealthRatioScale) / object.maxhealth;
}

enum SelectionObjectFlags : unsigned int
{
    SelectedObjectFlag = 0x00010000,
    TransferableObjectFlag = 0x00400000,
    HeroObjectFlag = 0x01000000,
    ExcludedFromPlayerSelectionFlag = 0x08000000
};
}

void PlaySelectionSound(CVXMapObj* object)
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

void PlayUnitTalkSound(CVXUnit* unit)
{
    if (!unit)
    {
        return;
    }

    const Point32 position = unit->position;
    CVXMapObj* speaker = unit;
    if (unit->dwFlags & kHeroObjectFlag)
    {
        CVXHero* hero = static_cast<CVXHero*>(unit->CastTo(g_heroClassName));
        auto& members = hero->army.objectIds;
        if (!members.empty() && g_game->randomGenerators[1].NextInt(0, 100) > kArmyTalkThreshold)
        {
            const int index = g_game->randomGenerators[1].NextInt(0, static_cast<int>(members.size()) - 1);
            speaker = static_cast<CVXMapObj*>(ResolveHandle(members[index]));
        }
    }

    const ScriptClassDefinition* definition = speaker->definition;
    if (!definition->talkSound.empty())
    {
        g_soundManager->PlaySound(definition->talkSound.c_str(), kTalkSoundPriority, kTalkSoundCategory,
                                 position.x, position.y, 0, kFullSoundVolume);
    }
}

bool RectangleSelectionVisitor::CollectObject(CVXMapObj* object)
{
    CObject* base = object;
    if (!base)
    {
        return true;
    }

    CVXScriptObj* script = static_cast<CVXScriptObj*>(base->CastTo(g_scriptObjClassName));
    if (!script || (script->dwFlags & kObjectExcludedFromSelection))
    {
        return true;
    }

    EntityResource* definition = script->GetDefinitionData();
    if (!definition || !(script->dwFlags & kUnitObject) ||
        static_cast<CVXUnit*>(script)->GetUnitFlags(kUnitExcludedFromRectangle))
    {
        return true;
    }

    Point32 positionBuffer;
    Point32 position = *script->GetInterpolatedPosition(&positionBuffer);
    int height = g_world->SampleHeight(&position);
    int baseline = ProjectSelectionY(position.y) - height;
    int doubledTop = static_cast<int>(static_cast<unsigned int>(definition->imageBounds.top) * 2u);
    int firstSample = baseline + doubledTop / 5;
    int secondSample = baseline + doubledTop / 7;
    const Rect32& bounds = selection->bounds;
    if (bounds.left <= position.x && position.x <= bounds.right &&
        ((bounds.top <= firstSample && firstSample <= bounds.bottom) ||
         (bounds.top <= secondSample && secondSample <= bounds.bottom)))
    {
        unsigned short objectId = script->Handle;
        selection->selection->AddObject(&objectId);
    }
    return true;
}

unsigned int IsSelectableObject(CVXMapObj* object)
{
    if (object && (object->dwFlags & kUnitObjectFlag))
    {
        const unsigned int flags = static_cast<CVXUnit*>(object)->GetUnitFlags(kUnselectableUnitFlag);
        if (flags)
        {
            return flags & ~kLowByteMask;
        }
    }

    CObject* runtimeObject = object;
    CVXScriptObj* scriptObject = runtimeObject
        ? static_cast<CVXScriptObj*>(runtimeObject->CastTo(g_scriptObjClassName))
        : nullptr;
    if (IsNullOrDead(scriptObject))
    {
        return false;
    }

    if (object && (object->dwFlags & (kUnitObjectFlag | kBuildingObjectFlag)))
    {
        return true;
    }

    runtimeObject = object;
    if (runtimeObject && runtimeObject->CastTo(g_cvxItemHolderClassName))
    {
        return true;
    }
    return false;
}

bool CanTargetVisibleObjectAtExploredPoint(CVXMapObj* object, const Point32* position)
{
    if (!object || !object->visibleObject ||
        object->visibleObject->secondaryHiddenState || object->visibleObject->hidden)
    {
        return false;
    }

    if (!g_game->fog->explorationFogEnabled)
    {
        return true;
    }

    Point32 mapPosition;
    UnprojectTerrainPoint(&mapPosition, position->x, position->y);
    World* world = g_world;
    mapPosition.x = stl::max(mapPosition.x, world->bounds.left);
    mapPosition.x = stl::min(mapPosition.x, world->bounds.right);
    mapPosition.y = stl::max(mapPosition.y, world->bounds.top);
    mapPosition.y = stl::min(mapPosition.y, world->bounds.bottom);

    const unsigned int playerIndex = stl::distance(g_game->players, g_game->currentPlayer);
    if (!world->explorationMap->IsPointExplored(&mapPosition, playerIndex))
    {
        return false;
    }
    return true;
}

void RectangleSelectionCollector::CollectSelectableObjectsInRectangle(int left, int top, int right, int bottom)
{
    if (left > right || top > bottom)
        return;

    bounds = Rect32(left, top, right, bottom);
    left -= kSelectionQueryMargin;
    top -= kSelectionQueryMargin;
    right += kSelectionQueryMargin;
    bottom += kSelectionQueryMargin;
    if (left < g_mapView->projectedMapBounds.left)
        left = g_mapView->projectedMapBounds.left;
    if (top < g_mapView->projectedMapBounds.top)
        top = g_mapView->projectedMapBounds.top;
    if (right > g_mapView->projectedMapBounds.right)
        right = g_mapView->projectedMapBounds.right;
    if (bottom > g_mapView->projectedMapBounds.bottom)
        bottom = g_mapView->projectedMapBounds.bottom;

    RectangleSelectionVisitor visitor;
    visitor.masks.Initialize(g_game->currentPlayer->playerIndex, ~0u);
    visitor.selection = this;
    Rect32 expanded(left, top, right, bottom);
    Rect32 transformed;
    RectangleArea area(*g_mapView->GetSpatialQueryBounds(&transformed, &expanded));
    World* world = g_world;
    Rect32 scan;
    area.CopyViewBounds(&scan);
    scan.Intersect(&world->bounds);

    int firstColumn = scan.left / kSpatialCellSize;
    unsigned int lastRow = static_cast<unsigned int>(scan.bottom / kSpatialCellSize);
    int columnCount = scan.right / kSpatialCellSize - firstColumn + 1;
    unsigned int firstRow = static_cast<unsigned int>(scan.top / kSpatialCellSize);
    unsigned int mask = visitor.masks.spatialMask;
    for (unsigned int row = firstRow; row <= lastRow; ++row)
    {
        int cellTop = static_cast<int>(row * kSpatialCellSize);
        Rect32 cellBounds(firstColumn * kSpatialCellSize, cellTop,
                          (firstColumn + 1) * kSpatialCellSize, cellTop + kSpatialCellSize);
        for (int column = firstColumn; column < firstColumn + columnCount; ++column)
        {
            SpatialObjectCell& cell = world->cells[row * kSpatialGridColumns + column];
            if (cell.objectFlags & mask)
            {
                int overlap = area.ClassifyRectangleOverlap(&cellBounds);
                if (overlap == kPartialRectangleOverlap || overlap == kContainedRectangleOverlap)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (overlap == kPartialRectangleOverlap && !object->position.IsInside(&area.bounds))
                            continue;
                        if ((object->dwFlags & mask) && visitor.masks.MatchesPlayerMask(object) &&
                            !visitor.CollectObject(object))
                        {
                            return;
                        }
                    }
                }
            }
            cellBounds.Offset(kSpatialCellSize, 0);
        }
    }
}

bool CompareObjectHandlesDescending(const CVXMapObj* first, const CVXMapObj* second)
{
    return second->Handle < first->Handle;
}

int IsLivingLocalPlayerUnit(CVXMapObj* object)
{
    if (!object || !(object->dwFlags & kLivingUnitFlag))
        return 0;

    CVXScriptObj* unit = static_cast<CVXScriptObj*>(object);
    if (unit->health <= 0)
        return 0;

    return unit->player->playerIndex == CurrentPlayerArrayIndex();
}

bool HasMatchingCommandForSelection(ObjectSelection* selection, int query, int context)
{
    for (void* objectClass : selection->selection.objectClasses)
    {
        unsigned short objectId;
        unsigned short* entry = selection->FindObjectByClass(&objectId, objectClass);
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*entry));
        if (!object)
            continue;

        AvailableCommandResult storage;
        AvailableCommandResult* match = static_cast<AvailableCommandResult*>(
            g_commandCatalog->FindAvailableCommand(&storage, object, nullptr, query, &context));
        if (match->matched)
            return true;
    }
    return false;
}

bool CompareResolvedRatiosAscending(const unsigned short* leftId, const unsigned short* rightId)
{
    CVXScriptObj* left = static_cast<CVXScriptObj*>(ResolveHandle(*leftId));
    CVXScriptObj* right = static_cast<CVXScriptObj*>(ResolveHandle(*rightId));
    int rightRatio = ScaledHealthRatio(*right);
    int leftRatio = ScaledHealthRatio(*left);
    return leftRatio < rightRatio;
}

unsigned int EncodeResolvedRatioDescendingComparison(const unsigned short* leftId, const unsigned short* rightId)
{
    CVXScriptObj* left = static_cast<CVXScriptObj*>(ResolveHandle(*leftId));
    CVXScriptObj* right = static_cast<CVXScriptObj*>(ResolveHandle(*rightId));
    int rightRatio = ScaledHealthRatio(*right);
    int leftRatio = ScaledHealthRatio(*left);
    return (static_cast<unsigned int>(leftRatio) & kRetainedRatioBytes)
        | static_cast<unsigned int>(leftRatio > rightRatio);
}

bool CompareUnitLevelsAscending(const unsigned short* leftId, const unsigned short* rightId)
{
    CVXUnit* left = ResolveSelectionUnit(*leftId);
    CVXUnit* right = ResolveSelectionUnit(*rightId);
    int rightLevel = static_cast<int>(right->GetLevel());
    int leftLevel = static_cast<int>(left->GetLevel());
    return leftLevel < rightLevel;
}

bool CompareUnitLevelsDescending(const unsigned short* leftId, const unsigned short* rightId)
{
    CVXUnit* left = ResolveSelectionUnit(*leftId);
    CVXUnit* right = ResolveSelectionUnit(*rightId);
    int rightLevel = static_cast<int>(right->GetLevel());
    int leftLevel = static_cast<int>(left->GetLevel());
    return leftLevel > rightLevel;
}

void SubmitControllerStateEventUnlessSuppressed()
{
    if (g_suppressNextControllerStateEvent)
    {
        g_suppressNextControllerStateEvent = 0;
        return;
    }

    UserInput* controller = g_userInput;
    if (controller->gameMenu)
    {
        EnqueueControllerEvent(controller, kCurrentTickNotification, 0);
    }
    else
    {
        EnqueueControllerEvent(controller, kNextTickNotification, 1);
    }
}

void NotifySelectedObjectItemRemoved(CVXScriptObj* object, CVXItem* item)
{
    if (!object)
    {
        return;
    }

    unsigned short objectId = object->Handle;
    if (!g_userInput->IsObjectSelected(&objectId))
    {
        return;
    }

    CVXInterfaceWnd* commandBar = g_userInput->commandBar;
    commandBar->SubmitTimedEvent(commandBar, kItemRemovedNotification,
        reinterpret_cast<unsigned int>(object), reinterpret_cast<unsigned int>(item), 0);
}

void NotifySelectedObjectItemAdded(CVXScriptObj* object, CVXItem* item)
{
    if (!object)
    {
        return;
    }

    unsigned short objectId = object->Handle;
    if (!g_userInput->IsObjectSelected(&objectId))
    {
        return;
    }

    CVXInterfaceWnd* commandBar = g_userInput->commandBar;
    commandBar->SubmitTimedEvent(commandBar, kItemAddedNotification,
        reinterpret_cast<unsigned int>(object), reinterpret_cast<unsigned int>(item), 0);
}

void SelectParty()
{
    g_userInput->ClearSelection(1u);
    for (auto member = g_game->party.objectIds.begin(); member != g_game->party.objectIds.end(); ++member)
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*member));
        if (object)
        {
            g_userInput->AddToSelection(object, 1);
        }
    }
}
