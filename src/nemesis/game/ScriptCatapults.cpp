#include "game/ScriptCatapults.h"

#include "base/Geometry.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "game/Building.h"
#include "game/Catapult.h"
#include "game/Item.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "game/ScriptQueries.h"
#include "game/Settlement.h"
#include "resource/HandleObject.h"
#include "ui/ScriptInterface.h"
#include "ui/UserInput.h"
#include "world/EntityResource.h"
#include "world/MapObject.h"
#include "world/RandomMapGenerator.h"
#include "world/Visible.h"
#include "world/World.h"

#include "stl/string.h"

namespace
{
enum
{
    ScriptContinue = 0,
    ScriptWait = 3,
    CatapultAttackAction = 2,
    CatapultRotateAction = 7,
    IdleAnimation = 1,
    AttackPointKind = 4,
    MaximumAttackPoints = 64,
    SpatialCellSize = 256,
    SpatialRowWidth = 128,
    TargetSearchMargin = 512,
    CircleIntersects = 1,
    CircleContains = 2
};

const unsigned int UnbuiltObjectFlag = 0x02000000;

void FindCatapultTargets(World& world, Circle& circle, CatapultTargetSearch& search)
{
    Rect32 bounds;
    circle.GetBoundingRectangle(&bounds);
    bounds.Intersect(&world.bounds);

    const unsigned int mask = search.objectMask.spatialMask;
    const int left = bounds.left / SpatialCellSize;
    const int width = bounds.right / SpatialCellSize - left + 1;
    const unsigned int bottom = bounds.bottom / SpatialCellSize;
    for (unsigned int row = bounds.top / SpatialCellSize; row <= bottom; ++row)
    {
        Rect32 cellBounds(left * SpatialCellSize, row * SpatialCellSize,
                          (left + 1) * SpatialCellSize, (row + 1) * SpatialCellSize);
        for (int column = 0; column < width; ++column)
        {
            SpatialObjectCell& cell = world.cells[row * SpatialRowWidth + left + column];
            if (cell.objectFlags & mask)
            {
                const int relation = circle.ClassifyRectangle(&cellBounds);
                if (relation == CircleIntersects || relation == CircleContains)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (relation == CircleIntersects &&
                            circle.ClassifyPoint(&object->position) != CircleContains)
                        {
                            continue;
                        }
                        if ((object->dwFlags & mask) && search.objectMask.MatchesPlayerMask(object) &&
                            !search.ConsiderTarget(object))
                        {
                            return;
                        }
                    }
                }
            }
            cellBounds.Offset(SpatialCellSize, 0);
        }
    }
}

const unsigned int TargetPositionOverride = 0x400000;
const int CatapultAttackPointKind = 4;
const int MaximumEntityPoints = 64;
constexpr unsigned short kNoObject = 0xffff;
constexpr unsigned int kEscapeThreatMask = 1u << 23;
constexpr int kSpatialCellSize = 256;
constexpr int kSpatialRowWidth = 128;
constexpr int kDirectionScale = 1000;
constexpr int kFireIntervalScale = 600000;
constexpr int kFirstFiringAnimation = 4;
constexpr int kAfterLastFiringAnimation = 8;

enum ScriptValueType
{
    ScriptVoid = 0,
    ScriptInt = 1,
    ScriptPoint = 6,
    ScriptBool = 7,
    ScriptObject = 0x14,
    ScriptCatapult = 0x26
};

unsigned int ScriptCallbackAddress(int (*callback)(ScriptStack&))
{
    return reinterpret_cast<unsigned int>(callback);
}

void SetCatapultTowerTargets(CVXCatapult* catapult, unsigned short targetId)
{
    if (!catapult->HasTowers)
        return;

    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(catapult->settlementId));
    if (!settlement)
        return;

    for (unsigned short objectId : settlement->areaObjectIds)
    {
        CVXBuilding* tower = static_cast<CVXBuilding*>(ResolveHandle(objectId));
        if (tower && reinterpret_cast<ScriptClassDefinition*>(tower->definition)->IsDerivedFromName("CatapultTower"))
            tower->uiTarget = targetId;
    }
}

