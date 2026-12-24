#include "game/ScriptAreas.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/AdventureArea.h"
#include "game/NamedQuery.h"
#include "game/Query.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptQueries.h"
#include "resource/HandleObject.h"
#include "world/Area.h"
#include "world/MapObject.h"

#include "stl/algorithm.h"
#include "stl/memory.h"
#include "stl/string.h"

namespace
{
const unsigned int kAreaTransitionThread = 50;
const unsigned int kAreaTransitionDelay = 1000;

int RectangleMidpoint(int first, int second)
{
    return static_cast<int>(static_cast<unsigned int>(first) + static_cast<unsigned int>(second)) / 2;
}

CVXArea* FindNamedArea(const char* name)
{
    CVXGroupQuery* query;
    if (g_namedObjectQueryRegistry->ResolveActiveName(&query, stl::string(name)) != 0)
    {
        return nullptr;
    }
    ScriptObjectList* objects = query->GetResults();
    return static_cast<CVXArea*>(ResolveHandle(objects->objectIds[0]));
}

void SetAreaTransition(CVXAdvArea* area, const char* nextMap, const char* targetArea)
{
    stl::string destinationArea(targetArea);
    stl::string destinationMap(nextMap);
    area->NextMap = destinationMap;
    area->TargetArea = destinationArea;
    area->DeleteThread(kAreaTransitionThread);
    if (area->NextMap != kEmptyTextLiteral && area->TargetArea != kEmptyTextLiteral && area->bEnabled)
    {
        area->ScheduleThread(kAreaTransitionThread, kAreaTransitionDelay);
    }
}

const int RandomPointAttempts = 20;
const int MissingAreaCoordinate = 1000;

enum AreaBindingType
{
    AreaBindingVoid = 0,
    AreaBindingInteger = 1,
    AreaBindingPoint = 6,
    AreaBindingRectangle = 8,
    AreaBindingString = 11
};
}

int Script_AdvPlaceAreaRect(ScriptStack& stack)
{
    ScriptString* targetArea = stack.PopString();
    ScriptString* nextMap = stack.PopString();
    Rect32 bounds = stack.Pop<Rect32>();
    ScriptString* name = stack.PopString();

    CVXMapObj* created;
    g_objectClassRegistry->CreateObjectByName("AdvArea", &created);
    if (!created)
    {
        ReportScriptError("UNKNOWN ERROR CREATING AREA");
    }
    if (created)
    {
        CObject* object = created;
        CVXAdvArea* area = object
            ? static_cast<CVXAdvArea*>(object->CastTo(kAdventureAreaClassName)) : nullptr;
        if (area)
        {
            area->SetPlayer(static_cast<int>(stl::distance(g_game->players, g_game->currentPlayer)));
            Point32 center = {RectangleMidpoint(bounds.left, bounds.right),
                              RectangleMidpoint(bounds.top, bounds.bottom)};
            area->SetPosition(&center, 1, 1);
            {
                RectangleArea rectangle(&bounds);
                area->rectangle.CopyBoundsFrom(&rectangle);
            }
            area->isCircular = 0;
            area->SetName(name->text);
            SetAreaTransition(area, nextMap->text, targetArea->text);
        }
    }
    ReleaseScriptString(nextMap);
    ReleaseScriptString(targetArea);
    ReleaseScriptString(name);
    return 0;
}

int Script_AdvPlaceAreaCirc(ScriptStack& stack)
{
    ScriptString* targetArea = stack.PopString();
    ScriptString* nextMap = stack.PopString();
    int radius = stack.Pop<int>();
    Point32 center = stack.Pop<Point32>();
    ScriptString* name = stack.PopString();

    CVXMapObj* created;
    g_objectClassRegistry->CreateObjectByName("AdvArea", &created);
    if (!created)
    {
        ReportScriptError("UNKNOWN ERROR CREATING AREA");
    }
    if (created)
    {
        CObject* object = created;
        CVXAdvArea* area = object
            ? static_cast<CVXAdvArea*>(object->CastTo(kAdventureAreaClassName)) : nullptr;
        if (area)
        {
            area->SetPlayer(static_cast<int>(stl::distance(g_game->players, g_game->currentPlayer)));
            area->SetPosition(&center, 1, 1);
            area->circle.center.x = center.x;
            area->circle.center.y = center.y;
            area->circle.radius = radius;
            area->circle.radiusSquared = static_cast<int>(
                static_cast<unsigned int>(radius) * static_cast<unsigned int>(radius));
            area->isCircular = 1;
            area->SetName(name->text);
            SetAreaTransition(area, nextMap->text, targetArea->text);
        }
    }
    ReleaseScriptString(nextMap);
    ReleaseScriptString(targetArea);
    ReleaseScriptString(name);
    return 0;
}

