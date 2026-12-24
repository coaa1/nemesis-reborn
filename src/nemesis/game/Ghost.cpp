#include "game/Ghost.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "engine/Scriptable.h"
#include "engine/ThreadManager.h"
#include "game/GlobalSpells.h"
#include "game/PlayerStatistics.h"
#include "game/ScriptAI.h"
#include "game/ScriptFeedback.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "game/ScriptQueries.h"
#include "game/Unit.h"
#include "resource/PersistStream.h"
#include "world/MapObject.h"
#include "world/ObjectFeedback.h"
#include "world/RandomMapGenerator.h"
#include "world/World.h"

#include "stl/algorithm.h"

namespace
{
constexpr unsigned int kDeathMagicThread = 33;
constexpr unsigned int kFoodSupplyThread = 31;
constexpr unsigned int kDamageMagicResetThread = 371;
constexpr unsigned int kEnemySearchThread = 63;
constexpr unsigned int kAnimationThread = 27;
constexpr unsigned int kInvalidThread = 0x12345678;
constexpr unsigned int kDeathMagicInterval = 1000;
constexpr unsigned int kDeathMagicExcluded = 0x08000000;
constexpr unsigned int kHiddenUntilDeathMagic = 0x00200000;
constexpr unsigned int kDeathMagicTarget = 0x00400000;
constexpr unsigned int kSuppressDeathMagicFeedback = 0x01000000;
constexpr unsigned short kNoDamageMagic = 0xffff;
constexpr int kSpatialCellSize = 256;
constexpr int kSpatialColumns = 128;
constexpr int kCircleIntersects = 1;
constexpr int kCircleContains = 2;
constexpr int kPercentScale = 100;

CVXGhost* CreateConfiguredGhost(ScriptClassDefinition* definition)
{
    return new CVXGhost(definition, []
    {
        struct ConfigurationValues
        {
            int minHealthPercent;
            int damage;
        };
        ConfigurationValues values;
        g_gameplayConfiguration->ReadInteger("GamePlay", "GhostMinHealthPercent", &values.minHealthPercent);
        g_ghostMinHealthPercent = values.minHealthPercent;
        g_gameplayConfiguration->ReadInteger("GamePlay", "GhostDamage", &values.damage);
        g_ghostDamage = values.damage;
    });
}

bool VisitDeathMagicCell(SpatialObjectCell& cell, Circle& circle, const Rect32& bounds,
                         unsigned int searchMask, GhostDeathMagicVisitor& visitor)
{
    if (!(cell.objectFlags & searchMask))
    {
        return true;
    }
    const int relation = circle.ClassifyRectangle(&bounds);
    if (relation != kCircleIntersects && relation != kCircleContains)
    {
        return true;
    }
    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
    {
        if (relation == kCircleIntersects && circle.ClassifyPoint(&object->position) != kCircleContains)
        {
            continue;
        }
        if ((object->dwFlags & searchMask) && !visitor.VisitUnit(static_cast<CVXUnit*>(object)))
        {
            return false;
        }
    }
    return true;
}

void VisitDeathMagicTargets(World& world, Circle& circle, GhostDeathMagicVisitor& visitor)
{
    Rect32 bounds;
    circle.GetBoundingRectangle(&bounds);
    bounds.Intersect(&world.bounds);

    const int firstColumn = bounds.left / kSpatialCellSize;
    const int lastColumn = bounds.right / kSpatialCellSize;
    const unsigned int lastRow = bounds.bottom / kSpatialCellSize;
    const unsigned int searchMask = visitor.searchMask;
    for (unsigned int row = bounds.top / kSpatialCellSize; row <= lastRow; ++row)
    {
        Rect32 cellBounds(firstColumn * kSpatialCellSize, row * kSpatialCellSize,
                          (firstColumn + 1) * kSpatialCellSize, (row + 1) * kSpatialCellSize);
        const unsigned int firstCellIndex = row * kSpatialColumns + firstColumn;
        const unsigned int endCellIndex = row * kSpatialColumns + lastColumn + 1;
        for (unsigned int cellIndex = firstCellIndex;
             &world.cells[cellIndex] < &world.cells[endCellIndex]; ++cellIndex)
        {
            SpatialObjectCell& cell = world.cells[cellIndex];
            if (!VisitDeathMagicCell(cell, circle, cellBounds, searchMask, visitor))
            {
                return;
            }
            cellBounds.Offset(kSpatialCellSize, 0);
        }
    }
}
}

void* CreateGhost()
{
    return new CVXGhost();
}

void CVXGhost::DispatchThread(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    switch (thread->id)
    {
    case kDeathMagicThread:
        ApplyDeathMagic(thread);
        return;
    case kInvalidThread:
        if (GetLogger()->reportInvalidThread)
        {
            LogFormatted(GetLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetLogger(), "Invalid thread ID: %d", thread->id);
        }
        return;
    case kFoodSupplyThread:
        FindFoodSupply(thread);
        return;
    case kDamageMagicResetThread:
        ClearDamageMagic(thread);
        return;
    case kEnemySearchThread:
        SearchForEnemyUnit(thread);
        return;
    case kAnimationThread:
        ProcessAnimationThread(thread);
        return;
    default:
        CVXScriptable::DispatchThread(context);
    }
}