void FindCatapultEscapeThreat(World* world, Circle& circle, CatapultEscapeSearch& search)
{
    Rect32 bounds;
    circle.GetBoundingRectangle(&bounds);
    bounds.Intersect(&world->bounds);

    const int firstColumn = bounds.left / kSpatialCellSize;
    const int columnCount = bounds.right / kSpatialCellSize - firstColumn + 1;
    const unsigned int lastRow = bounds.bottom / kSpatialCellSize;
    for (unsigned int row = bounds.top / kSpatialCellSize; row <= lastRow; ++row)
    {
        const int cellLeft = static_cast<unsigned int>(firstColumn) * kSpatialCellSize;
        const int cellTop = row * kSpatialCellSize;
        Rect32 cellBounds(cellLeft, cellTop,
                          static_cast<unsigned int>(cellLeft) + kSpatialCellSize,
                          static_cast<unsigned int>(cellTop) + kSpatialCellSize);
        for (int column = 0; column < columnCount; ++column)
        {
            SpatialObjectCell& cell = world->cells[row * kSpatialRowWidth + firstColumn + column];
            if (cell.objectFlags & search.objectMask)
            {
                const int relation = circle.ClassifyRectangle(&cellBounds);
                if (relation == 1 || relation == 2)
                {
                    for (CVXMapObj* candidate = cell.firstObject; candidate; candidate = candidate->nextInCell)
                    {
                        if (relation == 1 && circle.ClassifyPoint(&candidate->position) != 2)
                            continue;
                        if ((candidate->dwFlags & search.objectMask) && !search.ConsiderThreat(candidate))
                            return;
                    }
                }
            }
            cellBounds.Offset(kSpatialCellSize, 0);
        }
    }
}
}

int Script_Catapult_RotateTo(ScriptStack& stack)
{
    stack.Pop<bool>();
    const int targetY = stack.Pop<int>();
    const int targetX = stack.Pop<int>();
    CVXCatapult* catapult = stack.PopObject<CVXCatapult>();
    if (!catapult)
    {
        ReportScriptError("The function 'Catapult::RotateTo' called for an uninitialized or invalid object.");
        return ScriptContinue;
    }
    if ((targetX == catapult->position.x && targetY == catapult->position.y) || catapult->HasTowers)
        return ScriptContinue;

    catapult->rotationTarget.x = targetX;
    catapult->rotationTarget.y = targetY;
    catapult->RotateFirstRun = 1;
    catapult->SetAction(CatapultRotateAction);
    return targetX == catapult->rotationTarget.x && targetY == catapult->rotationTarget.y
        ? ScriptWait : ScriptContinue;
}

int Script_Catapult_Attack(ScriptStack& stack)
{
    stack.Pop<bool>();
    const int targetY = stack.Pop<int>();
    const int targetX = stack.Pop<int>();
    CVXCatapult* catapult = stack.PopObject<CVXCatapult>();
    if (!catapult)
    {
        ReportScriptError("The function 'Catapult::Attack' called for an uninitialized or invalid object.");
        return ScriptContinue;
    }
    if ((targetX == catapult->position.x && targetY == catapult->position.y) || catapult->HasTowers)
        return ScriptContinue;

    catapult->Attack = targetX;
    catapult->attackTargetY = targetY;
    catapult->AttackFirstRun = 1;
    catapult->SetAction(CatapultAttackAction);
    return ScriptWait;
}

int Script_PlaceCatapult(ScriptStack& stack)
{
    const int catapultTypeCount = 4;
    const int type = stack.Pop<int>();
    const unsigned int playerIndex = stack.Pop<unsigned int>();
    const unsigned int y = stack.Pop<unsigned int>();
    const unsigned int x = stack.Pop<unsigned int>();

    ScriptClassDefinition* definition = nullptr;
    if (type >= 0 && type < catapultTypeCount)
    {
        const stl::string className(g_catapultTypeNames[type]);
        const auto entry = g_objectClassRegistry->classes.find(className);
        if (entry != g_objectClassRegistry->classes.end())
            definition = entry->second;
    }

    CVXCatapult* catapult = PlaceCatapult(x, y, playerIndex - 1, definition);
    if (catapult)
        stack.PushHandle(catapult->Handle);
    else
        stack.PushNullObject();
    return 0;
}

int Script_Catapult_IsBuilt(ScriptStack& stack)
{
    CVXCatapult* catapult = stack.PopObject<CVXCatapult>();
    if (!catapult)
    {
        ReportScriptError("The function 'Catapult::IsBuilt' called for an uninitialized or invalid object.");
        stack.Push(false);
        return ScriptContinue;
    }
    stack.Push(catapult->built != 0);
    return ScriptContinue;
}

