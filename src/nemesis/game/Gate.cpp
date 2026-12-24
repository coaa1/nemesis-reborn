#include "game/Gate.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "engine/Scriptable.h"
#include "engine/ThreadManager.h"
#include "game/Building.h"
#include "game/Command.h"
#include "game/ScriptClass.h"
#include "game/ScriptObjectLists.h"
#include "game/ScriptSettlements.h"
#include "game/Settlement.h"
#include "game/Unit.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "world/EntityResource.h"
#include "world/MapObject.h"
#include "world/Path.h"
#include "world/SpatialCoverage.h"
#include "world/Visible.h"
#include "world/World.h"

#include "stl/vector.h"

namespace
{
enum
{
    kGrilleThread = 0x34,
    kAnimationThread = 0x1b,
    kRestoreHealthThread = 0x3a,
    kEnemySearchThread = 0x3f,
    kInvalidThreadId = 0x12345678,
    kGateClosed = 0,
    kGateOpen = 1,
    kBrokenBuildingState = 3,
    kGrilleOpenHeight = 70,
    kPassageThreshold = 20,
    kGrilleTravelTime = 2000,
    kGrilleUpdateDelay = 70,
    kGrilleIdleDelay = 67,
    kGrilleLayer = 2,
    kPassageStartPoint = 0,
    kPassageEndPoint = 1
};

Point32 GetGatePassagePoint(Point32 worldPosition, ScriptClassDefinition* definition, int pointIndex)
{
    ScriptClassDefinition* scriptClass = static_cast<ScriptClassDefinition*>(static_cast<void*>(definition));
    const EntityResource* resource = scriptClass->GetEntityResource();
    const Point32 passagePoint = resource->points[pointIndex].position;
    return
    {
        static_cast<int>(static_cast<unsigned int>(passagePoint.x) + static_cast<unsigned int>(worldPosition.x)),
        static_cast<int>(static_cast<unsigned int>(passagePoint.y) + static_cast<unsigned int>(worldPosition.y))
    };
}

void BeginGrilleMovement(CVXGate& gate, unsigned int currentTime, bool opening)
{
    gate.bmovestarted = 1;
    gate.vtmovestart = currentTime;
    gate.cmovedist = opening
        ? static_cast<int>(kGrilleOpenHeight - static_cast<unsigned int>(gate.grilley))
        : gate.grilley;
    gate.cmovestart = gate.grilley;
    gate.vtmovetime = static_cast<int>(static_cast<unsigned int>(gate.cmovedist) * kGrilleTravelTime)
        / kGrilleOpenHeight;
    gate.bPassAplied = opening ? gate.grilley > kPassageThreshold : gate.grilley < kPassageThreshold;
    gate.PlaySoundIfVisible(opening ? "GateOpen" : "GateClose");
}

const int SpatialCellSize = 16;
const int BrokenBuildingState = 3;
const int PassableGrilleHeight = 20;
const unsigned int GatePathfindingFlag = 0x100;
const unsigned int FriendlyDiplomacyFlag = 1;
const unsigned int IgnoredEnemyPresenceFlag = 0x200000;
const unsigned short InvalidObjectHandle = 0xffff;

// Out of line so that a failed allocation is still checked for after the route has been used.
__declspec(noinline) void DeleteRoute(CVXPathRetry* route)
{
    delete route;
}

unsigned int PersistPassabilityCount(CVXPersistStream* stream, stl::vector<unsigned char>& passability)
{
    unsigned int count;
    XmlTagScope propertiesScope(stream, "properties");
    if (!stream->loading)
    {
        count = passability.size();
    }
    stream->SerializeInt(&count, "count");
    if (stream->loading)
    {
        passability.clear();
    }
    return count;
}

void PersistSavedPassability(CVXPersistStream* stream, stl::vector<unsigned char>& passability)
{
    PersistTagScope savedPassScope(stream, "savedpass");
    const unsigned int count = PersistPassabilityCount(stream, passability);
    for (unsigned int index = 0; index < count; ++index)
    {
        XmlTagScope objectScope(stream, "object");
        if (!stream->loading)
        {
            stream->SerializeUChar(&passability[index], "gate");
        }
        else
        {
            unsigned char loadedPassability;
            DoNothing();
            stream->SerializeUChar(&loadedPassability, "gate");
            passability.push_back(loadedPassability);
        }
    }
}
}