const char* CVXGhost::GetClassName()
{
    return g_cvxGhostClassName;
}

void* CVXGhost::CastTo(const char* className)
{
    if (className == g_cvxGhostClassName)
    {
        return this;
    }
    return CVXUnit::CastTo(className);
}

CVXGhost::CVXGhost(ScriptClassDefinition* source) : CVXUnit(source)
{
    int configuredValue;
    g_gameplayConfiguration->ReadInteger("GamePlay", "GhostMinHealthPercent", &configuredValue);
    g_ghostMinHealthPercent = configuredValue;
    g_gameplayConfiguration->ReadInteger("GamePlay", "GhostDamage", &configuredValue);
    g_ghostDamage = configuredValue;
}

CVXGhost::~CVXGhost()
{
    ClearDamageMagicReferences(Handle);
}

void CVXGhost::Initialize()
{
    CVXUnit::Initialize();
    SetFeedingEnabled(0);
    if (!g_editorMode)
    {
        ScheduleThread(kDeathMagicThread, kDeathMagicInterval);
    }
}

CVXMapObj* CVXGhost::Clone(CVXMapObj** result)
{
    *result = CreateConfiguredGhost(definition);
    (*result)->Initialize();
    return CopyTo(*result);
}

CVXMapObj* CVXGhost::CopyTo(CVXMapObj* target)
{
    CVXUnit::CopyTo(target);
    return target;
}

void CVXGhost::ApplyDeathMagic(ThreadRecord* thread)
{
    if ((dwFlags & kDeathMagicExcluded) || IsDead())
    {
        return;
    }
    GhostDeathMagicVisitor visitor = {static_cast<unsigned int>(player->enemyMask), this, 0};
    Circle circle;
    circle.center.x = position.x;
    circle.center.y = position.y;
    circle.radius = range;
    circle.radiusSquared = static_cast<unsigned int>(range) * static_cast<unsigned int>(range);
    VisitDeathMagicTargets(*g_world, circle, visitor);
    if (visitor.affectedCount && (dwFlags & kHiddenUntilDeathMagic))
    {
        SetVisible(1);
    }
    RescheduleThread(thread, kDeathMagicInterval);
}

bool GhostDeathMagicVisitor::VisitUnit(CVXUnit* target)
{
    if (!target || !(target->dwFlags & kDeathMagicTarget) || !target->definition->deathMagicEnabled)
    {
        return true;
    }
    if (target->damage_magic != kNoDamageMagic && target->damage_magic != caster->Handle)
    {
        return true;
    }

    target->ScheduleDamageMagicReset();
    target->damage_magic = caster->Handle;
    const int minimumHealth = static_cast<int>(
        static_cast<unsigned int>(target->maxhealth) * static_cast<unsigned int>(g_ghostMinHealthPercent)) / kPercentScale;
    const int availableHealth = static_cast<unsigned int>(target->health) -
                                static_cast<unsigned int>(minimumHealth);
    const int damage = stl::min(g_ghostDamage, availableHealth);
    if (damage <= 0)
    {
        return true;
    }

    if (!target->GetUnitFlags(kSuppressDeathMagicFeedback))
    {
        CVXMapObj* effect;
        g_objectClassRegistry->CreateObjectByName("Death_Magic", &effect);
        if (effect)
        {
            CVXFeedback* feedback = static_cast<CVXFeedback*>(effect->CastTo(kFeedbackRuntimeClassName));
            if (feedback)
            {
                feedback->FollowObject(target);
            }
        }
    }
    target->ApplyDamage(damage);
    PlayerGameStatistics* casterStatistics =
        g_game->gameStatistics.GetActivePlayerStatistics(caster->player->playerIndex);
    casterStatistics->damageInflicted += damage;
    PlayerGameStatistics* targetStatistics =
        g_game->gameStatistics.GetActivePlayerStatistics(target->player->playerIndex);
    targetStatistics->damageTaken += damage;
    ++affectedCount;
    return true;
}

void CVXGhost::Persist(CVXPersistStream* stream)
{
    CVXUnit::Persist(stream);
    int configuredValue;
    if (!g_ghostMinHealthPercent)
    {
        g_gameplayConfiguration->ReadInteger("GamePlay", "GhostMinHealthPercent", &configuredValue);
        g_ghostMinHealthPercent = configuredValue;
    }
    if (!g_ghostDamage)
    {
        g_gameplayConfiguration->ReadInteger("GamePlay", "GhostDamage", &configuredValue);
        g_ghostDamage = configuredValue;
    }
}