int Script_Catapult_SetBuilt(ScriptStack& stack)
{
    CVXCatapult* catapult = stack.PopObject<CVXCatapult>();
    if (!catapult)
    {
        ReportScriptError("The function 'Catapult::SetBuilt' called for an uninitialized or invalid object.");
        return ScriptContinue;
    }

    CVXVisibleEntity* visible = static_cast<CVXVisibleEntity*>(catapult->visibleObject);
    catapult->built = 1;
    if (visible)
        visible->animationActive = 1;
    catapult->dwFlags &= ~UnbuiltObjectFlag;
    if (catapult->spatialCell)
        RecalculateSpatialCellFlags(catapult->spatialCell);
    catapult->buildAnimationFrame = -1;
    catapult->StopAnimation();
    catapult->SetAnimationState(IdleAnimation, 0);
    catapult->SetDirection(1, 0);
    g_userInput->RebuildAvailableActions();
    return ScriptContinue;
}

int Script_Catapult_SetBuildFrame(ScriptStack& stack)
{
    const int requestedFrame = stack.Pop<int>();
    CVXCatapult* catapult = stack.PopObject<CVXCatapult>();
    if (!catapult)
    {
        ReportScriptError("The function 'Catapult::SetBuildFrame' called for an uninitialized or invalid object.");
        return ScriptContinue;
    }

    const int buildLength = catapult->maxhealth;
    EntityResource* resource = catapult->GetDefinitionData();
    const int frame = (resource->animations[catapult->Anim]->maxFrameIndex - 2) *
        (buildLength - requestedFrame - 1) / (buildLength - 1) + 1;
    catapult->buildAnimationFrame = frame;
    if (catapult->visibleObject)
        static_cast<CVXVisibleEntity*>(catapult->visibleObject)->SetAnimationFrame(frame);
    return ScriptContinue;
}

int Script_GetCatapultAttackPoint(ScriptStack& stack)
{
    const Point32 target = stack.Pop<Point32>();
    int radius;
    g_gameplayConfiguration->ReadInteger("GamePlay", "CatapultVariationRadius", &radius);

    int offsetX = radius;
    int offsetY = radius;
    while (IntegerSquareRoot(static_cast<unsigned int>(offsetX) * static_cast<unsigned int>(offsetX)
                           + static_cast<unsigned int>(offsetY) * static_cast<unsigned int>(offsetY))
           > static_cast<unsigned int>(radius))
    {
        const int minimum = static_cast<int>(0u - static_cast<unsigned int>(radius));
        offsetX = g_game->randomGenerators[0].NextInt(minimum, radius);
        offsetY = g_game->randomGenerators[0].NextInt(minimum, radius);
    }

    Point32 point(static_cast<int>(static_cast<unsigned int>(target.x) + static_cast<unsigned int>(offsetX)),
                  static_cast<int>(static_cast<unsigned int>(target.y) + static_cast<unsigned int>(offsetY)));
    if (point.x < g_world->bounds.left)
        point.x = g_world->bounds.left;
    if (point.x > g_world->bounds.right)
        point.x = g_world->bounds.right;
    if (point.y < g_world->bounds.top)
        point.y = g_world->bounds.top;
    if (point.y > g_world->bounds.bottom)
        point.y = g_world->bounds.bottom;

    stack.Push(point);
    return 0;
}

int Script_Catapult_BestTarget(ScriptStack& stack)
{
    CVXCatapult* catapult = stack.PopObject<CVXCatapult>();
    if (!catapult)
    {
        ReportScriptError("The function 'Catapult::BestTarget' called for an uninitialized or invalid object.");
        stack.PushNullObject();
        return ScriptContinue;
    }

    CatapultTargetSearch search;
    search.objectMask.Initialize(catapult->player->playerIndex, catapult->player->enemyMask);
    search.bestTarget = nullptr;
    search.fallbackTarget = nullptr;
    World* world = g_world;
    search.catapult = catapult;

    Circle circle;
    circle.center.x = catapult->position.x;
    circle.center.y = catapult->position.y;
    circle.radius = catapult->sight + TargetSearchMargin;
    circle.radiusSquared = static_cast<unsigned int>(circle.radius) * static_cast<unsigned int>(circle.radius);
    FindCatapultTargets(*world, circle, search);

    CVXMapObj* target = search.bestTarget;
    if (!target)
    {
        target = search.fallbackTarget;
        if (!target || !catapult->HasTowers)
            target = nullptr;
    }
    if (target)
        stack.PushHandle(target->Handle);
    else
        stack.PushNullObject();
    return ScriptContinue;
}

