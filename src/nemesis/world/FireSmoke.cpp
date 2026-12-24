#include "world/FireSmoke.h"

#include "base/Logger.h"
#include "engine/ThreadManager.h"
#include "game/Building.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptQueries.h"
#include "resource/PersistStream.h"
#include "ui/BasicGame.h"
#include "world/MapObject.h"
#include "world/Visible.h"

#include "stl/algorithm.h"
#include "stl/string.h"

namespace
{
enum
{
    kEffectUpdateBudget = 5,
    kMaximumEffectAmount = 95,
    kInactiveBuildingMaximumAmount = 60,
    kActiveBuildingMinimumSmoke = 40,
    kHiddenSmokeThreshold = 7,
    kFireSmokeUpdateThread = 59
};

void AccumulateEffectCoordinate(unsigned int coordinate)
{
    g_fireSmokePointConstructionAccumulator =
        (g_fireSmokePointConstructionAccumulator << 1 |
         g_fireSmokePointConstructionAccumulator >> 31) ^ coordinate;
}

const unsigned int kFireSmokePointUpdateThread = 59;
const unsigned int kFireSmokeUpdateDelay = 200;
const int kStrongSmokeAmount = 45;
const int kMediumEffectAmount = 25;
const int kLargeEffectAmount = 65;
}

void* CreateFireSmoke()
{
    return new CVXFireSmoke;
}

void* CreateFireSmokePoint()
{
    return new CVXFireSmokePoint;
}

void CVXFireSmokePoint::DispatchThread(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    if (thread->id == kFireSmokeUpdateThread)
    {
        UpdateFireAndSmoke(thread);
        return;
    }
    if (GetLogger()->reportInvalidThread)
    {
        LogFormatted(GetLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetLogger(), "Invalid thread ID: %d", thread->id);
    }
}

const char* CVXFireSmoke::GetClassName()
{
    return g_cvxFireSmokeClassName;
}

void* CVXFireSmoke::CastTo(const char* className)
{
    if (className == g_cvxFireSmokeClassName)
        return this;
    return CVXMapObj::CastTo(className);
}

CVXFireSmoke::CVXFireSmoke(void* effectDefinition, int x, int y, CVXFireSmokePoint* effectOwner)
    : CVXMapObj(effectDefinition, 0, 1, 0),
      amount(1), visualPoint{x, y}, owner(effectOwner), updates(kEffectUpdateBudget)
{
    AccumulateEffectCoordinate(visualPoint.x);
    AccumulateEffectCoordinate(visualPoint.y);
    AccumulateEffectCoordinate(visualPoint.x);
}

CVXFireSmoke::~CVXFireSmoke()
{
    if (!owner)
        return;
    if (owner->fire == this)
        owner->fire = 0;
    else if (owner->smoke == this)
        owner->smoke = 0;
}

void CVXFireSmoke::AdjustAmount(int adjustment)
{
    if (updates == 0)
        return;
    --updates;
    int adjustedAmount = static_cast<int>(static_cast<unsigned int>(amount) +
                                          static_cast<unsigned int>(adjustment));
    amount = stl::max(0, stl::min(adjustedAmount, int(kMaximumEffectAmount)));
    if (owner->building->buildingState == 0)
    {
        amount = stl::min(amount, int(kInactiveBuildingMaximumAmount));
        return;
    }
    int minimumAmount = owner->fire == this ? 0 : kActiveBuildingMinimumSmoke;
    amount = stl::max(amount, minimumAmount);
}

void CVXFireSmoke::OnAnimationFinished()
{
    updates = kEffectUpdateBudget;
    CVXFireSmokePoint::UpdateEffectAnimation(this);
}

void CVXFireSmoke::Initialize()
{
    CVXMapObj::Initialize();
    SetPosition(&visualPoint, 1, 1);
    OnAnimationFinished();
}

void CVXFireSmoke::UpdateVisibleObject()
{
    CVXMapObj::UpdateVisibleObject();
    if (visibleObject && owner->smoke == this)
        static_cast<CVXVisible*>(visibleObject)->SetHiddenState(amount < kHiddenSmokeThreshold);
}

void CVXFireSmoke::Persist(CVXPersistStream* stream)
{
    PersistTagScope scope(stream, "firesmoke");
    CVXMapObj::Persist(stream);
    stream->SerializeLong(&amount, "amount");
    stream->SerializeIntPair(&visualPoint.x, "visual_point");
    stream->SerializeLong(&updates, "updates");
    owner = static_cast<CVXFireSmokePoint*>(stream->SerializeObject(owner, "owner", 0));
}

CVXFireSmokePoint::CVXFireSmokePoint(
    int x, int y, ScriptClassDefinition* fireDefinition, ScriptClassDefinition* smokeDefinition,
    CVXBuilding* sourceBuilding)
    : CVXThreadable(g_game->threadManagers[0], false, true),
      building(sourceBuilding),
      firePoint(x, y),
      fire(nullptr),
      smoke(nullptr),
      fireClass(fireDefinition),
      smokeClass(smokeDefinition)
{
}