void* CreateGate()
{
    return new CVXGate;
}

void CVXGate::DispatchThread(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    switch (thread->id)
    {
    case kGrilleThread:
        UpdateGrilleMovement(context);
        break;
    case kInvalidThreadId:
        if (GetLogger()->reportInvalidThread)
        {
            LogFormatted(GetLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetLogger(), "Invalid thread ID: %d", thread->id);
        }
        break;
    case kRestoreHealthThread:
        RestoreDefaultHealth(context);
        break;
    case kEnemySearchThread:
        SearchForEnemyUnit(thread);
        break;
    case kAnimationThread:
        ProcessAnimationThread(thread);
        break;
    default:
        CVXScriptable::DispatchThread(context);
        break;
    }
}

const char* CVXGate::GetClassName()
{
    return kGateRuntimeClassName;
}

void* CVXGate::CastTo(const char* className)
{
    if (className == kGateRuntimeClassName)
        return this;
    return CVXBuilding::CastTo(className);
}

CVXGate::CVXGate(ScriptClassDefinition* definition)
    : CVXBuilding(definition), state(kGateClosed), grilley(0), enemiesaround(0), friendsaround(0),
      vtmovestart(0), vtmovetime(0), cmovestart(0), cmovedist(0), bmovestarted(0), bPassAplied(0), bFirstInit(0)
{
}

void CVXGate::Initialize()
{
    CVXBuilding::Initialize();
    if (g_editorMode == 0)
        ScheduleThread(kGrilleThread, 0);
}

void CVXGate::UpdateVisibleObject()
{
    CVXBuilding::UpdateVisibleObject();
    if (visibleObject && g_editorMode == 0)
    {
        const int offsetY = static_cast<int>(0u - static_cast<unsigned int>(grilley));
        static_cast<CVXVisibleEntity*>(visibleObject)->SetLayerOffset(kGrilleLayer, 0, offsetY);
    }
}

CVXMapObj* CVXGate::Clone(CVXMapObj** result)
{
    *result = new CVXGate(definition);
    (*result)->Initialize();
    return CopyTo(*result);
}

int CVXGate::IsOpened()
{
    return state == kGateOpen && grilley == kGrilleOpenHeight;
}

Point32* CVXGate::GetPassageStart(Point32* result)
{
    *result = GetGatePassagePoint(position, definition, kPassageStartPoint);
    return result;
}

Point32* CVXGate::GetPassageEnd(Point32* result)
{
    *result = GetGatePassagePoint(position, definition, kPassageEndPoint);
    return result;
}

void CVXGate::UpdateGrilleMovement(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    const unsigned int currentTime = thread->scheduledTime;
    if (!bFirstInit)
    {
        bFirstInit = 1;
        bPassAplied = 1;
    }

    if (buildingState == kBrokenBuildingState)
    {
        ScheduleThread(kGrilleThread, kGrilleUpdateDelay);
        return;
    }

    if (state != kGateOpen && state != kGateClosed)
    {
        ScheduleThread(kGrilleThread, kGrilleUpdateDelay);
        return;
    }

    const bool opening = state == kGateOpen;
    const int destination = opening ? kGrilleOpenHeight : 0;
    if (grilley == destination)
    {
        bmovestarted = 0;
        if (TestScriptThreadZeroStatus(0) == 0)
            ResumeScript(0);
        ScheduleThread(kGrilleThread, kGrilleIdleDelay);
        return;
    }

    if (!bmovestarted)
        BeginGrilleMovement(*this, currentTime, opening);

    const unsigned int progress = (static_cast<unsigned int>(thread->scheduledTime) - vtmovestart) * static_cast<unsigned int>(cmovedist)
        / vtmovetime;
    if (opening)
    {
        grilley = static_cast<int>(static_cast<unsigned int>(cmovestart) + progress);
        if (grilley > kGrilleOpenHeight)
            grilley = kGrilleOpenHeight;
        if (grilley > kPassageThreshold && !bPassAplied)
            bPassAplied = 1;
    }
    else
    {
        grilley = static_cast<int>(static_cast<unsigned int>(cmovestart) - progress);
        if (grilley < 0)
            grilley = 0;
        if (grilley < kPassageThreshold && !bPassAplied)
            bPassAplied = 1;
    }

    UpdateVisibleObject();
    ScheduleThread(kGrilleThread, kGrilleUpdateDelay);
}