int Script_Catapult_GetPointOnTarget(ScriptStack& stack)
{
    CVXScriptObj* target = stack.PopObject<CVXScriptObj>();
    CVXCatapult* catapult = stack.PopObject<CVXCatapult>();
    if (!catapult || !target)
    {
        ReportScriptError(!catapult
            ? "The function 'Catapult::GetPointOnTarget' called for an uninitialized or invalid object."
            : "Parameter #1 in function 'Catapult::GetPointOnTarget' is uninitialized or invalid object.");
        stack.Push(Point32(0, 0));
        return 0;
    }

    if (target->dwFlags & TargetPositionOverride)
    {
        Point32 position;
        stack.Push(*target->GetTargetPosition(&position));
        return 0;
    }

    EntityResource* resource = static_cast<EntityResource*>(static_cast<void*>(target->GetDefinitionData()));
    Point32 points[MaximumEntityPoints + 1];
    const int count = resource->GetPointsByKind(CatapultAttackPointKind, points, MaximumEntityPoints);
    for (int index = 0; index < count; ++index)
    {
        const Point32 point(points[index].x + target->position.x, points[index].y + target->position.y);
        const int distance = catapult->GetDistanceToPoint(point.x, point.y);
        if (catapult->minrange <= distance && distance <= catapult->range)
        {
            stack.Push(point);
            return 0;
        }
    }

    stack.Push(points[0]);
    return 0;
}

int Script_Catapult_InRange(ScriptStack& stack)
{
    const Point32 point = stack.Pop<Point32>();
    CVXCatapult* catapult = stack.PopObject<CVXCatapult>();
    if (!catapult)
    {
        ReportScriptError("The function 'Catapult::InRange' called for an uninitialized or invalid object.");
        stack.Push(false);
        return ScriptContinue;
    }
    stack.Push(catapult->IsPointInAttackRange(point.x, point.y) != 0);
    return ScriptContinue;
}