const char* CVXFireSmokePoint::GetClassName()
{
    return kFireSmokePointClassName;
}

void* CVXFireSmokePoint::CastTo(const char* className)
{
    if (className == kFireSmokePointClassName)
        return this;
    return CVXThreadable::CastTo(className);
}

void CVXFireSmokePoint::Persist(CVXPersistStream* stream)
{
    PersistTagScope scope(stream, "firesmokepoint");
    CVXThreadable::Persist(stream);
    stream->SerializeIntPair(&firePoint.x, "firepoint");
    fire = static_cast<CVXFireSmoke*>(stream->SerializeObject(fire, "fire", 0));
    smoke = static_cast<CVXFireSmoke*>(stream->SerializeObject(smoke, "smoke", 0));
    building = static_cast<CVXBuilding*>(stream->SerializeObject(building, "building", 0));

    if (!stream->loading)
    {
        stl::string fireName = fireClass->className;
        stl::string smokeName = smokeClass->className;
        stream->SerializeString(&fireName, "fireclass");
        stream->SerializeString(&smokeName, "smokeclass");
        return;
    }

    stl::string fireName;
    stl::string smokeName;
    stream->SerializeString(&fireName, "fireclass");
    stream->SerializeString(&smokeName, "smokeclass");
    const auto fireEntry = g_objectClassRegistry->classes.find(stl::string(fireName.c_str()));
    fireClass = fireEntry == g_objectClassRegistry->classes.end() ? nullptr : fireEntry->second;
    const auto smokeEntry = g_objectClassRegistry->classes.find(stl::string(smokeName.c_str()));
    smokeClass = smokeEntry == g_objectClassRegistry->classes.end() ? nullptr : smokeEntry->second;
}

CVXFireSmokePoint::~CVXFireSmokePoint()
{
    if (fire)
    {
        delete fire;
        fire = nullptr;
    }
    if (smoke)
    {
        delete smoke;
        smoke = nullptr;
    }

    auto& points = building->relatedObjectIds;
    const auto entry = stl::find(points.begin(), points.end(), this);
    *entry = points.back();
    points.pop_back();
}

void __stdcall CVXFireSmokePoint::UpdateEffectAnimation(CVXFireSmoke* effect)
{
    (void)static_cast<volatile CVXFireSmokePoint*>(effect->owner)->fire;
    if (effect->amount <= 0)
    {
        CVXFireSmoke* volatile expiredEffect = effect;
        delete expiredEffect;
        return;
    }

    const int animation = effect->amount < kMediumEffectAmount ? 0 :
        effect->amount >= kLargeEffectAmount ? 2 : 1;
    EntityResource* definition = effect->GetDefinitionData();
    const int duration = definition->animations[animation]->totalDuration;
    const int adjustment = g_game->randomGenerators[0].NextInt(-20, 50);
    const int scaledDuration = static_cast<int>(
        (static_cast<unsigned int>(adjustment) + 100u) * static_cast<unsigned int>(duration)) / 100;
    effect->StartAnimation(animation, effect->position, g_invalidPosition, 0, scaledDuration);
}

void CVXFireSmokePoint::AdjustFireAmount(int adjustment)
{
    if (!fire)
    {
        fire = new CVXFireSmoke(fireClass, firePoint.x, firePoint.y, this);
        CVXFireSmoke* volatile createdFire = fire;
        createdFire->Initialize();
    }
    fire->AdjustAmount(adjustment);
    if (smoke)
    {
        (void)static_cast<volatile CVXFireSmokePoint*>(smoke->owner)->fire;
        if (smoke->amount > kStrongSmokeAmount)
            smoke->AdjustAmount(static_cast<int>(0u - static_cast<unsigned int>(adjustment)));
    }
}

void CVXFireSmokePoint::Initialize()
{
    InitializeThreads();
    ScheduleThread(kFireSmokePointUpdateThread, 0);
}

void CVXFireSmokePoint::UpdateFireAndSmoke(ThreadRecord* thread)
{
    CVXFireSmoke* activeFire = fire;
    bool burning = false;
    if (activeFire)
    {
        (void)static_cast<volatile CVXFireSmokePoint*>(activeFire->owner)->fire;
        burning = activeFire->amount > 0;
    }
    if (burning)
    {
        activeFire->AdjustAmount(-1);
        if (!smoke)
        {
            smoke = new CVXFireSmoke(smokeClass, firePoint.x, firePoint.y, this);
            CVXFireSmoke* volatile createdSmoke = smoke;
            createdSmoke->Initialize();
        }
        smoke->AdjustAmount(1);
    }
    else if (smoke)
    {
        smoke->AdjustAmount(-1);
    }

    if (!fire && !smoke)
    {
        delete this;
        return;
    }
    RescheduleThread(thread, kFireSmokeUpdateDelay);
}