int Script_AreaDistTo(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    Point32 point = stack.Pop<Point32>();
    CVXArea* area = FindNamedArea(name->text);
    if (!area)
    {
        ReportScriptError("Could not find area named '%s' in function 'AreaCenter'. Check the spelling.", name->text);
        stack.Push<int>(-1);
        stack.Push<int>(-1);
        ReleaseScriptString(name);
        return 0;
    }

    int distance;
    if (area->isCircular)
    {
        unsigned int horizontal = static_cast<unsigned int>(area->circle.center.x) - static_cast<unsigned int>(point.x);
        unsigned int vertical = static_cast<unsigned int>(area->circle.center.y) - static_cast<unsigned int>(point.y);
        distance = static_cast<int>(IntegerSquareRoot(horizontal * horizontal + vertical * vertical) -
                                    static_cast<unsigned int>(area->circle.radius));
    }
    else
    {
        const Rect32 bounds = area->rectangle.bounds;
        int horizontal = point.x < bounds.left
            ? static_cast<int>(static_cast<unsigned int>(bounds.left) - static_cast<unsigned int>(point.x))
            : static_cast<int>(static_cast<unsigned int>(point.x) - static_cast<unsigned int>(bounds.right));
        int vertical = point.y < bounds.top
            ? static_cast<int>(static_cast<unsigned int>(bounds.top) - static_cast<unsigned int>(point.y))
            : static_cast<int>(static_cast<unsigned int>(point.y) - static_cast<unsigned int>(bounds.bottom));
        distance = stl::max(horizontal, vertical);
    }
    stack.Push<int>(stl::max(distance, 0));
    ReleaseScriptString(name);
    return 0;
}

int Script_AreaCenter(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    CVXArea* area = FindNamedArea(name->text);
    Point32 center;
    if (area)
    {
        if (area->isCircular)
        {
            center.x = area->circle.center.x;
            center.y = area->circle.center.y;
        }
        else
        {
            const Rect32& bounds = area->rectangle.bounds;
            center.x = RectangleMidpoint(bounds.left, bounds.right);
            center.y = RectangleMidpoint(bounds.top, bounds.bottom);
        }
    }
    else
    {
        ReportScriptError("Could not find area named '%s' in function 'AreaCenter'. Check the spelling.", name->text);
        center.x = -1;
        center.y = -1;
    }
    stack.Push(center);
    ReleaseScriptString(name);
    return 0;
}

int Script_DisableArea(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    CVXAdvArea* area = static_cast<CVXAdvArea*>(FindNamedArea(name->text));
    if (area)
    {
        if (area->bEnabled)
        {
            area->bEnabled = 0;
            area->DeleteThread(kAreaTransitionThread);
        }
    }
    else
    {
        ReportScriptError("Could not find area named '%s' in function 'DisableArea'. Check the spelling.", name->text);
        stack.PushNullObject();
    }
    ReleaseScriptString(name);
    return 0;
}

int Script_EnableArea(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    CVXAdvArea* area = static_cast<CVXAdvArea*>(FindNamedArea(name->text));
    if (!area)
    {
        ReportScriptError("Could not find area named '%s' in function 'EnableArea'. Check the spelling.", name->text);
        stack.PushNullObject();
    }
    else if (!area->bEnabled)
    {
        area->bEnabled = 1;
        if (area->NextMap != kEmptyTextLiteral && area->TargetArea != kEmptyTextLiteral)
        {
            area->ScheduleThread(kAreaTransitionThread, kAreaTransitionDelay);
        }
    }
    ReleaseScriptString(name);
    return 0;
}

int Script_GetRandomPointInArea(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    CVXArea* area = GetAreaByName(stl::string(name->text));
    if (!area)
    {
        ReportScriptError(
            "Could not find area named '%s' in function 'RandomPointInArea'. Check the spelling.", name->text);
        stack.Push(Point32{MissingAreaCoordinate, MissingAreaCoordinate});
        ReleaseScriptString(name);
        return 0;
    }

    Point32 point;
    stack.Push(*GetRandomPointInArea(&point, area, RandomPointAttempts));
    ReleaseScriptString(name);
    return 0;
}

int RegisterAreaScriptFunctions(ScriptBindingRegistry* registry)
{
    registry->RegisterFunction(Script_AreaCenter, "AreaCenter", AreaBindingPoint, 1, AreaBindingString);
    registry->RegisterFunction(Script_DisableArea, "DisableArea", AreaBindingVoid, 1, AreaBindingString);
    registry->RegisterFunction(Script_EnableArea, "EnableArea", AreaBindingVoid, 1, AreaBindingString);
    registry->RegisterFunction(
        Script_GetRandomPointInArea, "GetRandomPointInArea", AreaBindingPoint, 1, AreaBindingString);
    registry->RegisterFunction(
        Script_AreaDistTo, "AreaDistTo", AreaBindingInteger, 2, AreaBindingPoint, AreaBindingString);
    registry->RegisterFunction(Script_AdvPlaceAreaRect, "_AdvPlaceAreaRect", AreaBindingVoid, 4,
        AreaBindingString, AreaBindingRectangle, AreaBindingString, AreaBindingString);
    registry->RegisterFunction(Script_AdvPlaceAreaCirc, "_AdvPlaceAreaCirc", AreaBindingVoid, 5,
        AreaBindingString, AreaBindingPoint, AreaBindingInteger, AreaBindingString, AreaBindingString);
    return 0;
}