int Script_Catapult_AttackWait(ScriptStack& stack)
{
    CVXCatapult* catapult = stack.PopObject<CVXCatapult>();
    if (!catapult)
    {
        ReportScriptError("The function 'Catapult::AttackWait' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }

    CVXHolder* holder = static_cast<CVXHolder*>(catapult->ResolveContainingObject());
    const int crewCount = static_cast<int>(holder->containedUnits.objectIds.size());
    int wait = 0;
    if (crewCount != 0)
    {
        const int fireRate = (crewCount - 1) * g_catapultAddFireRate + g_catapultBaseFireRate;
        const int interval = kFireIntervalScale / fireRate;
        EntityResource* definition = catapult->GetDefinitionData();
        wait = interval - definition->animations[kFirstFiringAnimation]->totalDuration;
        if (wait < 0)
        {
            wait = 0;
        }
        else if (catapult->Anim >= kFirstFiringAnimation && catapult->Anim < kAfterLastFiringAnimation)
        {
            unsigned int animationTimes[4];
            catapult->GetAnimationTimes(animationTimes);
            const unsigned int now = catapult->threadManager->currentTime;
            if (now >= animationTimes[2])
                wait = static_cast<int>(animationTimes[3] - now + static_cast<unsigned int>(wait));
        }
    }
    stack.Push(wait);
    return 0;
}

int Script_Catapult_CalcEscapeDirection(ScriptStack& stack)
{
    CVXCatapult* catapult = stack.PopObject<CVXCatapult>();
    if (!catapult)
    {
        ReportScriptError("The function 'Catapult::CalcEscapeDirection' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }

    CatapultEscapeSearch search;
    search.objectMask = kEscapeThreatMask;
    search.catapult = catapult;
    Point32 position;
    Point32* referencePosition = catapult->GetPosition(&position);
    World* world = g_world;
    search.referencePosition = *referencePosition;
    search.closestThreat = nullptr;

    Circle circle;
    circle.center.x = catapult->position.x;
    circle.center.y = catapult->position.y;
    circle.radius = catapult->sight;
    circle.radiusSquared = static_cast<unsigned int>(circle.radius) * static_cast<unsigned int>(circle.radius);
    FindCatapultEscapeThreat(world, circle, search);

    Point32 direction;
    if (search.closestThreat)
    {
        direction.x = static_cast<unsigned int>(catapult->position.x) -
                      static_cast<unsigned int>(search.closestThreat->position.x);
        direction.y = static_cast<unsigned int>(catapult->position.y) -
                      static_cast<unsigned int>(search.closestThreat->position.y);
        const int length = static_cast<int>(IntegerSquareRoot(
            static_cast<unsigned int>(direction.x) * static_cast<unsigned int>(direction.x) +
            static_cast<unsigned int>(direction.y) * static_cast<unsigned int>(direction.y)));
        if (length > 0)
        {
            direction.x = static_cast<int>(static_cast<unsigned int>(direction.x) * kDirectionScale) / length;
            direction.y = static_cast<int>(static_cast<unsigned int>(direction.y) * kDirectionScale) / length;
            stack.Push(direction);
            return 0;
        }
    }
    GenerateRandomEscapeDirection(&direction);
    stack.Push(direction);
    return 0;
}

int Script_Catapult_GetCurrentTarget(ScriptStack& stack)
{
    CVXCatapult* catapult = stack.PopObject<CVXCatapult>();
    if (!catapult)
    {
        ReportScriptError("The function 'Catapult::GetCurrentTarget' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }
    stack.PushHandle(catapult->currentTargetId);
    return 0;
}

int Script_Catapult_SetTarget(ScriptStack& stack)
{
    CVXMapObj* target = stack.PopObject<CVXMapObj>();
    CVXCatapult* catapult = stack.PopObject<CVXCatapult>();
    if (!catapult)
    {
        ReportScriptError("The function 'Catapult::SetTarget' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }
    catapult->currentTargetId = target ? target->Handle : kNoObject;
    SetCatapultTowerTargets(catapult, catapult->currentTargetId);
    return 0;
}

int Script_Catapult_ClearTarget(ScriptStack& stack)
{
    CVXCatapult* catapult = stack.PopObject<CVXCatapult>();
    if (!catapult)
    {
        ReportScriptError("The function 'Catapult::SetTarget' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }
    const bool hasTowers = catapult->HasTowers != 0;
    catapult->currentTargetId = kNoObject;
    if (hasTowers)
        SetCatapultTowerTargets(catapult, kNoObject);
    return 0;
}

int Script_Catapult_ClearTowerTarget(ScriptStack& stack)
{
    CVXCatapult* catapult = stack.PopObject<CVXCatapult>();
    if (!catapult)
    {
        ReportScriptError("The function 'Catapult::ClearTowerTarget' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }
    SetCatapultTowerTargets(catapult, kNoObject);
    return 0;
}

int RegisterCatapultScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_PlaceCatapult), "PlaceCatapult", ScriptCatapult, 4,
                           ScriptInt, ScriptInt, ScriptInt, ScriptInt);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Catapult_IsBuilt), "Catapult::IsBuilt", ScriptBool, 1, ScriptCatapult);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Catapult_SetBuilt), "Catapult::SetBuilt", ScriptVoid, 1, ScriptCatapult);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Catapult_SetBuildFrame), "Catapult::SetBuildFrame", ScriptVoid, 2,
                           ScriptCatapult, ScriptInt);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_GetCatapultAttackPoint), "GetCatapultAttackPoint", ScriptPoint, 1,
                           ScriptPoint);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(Script_Catapult_RotateTo), "Catapult::RotateTo", 0, ScriptVoid, 2,
                                 ScriptCatapult, ScriptPoint);
    RegisterLatentScriptFunction(registry, ScriptCallbackAddress(Script_Catapult_Attack), "Catapult::Attack", 0, ScriptVoid, 2,
                                 ScriptCatapult, ScriptPoint);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Catapult_BestTarget), "Catapult::BestTarget", ScriptObject, 1, ScriptCatapult);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Catapult_GetPointOnTarget), "Catapult::GetPointOnTarget", ScriptPoint, 2,
                           ScriptCatapult, ScriptObject);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Catapult_InRange), "Catapult::InRange", ScriptBool, 2,
                           ScriptCatapult, ScriptPoint);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Catapult_AttackWait), "Catapult::AttackWait", ScriptInt, 1, ScriptCatapult);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Catapult_CalcEscapeDirection), "Catapult::CalcEscapeDirection", ScriptPoint, 1,
                           ScriptCatapult);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Catapult_GetCurrentTarget), "Catapult::GetCurrentTarget", ScriptObject, 1,
                           ScriptCatapult);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Catapult_SetTarget), "Catapult::SetTarget", ScriptVoid, 2,
                           ScriptCatapult, ScriptObject);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Catapult_ClearTarget), "Catapult::ClearTarget", ScriptVoid, 1, ScriptCatapult);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_Catapult_ClearTowerTarget), "Catapult::ClearTowerTarget", ScriptVoid, 1,
                           ScriptCatapult);
    return 0;
}
