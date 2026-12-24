#include "game/ScriptGates.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "game/Gate.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjects.h"
#include "game/ScriptSettlements.h"
#include "resource/HandleObject.h"
#include "world/MapObject.h"
#include "world/World.h"

namespace
{
const int kOpenGrillePosition = 70;
const int kBlockedBuildingState = 3;
const unsigned int kGateScriptType = 43;
const unsigned int kRelatedGateScriptType = 22;
const unsigned int kObjectScriptType = 20;
const unsigned int kBoolScriptType = 7;
const unsigned int kIntScriptType = 1;
const unsigned int kVoidScriptType = 0;

template<class Callback>
unsigned int ScriptCallbackId(Callback callback)
{
    return reinterpret_cast<unsigned int>(callback);
}

const int kSpatialCellExtent = 256;
const unsigned int kSpatialColumns = 128;
const unsigned int kGatePresenceMask = 0x400000;

enum CircleCoverage
{
    CirclePartialCoverage = 1,
    CircleFullCoverage = 2
};
}

int Script_Obj_AsGate(ScriptStack& stack)
{
    CHandleObject* object = stack.PopObject<CHandleObject>();
    CObject* runtimeObject = object ? static_cast<CObject*>(object) : 0;
    CVXGate* gate = runtimeObject ? static_cast<CVXGate*>(runtimeObject->CastTo(kGateRuntimeClassName)) : 0;
    if (gate)
        stack.PushHandle(gate->Handle);
    else
        stack.PushNullObject();
    return 0;
}

int Script_Gate_IsOpened(ScriptStack& stack)
{
    CVXGate* gate = stack.PopObject<CVXGate>();
    if (!gate)
    {
        ReportScriptError("The function 'Gate::IsOpened' called for an uninitialized or invalid object.");
        stack.Push<bool>(true);
        return 0;
    }
    stack.Push<bool>(gate->state == 1 && gate->grilley == kOpenGrillePosition);
    return 0;
}

int Script_Gate_IsClosed(ScriptStack& stack)
{
    CVXGate* gate = stack.PopObject<CVXGate>();
    if (!gate)
    {
        ReportScriptError("The function 'Gate::IsClosed' called for an uninitialized or invalid object.");
        stack.Push<bool>(false);
        return 0;
    }
    stack.Push<bool>(gate->state == 0 && gate->grilley == 0);
    return 0;
}

int Script_Gate_AreEnemiesAround(ScriptStack& stack)
{
    CVXGate* gate = stack.PopObject<CVXGate>();
    if (!gate)
    {
        ReportScriptError("The function 'Gate::AreEnemiesAround' called for an uninitialized or invalid object.");
        stack.Push<bool>(false);
        return 0;
    }
    stack.Push<bool>(gate->enemiesaround != 0);
    return 0;
}

int Script_Gate_AreFriendsAround(ScriptStack& stack)
{
    CVXGate* gate = stack.PopObject<CVXGate>();
    if (!gate)
    {
        ReportScriptError("The function 'Gate::AreFriendsAround' called for an uninitialized or invalid object.");
        stack.Push<bool>(false);
        return 0;
    }
    stack.Push<bool>(gate->friendsaround != 0);
    return 0;
}

int Script_Gate_LookAround(ScriptStack& stack)
{
    const int radius = stack.Pop<int>();
    CVXGate* gate = stack.PopObject<CVXGate>();
    if (!gate)
    {
        ReportScriptError("The function 'Gate::LookAround' called for an uninitialized or invalid object.");
        return 0;
    }

    const int radiusSquared = radius * radius;
    gate->friendsaround = 0;
    gate->enemiesaround = 0;

    GateLookAroundVisitor visitor;
    visitor.gate = gate;
    visitor.objectMask = kGatePresenceMask;

    Circle circle;
    circle.center.x = gate->position.x;
    circle.center.y = gate->position.y;
    circle.radius = radius;
    circle.radiusSquared = radiusSquared;

    World* world = g_world;
    Rect32 search(circle.center.x - radius, circle.center.y - radius,
                  circle.center.x + radius, circle.center.y + radius);
    search.Intersect(&world->bounds);

    const int firstColumn = search.left / kSpatialCellExtent;
    const int lastColumn = search.right / kSpatialCellExtent;
    const unsigned int firstRow = search.top / kSpatialCellExtent;
    const unsigned int lastRow = search.bottom / kSpatialCellExtent;

    for (unsigned int row = firstRow; row <= lastRow; ++row)
    {
        SpatialObjectCell* cell = &world->cells[row * kSpatialColumns + firstColumn];
        SpatialObjectCell* end = &cell[lastColumn - firstColumn + 1];
        Rect32 cellBounds(firstColumn * kSpatialCellExtent, row * kSpatialCellExtent,
                          (firstColumn + 1) * kSpatialCellExtent, row * kSpatialCellExtent + kSpatialCellExtent);
        for (; cell < end; ++cell)
        {
            if (cell->objectFlags & visitor.objectMask)
            {
                const int coverage = circle.ClassifyRectangle(&cellBounds);
                if (coverage == CirclePartialCoverage)
                {
                    for (CVXMapObj* object = cell->firstObject; object; object = object->nextInCell)
                    {
                        if (circle.ClassifyPoint(&object->position) == CircleFullCoverage &&
                            (object->dwFlags & visitor.objectMask) && !visitor.VisitObject(object))
                        {
                            return 0;
                        }
                    }
                }
                else if (coverage == CircleFullCoverage)
                {
                    for (CVXMapObj* object = cell->firstObject; object; object = object->nextInCell)
                    {
                        if ((object->dwFlags & visitor.objectMask) && !visitor.VisitObject(object))
                        {
                            return 0;
                        }
                    }
                }
            }
            cellBounds.Offset(kSpatialCellExtent, 0);
        }
    }
    return 0;
}