void CVXGate::OnBroken()
{
    state = kGateClosed;
    grilley = 0;
    bPassAplied = 1;
    UpdateVisibleObject();
}

void CVXGate::RefreshAppearance()
{
    UpdateVisibleObject();
}

void CVXGate::SaveAndBlockPassage()
{
    Point32 end = position;
    EntityResource* resource = definition->GetEntityResource();
    end.x += resource->points[1].position.x;
    end.y += resource->points[1].position.y;

    Point32 start = position;
    resource = definition->GetEntityResource();
    start.x += resource->points[0].position.x;
    start.y += resource->points[0].position.y;

    stl::vector<unsigned char>* history = &savedPassability;
    history->clear();
    SaveAndSetSpatialBitsAlongLine(start.x / SpatialCellSize, start.y / SpatialCellSize,
                                  end.x / SpatialCellSize, end.y / SpatialCellSize, &history);
}

void CVXGate::RestoreSavedPassageBits()
{
    Point32 end = position;
    EntityResource* resource = definition->GetEntityResource();
    end.x += resource->points[1].position.x;
    end.y += resource->points[1].position.y;

    Point32 start = position;
    resource = definition->GetEntityResource();
    start.x += resource->points[0].position.x;
    start.y += resource->points[0].position.y;

    SpatialBitWriteCursor reader = { &savedPassability, 0 };
    WriteSpatialBitsAlongLine(start.x / SpatialCellSize, start.y / SpatialCellSize,
                             end.x / SpatialCellSize, end.y / SpatialCellSize, &reader);
    reader.source->clear();
}

int GateLookAroundVisitor::VisitObject(CVXMapObj* object)
{
    CObject* query = object;
    CVXScriptObj* nearby = query ? static_cast<CVXScriptObj*>(query->CastTo(g_scriptObjClassName)) : nullptr;
    if (nearby->IsDead())
        return 1;

    if (nearby->minattack == 0 && nearby->definition->IsDerivedFromName("Animal"))
        return 1;
    if (nearby->definition->IsDerivedFromName("PeasantAmbient"))
        return 1;

    if (gate->player->diplomacyFlags[nearby->player->playerIndex] & FriendlyDiplomacyFlag)
        gate->friendsaround = 1;
    else if (!(nearby->dwFlags & IgnoredEnemyPresenceFlag))
        gate->enemiesaround = 1;

    return 1;
}

int CVXGate::IsPassable()
{
    return buildingState == BrokenBuildingState || grilley > PassableGrilleHeight;
}

int CVXGate::HasEmptyPathToSettlementDestination(CVXUnit* unit)
{
    if (!unit || unit->holderId != InvalidObjectHandle)
        return 0;

    CVXPathRetry* route = new CVXPathRetry(unit);
    route->pathfindingFlags |= GatePathfindingFlag;

    CVXSettlement* settlement = static_cast<CVXSettlement*>(ResolveHandle(settlementId));
    CVXMapObj* destination = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
    route->UpdatePathToPoint(0, destination->position.x, destination->position.y, 0, 0, nullptr, 0);

    bool isEmpty = route->pathIntersections.size() == 0;
    DeleteRoute(route);
    return isEmpty;
}

void CVXGate::Persist(CVXPersistStream* stream)
{
    CVXBuilding::Persist(stream);

    PersistTagScope gateScope(stream, "gate");
    stream->SerializeUnsignedInt(&state, "state");
    stream->SerializeLong(&grilley, "grilley");
    stream->SerializeUnsignedInt(&enemiesaround, "enemiesaround");
    stream->SerializeUnsignedInt(&friendsaround, "friendsaround");
    stream->SerializeInt(&vtmovestart, "vtmovestart");
    stream->SerializeInt(&vtmovetime, "vtmovetime");
    stream->SerializeLong(&cmovestart, "cmovestart");
    stream->SerializeLong(&cmovedist, "cmovedist");
    stream->SerializeUnsignedInt(&bmovestarted, "bmovestarted");
    stream->SerializeUnsignedInt(&bPassAplied, "bPassAplied");
    stream->SerializeUnsignedInt(&bFirstInit, "bFirstInit");
    PersistSavedPassability(stream, savedPassability);
}