int Script_Gate_OpenNow(ScriptStack& stack)
{
    stack.Pop<bool>();
    CVXGate* gate = stack.PopObject<CVXGate>();
    if (!gate)
    {
        ReportScriptError("The function 'Gate::OpenNow' called for an uninitialized or invalid object.");
        return 0;
    }
    int state = gate->state;
    if ((state != 1 || gate->grilley != kOpenGrillePosition) &&
        gate->buildingState != kBlockedBuildingState && state != 1)
    {
        gate->state = 1;
        gate->bmovestarted = 0;
    }
    return 0;
}

int Script_Gate_CloseNow(ScriptStack& stack)
{
    stack.Pop<bool>();
    CVXGate* gate = stack.PopObject<CVXGate>();
    if (!gate)
    {
        ReportScriptError("The function 'Gate::CloseNow' called for an uninitialized or invalid object.");
        return 0;
    }
    int state = gate->state;
    if ((state != 0 || gate->grilley != 0) &&
        gate->buildingState != kBlockedBuildingState && state != 0)
    {
        gate->state = 0;
        gate->bmovestarted = 0;
    }
    return 0;
}

int RegisterGateScriptBindings(ScriptBindingRegistry* registry)
{
    registry->RegisterType("Gate", kGateScriptType, sizeof(ScriptObjectReference),
        ScriptCallbackId(&ScriptVM_PushNullObjectReference), ScriptCallbackId(&ScriptVM_PushObjectReference),
        ScriptCallbackId(&ScriptVM_PopObjectReference), ScriptCallbackId(&TestScriptObjectReference), 0);
    registry->SetTypeRelatedTypeIndex(kGateScriptType, kRelatedGateScriptType);
    RegisterScriptFunction(registry, ScriptCallbackId(&Script_Obj_AsGate),
        "Obj::AsGate", kGateScriptType, 1, kObjectScriptType);
    RegisterScriptFunction(registry, ScriptCallbackId(&Script_Gate_IsOpened),
        "Gate::IsOpened", kBoolScriptType, 1, kGateScriptType);
    RegisterScriptFunction(registry, ScriptCallbackId(&Script_Gate_IsClosed),
        "Gate::IsClosed", kBoolScriptType, 1, kGateScriptType);
    RegisterScriptFunction(registry, ScriptCallbackId(&Script_Gate_AreEnemiesAround),
        "Gate::AreEnemiesAround", kBoolScriptType, 1, kGateScriptType);
    RegisterScriptFunction(registry, ScriptCallbackId(&Script_Gate_AreFriendsAround),
        "Gate::AreFriendsAround", kBoolScriptType, 1, kGateScriptType);
    RegisterScriptFunction(registry, ScriptCallbackId(&Script_Gate_LookAround),
        "Gate::LookAround", kVoidScriptType, 2, kGateScriptType, kIntScriptType);
    RegisterLatentScriptFunction(registry, ScriptCallbackId(&Script_Gate_OpenNow),
        "Gate::OpenNow", 0, kVoidScriptType, 1, kGateScriptType);
    RegisterLatentScriptFunction(registry, ScriptCallbackId(&Script_Gate_CloseNow),
        "Gate::CloseNow", 0, kVoidScriptType, 1, kGateScriptType);
    return 0;
}
