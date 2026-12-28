#include "game/ScriptQueries.h"

#include "app/GameSession.h"
#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "engine/ScriptBuiltins.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/ClassPlayerAreaQuery.h"
#include "game/Command.h"
#include "game/Hero.h"
#include "game/NamedQuery.h"
#include "game/Query.h"
#include "game/RelationshipQuery.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "game/ScriptObjects.h"
#include "game/Settlement.h"
#include "game/SettlementQuery.h"
#include "game/SightQuery.h"
#include "game/Unit.h"
#include "game/UserCommand.h"
#include "resource/HandleObject.h"
#include "world/Area.h"
#include "world/MapObject.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/list.h"
#include "stl/map.h"
#include "stl/string.h"

namespace
{
enum
{
    QueryCleanupType = 0x20,
    ObjectListCleanupType = 0x17,
    ScriptBooleanType = 7,
    ScriptStringType = 0x0b,
    ScriptObjectType = 0x14,
    ScriptNamedObjectType = 0x22,
    ObjectConversionPriority = 10,
    EasyDifficulty = 0,
    NormalDifficulty = 1,
    HardDifficulty = 2
};

unsigned int ScriptCallbackAddress(int (*callback)(ScriptStack&))
{
    return reinterpret_cast<unsigned int>(callback);
}

Logger* GetQueryLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

enum ScriptCleanupType
{
    GroupObjectListCleanupType = 0x17,
    GroupQueryCleanupType = 0x20
};

const int ScriptPlayerCount = 16;

bool IsScriptClassRegistered(const char* className)
{
    stl::map<stl::string, ScriptClassDefinition*>& classes = g_objectClassRegistry->classes;
    stl::map<stl::string, ScriptClassDefinition*>::iterator entry = classes.find(stl::string(className));
    return entry != classes.end() && entry->second;
}

// Pushes the query with a reference of its own, or a null object when there is none.
void PushQuery(ScriptStack& stack, CVXAQuery* query)
{
    if (query)
    {
        query->AddRef();
        stack.PushHandle(query->Handle);
    }
    else
    {
        stack.PushNullObject();
    }
    stack.PushCleanupRecord(GroupQueryCleanupType);
}

CVXGroupQuery* GetOrCreateGroupQuery(const char* name)
{
    CVXGroupQuery* query;
    if (g_groupQueryNameRegistry->ResolveActiveName(&query, name))
    {
        query = new CVXGroupQuery();
        query->Initialize();
        g_groupQueryNameRegistry->RegisterName(query, name);
    }
    return query;
}

CVXAQuery* FindClassPlayerAreaQuery(const char* className, int playerNumber, const char* areaName)
{
    if (playerNumber < 1 || playerNumber > ScriptPlayerCount)
    {
        ReportScriptError("Function \"ClassPlayerAreaObjs\": Player number should be between 1 and 16");
        return 0;
    }

    if (!IsScriptClassRegistered(className))
    {
        ReportScriptError(
            "Could not find class named '%s' in function 'ClassPlayerAreaObjs'. Check the spelling.", className);
        return 0;
    }

    CVXArea* area = GetAreaByName(areaName);
    if (!area)
    {
        ReportScriptError(
            "Could not find area named '%s' in function 'ClassPlayerAreaObjs'. Check the spelling.", areaName);
        return 0;
    }

    PlayerState* player = g_game->GetPlayerByIndex(playerNumber - 1);
    return GetOrCreateClassPlayerAreaQuery(player, className, area);
}

enum
{
    ObjectListCleanup = 0x17,
    QueryCleanup = 0x20
};

enum SettlementUnitSelection
{
    UnitsInsideSettlement = 0,
    UnitsAroundSettlement = 1
};

const unsigned short InvalidScriptHandle = 0xffff;

void PushScriptReference(ScriptStack& stack, unsigned short handle)
{
    stack.PushHandle(handle);
}

CVXSettlement* FindScriptSettlement(const stl::string& name)
{
    for (unsigned int index = 0; index < g_world->settlements.size(); ++index)
    {
        CVXSettlement* settlement = g_world->settlements[index];
        if (!settlement || settlement->name.size() != name.size())
        {
            continue;
        }

        unsigned int character = 0;
        for (; character < name.size(); ++character)
        {
            if (settlement->name[character] != name[character])
            {
                break;
            }
        }
        if (character == name.size())
        {
            return settlement;
        }
    }
    return nullptr;
}

CVXSettlement* FindScriptSettlement(const char* name)
{
    for (unsigned int index = 0; index < g_world->settlements.size(); ++index)
    {
        CVXSettlement* settlement = g_world->settlements[index];
        if (!settlement)
        {
            continue;
        }

        unsigned int length = 0;
        while (name[length])
        {
            ++length;
        }
        if (settlement->name.size() != length)
        {
            continue;
        }

        unsigned int character = 0;
        for (; character < length; ++character)
        {
            if (settlement->name[character] != name[character])
            {
                break;
            }
        }
        if (character == length)
        {
            return settlement;
        }
    }
    return nullptr;
}

bool HasScriptClassDefinition(const char* name)
{
    auto entry = g_objectClassRegistry->classes.find(stl::string(name));
    return entry != g_objectClassRegistry->classes.end() && entry->second;
}

void PushScriptQuery(ScriptStack& stack, unsigned short handle)
{
    PushScriptReference(stack, handle);
    stack.PushCleanupRecord(QueryCleanup);
}

void PushScriptObjectList(ScriptStack& stack, ScriptObjectList* objects)
{
    ++objects->referenceCount;
    PushScriptReference(stack, InvalidScriptHandle);
    stack.Push(objects);
    stack.PushCleanupRecord(ObjectListCleanup);
}

int QuerySettlementUnits(
    ScriptStack& stack,
    SettlementUnitSelection selection,
    const char* missingSettlementError,
    const char* missingClassError)
{
    ScriptString* classArgument = stack.PopString();
    ScriptString* settlementArgument = stack.PopString();
    stl::string settlementName(settlementArgument->text);
    unsigned short queryHandle = InvalidScriptHandle;

    if (!FindScriptSettlement(settlementName))
    {
        ReportScriptError(missingSettlementError, settlementArgument->text);
    }
    else if (!HasScriptClassDefinition(classArgument->text))
    {
        ReportScriptError(missingClassError, classArgument->text);
    }
    else
    {
        stl::string className(classArgument->text);
        stl::string querySettlementName(settlementArgument->text);
        CVXUnitsInSettlementQuery* query =
            GetOrCreateUnitsInSettlementQuery(querySettlementName, className, selection);
        if (query)
        {
            query->AddRef();
            queryHandle = query->Handle;
        }
    }

    PushScriptQuery(stack, queryHandle);
    ReleaseScriptString(classArgument);
    ReleaseScriptString(settlementArgument);
    return 0;
}

enum
{
    GuardingSettlementUnits = 2,
    FirstScriptPlayerNumber = 1,
    LastScriptPlayerNumber = 16,
    InvalidQueryHandle = 0xffff
};

enum QuerySetOperation
{
    QueryUnion = 0,
    QueryIntersection = 1,
    QuerySubtraction = 2
};

bool HasSettlementNamed(const stl::string& name)
{
    for (unsigned int index = 0; index < g_world->settlements.size(); ++index)
    {
        CVXSettlement* settlement = g_world->settlements[index];
        if (settlement && settlement->name == name)
            return true;
    }
    return false;
}

int ApplyScriptQuerySetOperation(
    ScriptStack& stack, QuerySetOperation operation, const char* invalidFirst, const char* invalidSecond)
{
    stack.PopCleanupRecord();
    CVXAQuery* second = stack.PopObject<CVXAQuery>();
    stack.PopCleanupRecord();
    CVXAQuery* first = stack.PopObject<CVXAQuery>();

    if (!first)
    {
        ReportScriptError(invalidFirst);
        PushQuery(stack, nullptr);
        return 0;
    }
    if (!second)
    {
        ReportScriptError(invalidSecond);
        PushQuery(stack, nullptr);
        return 0;
    }

    CVXSetOpQuery* query = GetOrCreateSetOpQuery(operation, first, second);
    first->Release();
    second->Release();
    PushQuery(stack, query);
    return 0;
}

const unsigned short QueryValueType = 0x20;
const unsigned short ObjectListValueType = 0x17;

struct CleanupRecord
{
    unsigned short distanceToPrevious;
    unsigned short valueType;
};

// Links the topmost value into the interpreter's cleanup list, writing the record in one piece.
void PushWholeCleanupRecord(ScriptStack& stack, unsigned short valueType)
{
    const unsigned char* previous = g_scriptVM->lastCleanupRecord;
    CleanupRecord record;
    record.distanceToPrevious = previous ? static_cast<unsigned short>(stack.top - previous) : 0;
    record.valueType = valueType;
    stack.Push(record);
    g_scriptVM->lastCleanupRecord = stack.top - sizeof(CleanupRecord);
}

void PushRetainedQueryWithWholeRecord(ScriptStack& stack, CVXAQuery* query)
{
    if (query)
    {
        query->AddRef();
        stack.PushHandle(query->Handle);
    }
    else
    {
        stack.PushNullObject();
    }
    PushWholeCleanupRecord(stack, QueryValueType);
}

enum
{
    NullScriptHandle = 0xffff,
    FriendlyObjects = 1,
    EnemyObjects = 2,
    ControllableObjects = 3,
    FirstScriptPlayer = 1,
    LastScriptPlayer = 16
};

bool IsRegisteredObjectClass(const char* className)
{
    const auto& classes = g_objectClassRegistry->classes;
    const auto found = classes.find(stl::string(className));
    return found != classes.end() && found->second != nullptr;
}

constexpr unsigned short kInvalidScriptHandle = 0xffff;
constexpr unsigned int kObjectToQueryConversionFlags = 5;

void RegisterQueryFunction(
    ScriptBindingRegistry* registry, int (*callback)(ScriptStack&), const char* name,
    unsigned int returnType, unsigned int argumentCount, unsigned int first = 0,
    unsigned int second = 0, unsigned int third = 0, unsigned int fourth = 0)
{
    unsigned int nativeCallback = reinterpret_cast<unsigned int>(callback);
    switch (argumentCount)
    {
    case 0:
        RegisterScriptFunction(registry, nativeCallback, name, returnType, 0);
        break;
    case 1:
        RegisterScriptFunction(registry, nativeCallback, name, returnType, 1, first);
        break;
    case 2:
        RegisterScriptFunction(registry, nativeCallback, name, returnType, 2, first, second);
        break;
    case 3:
        RegisterScriptFunction(registry, nativeCallback, name, returnType, 3, first, second, third);
        break;
    case 4:
        RegisterScriptFunction(registry, nativeCallback, name, returnType, 4, first, second, third, fourth);
        break;
    }
}

enum ScriptQueryValueType
{
    ScriptVoid = 0,
    ScriptInteger = 1,
    ScriptPoint = 6,
    ScriptRectangle = 8,
    ScriptText = 11,
    ScriptObject = 20,
    ScriptObjectListValue = 23,
    ScriptUnit = 24,
    ScriptQuery = 32
};

template<class T>
static T* ResolveScriptReference(ScriptStack& stack, const ScriptObjectReference& reference)
{
    stack.Push(reference);
    return stack.PopObject<T>();
}

enum
{
    ObjectSightRange = -1,
    IncludeHiddenObjects = 0,
    VisibleObjectsOnly = 1
};

enum GroupReductionMode
{
    RemoveTwoThirdsOfGroup = 0,
    RemoveOneThirdOfGroup = 1
};

const unsigned int GroupReductionExcludedFlag = 0x01000000;

enum QueryScriptType : unsigned int
{
    QueryScriptVoid = 0,
    QueryScriptInteger = 1,
    QueryScriptPoint = 6,
    QueryScriptBoolean = 7,
    QueryScriptString = 11,
    QueryScriptObject = 20,
    QueryScriptObjectList = 23,
    QueryScriptQuery = 32,
    QueryScriptQueryReference = 288
};

const unsigned int kMessengerFlag = 0x04000000;

enum CommandTargetMode
{
    NoCommandTarget,
    PositionCommandTarget,
    ObjectCommandTarget
};

Point32 GetQueryCommandCenter(ScriptObjectList* results)
{
    unsigned int objectCount = static_cast<unsigned int>(results->objectIds.size());
    Point32 center = {0, 0};
    if (!objectCount)
    {
        return center;
    }
    for (auto objectId = results->objectIds.begin(); objectId != results->objectIds.end(); ++objectId)
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*objectId));
        if (!object)
        {
            --objectCount;
            continue;
        }
        Point32 position;
        Point32 sum;
        Point32* targetPosition = object->GetTargetPosition(&position);
        center = *center.Add(&sum, targetPosition);
    }
    if (objectCount)
    {
        center.x = static_cast<unsigned int>(center.x) / objectCount;
        center.y = static_cast<unsigned int>(center.y) / objectCount;
    }
    return center;
}

const unsigned int kScriptHandleBitCount = 16;
const int kAreaDestinationAttempts = 20;

enum
{
    kObjectCommandSignature = 2,
    kQueryEraseExcludedFlag = 1u << 23,
    kInvalidObjectHandle = 0xffff
};

const int kNearestObjectDistanceLimit = 10000000;

CVXUnit* ResolveQueryUnit(unsigned short objectId)
{
    CObject* object = static_cast<CHandleObject*>(ResolveHandle(objectId));
    if (!object)
    {
        return nullptr;
    }
    return static_cast<CVXUnit*>(object->CastTo(g_unitClassName));
}

constexpr int scriptHolderEntryArgument = 1;

template<class T>
static T* ResolveQueryObject(unsigned short handle, const char* className)
{
    CHandleObject* handleObject = static_cast<CHandleObject*>(ResolveHandle(handle));
    if (!handleObject)
        return nullptr;

    CObject* object = handleObject;
    return object ? static_cast<T*>(object->CastTo(className)) : nullptr;
}
}

int Script_GetNamedObj(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    CVXGroupQuery* query;
    if (g_namedObjectQueryRegistry->ResolveActiveName(&query, stl::string(name->text)))
    {
        CVXNamedObjQuery* namedQuery = new CVXNamedObjQuery;
        query = namedQuery;
        query->Initialize();
        g_namedObjectQueryRegistry->RegisterNamedQuery(namedQuery, stl::string(name->text));
    }

    if (query)
    {
        query->AddRef();
        stack.PushHandle(query->Handle);
    }
    else
    {
        stack.PushNullObject();
    }
    stack.PushCleanupRecord(QueryCleanupType);
    ReleaseScriptString(name);
    return 0;
}

int Script_NamedObj_IsDead(ScriptStack& stack)
{
    stack.PopCleanupRecord();
    CVXNamedObjQuery* query = stack.PopObject<CVXNamedObjQuery>();
    if (!query)
    {
        ReportScriptError("The function 'named::isdead' called for an uninitialized or invalid object.");
        stack.Push<bool>(true);
        return 0;
    }

    query->Refresh();
    stack.Push<bool>(query->GetResults()->objectIds.size() == 0);
    query->Release();
    return 0;
}

int Script_NamedObj_obj(ScriptStack& stack)
{
    stack.PopCleanupRecord();
    CVXNamedObjQuery* query = stack.PopObject<CVXNamedObjQuery>();
    if (!query)
    {
        ReportScriptError("The function 'named::obj' called for an uninitialized or invalid object.");
        stack.PushNullObject();
        return 0;
    }

    query->Refresh();
    if (!query->GetResults()->objectIds.empty())
    {
        stack.PushHandle(query->GetResults()->objectIds[0]);
    }
    else
    {
        ReportScriptError("Named unit %s is dead or not initialized!", query->GetName().c_str());
        stack.PushNullObject();
    }
    query->Release();
    return 0;
}

void RegisterNamedObjScriptFunctions(ScriptBindingRegistry* registry)
{
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_GetNamedObj), "GetNamedObj",
                           ScriptNamedObjectType, 1, ScriptStringType);
    registry->RegisterTypeCallback(ScriptNamedObjectType, ScriptObjectType,
                                   ScriptCallbackAddress(Script_NamedObj_obj),
                                   ObjectConversionPriority);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_NamedObj_IsValid), "NamedObj::IsValid", ScriptBooleanType, 1,
                           ScriptNamedObjectType);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_NamedObj_IsDead), "NamedObj::IsDead", ScriptBooleanType, 1,
                           ScriptNamedObjectType);
    RegisterScriptFunction(registry, ScriptCallbackAddress(Script_NamedObj_obj), "NamedObj::obj",
                           ScriptObjectType, 1, ScriptNamedObjectType);
}

int Script_Group(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    PushQuery(stack, GetOrCreateGroupQuery(name->text));
    ReleaseScriptString(name);
    return 0;
}

int Script_GetGroupSize(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    CVXGroupQuery* query;
    unsigned int size = 0;
    if (!g_groupQueryNameRegistry->ResolveActiveName(&query, stl::string(name->text)))
    {
        size = query->GetResults()->objectIds.size();
    }
    stack.Push(size);
    ReleaseScriptString(name);
    return 0;
}

int Script_SpawnGroup(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    CVXGroupQuery* group = g_groupQueryNameRegistry->FindNamedQuery(name->text);
    if (!group)
    {
        ReportScriptError("Could not find group named '%s' in function 'SpawnGroup'. Check the spelling.", name->text);
        ReleaseScriptString(name);
    }

    ScriptObjectList* spawnedObjects = new ScriptObjectList();
    if (group)
    {
        const ObjectIdStorage* spawned = group->Spawn();
        ObjectIdStorage* destination = spawnedObjects;
        destination->objectIds = spawned->objectIds;
        ReleaseScriptString(name);
    }

    ++spawnedObjects->referenceCount;
    stack.PushNullObject();
    stack.Push(spawnedObjects);
    stack.PushCleanupRecord(GroupObjectListCleanupType);
    return 0;
}

int Script_ModLevel(ScriptStack& stack)
{
    int hardAdjustment = stack.Pop<int>();
    int normalAdjustment = stack.Pop<int>();
    int easyAdjustment = stack.Pop<int>();
    ScriptString* name = stack.PopString();
    CVXNamedObjQuery* query = g_groupQueryNameRegistry->FindNamedQuery(stl::string(name->text));
    if (query)
    {
        switch (g_game->difficulty)
        {
        case EasyDifficulty:
            query->ModifyUnitLevels(easyAdjustment);
            break;
        case NormalDifficulty:
            query->ModifyUnitLevels(normalAdjustment);
            break;
        case HardDifficulty:
            query->ModifyUnitLevels(hardAdjustment);
            break;
        }
    }
    else if (GetQueryLogger()->reportInvalidThread)
    {
        LogFormatted(GetQueryLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetQueryLogger(), "Invalid group name");
    }

    ReleaseScriptString(name);
    return 0;
}

int Script_SpawnNamed(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    CVXNamedObjQuery* query = g_templateNamedObjectQueryRegistry->FindNamedQuery(stl::string(name->text));
    if (!query)
    {
        ReportScriptError(
            "Could not find named object named '%s' in function 'SpawnNamed'. Check the spelling.", name->text);
        ReleaseScriptString(name);
        PushScriptReference(stack, InvalidScriptHandle);
        return 0;
    }

    ScriptObjectList* objects = query->GetResults();
    unsigned short handle = InvalidScriptHandle;
    if (ResolveHandle(objects->objectIds[0]))
    {
        CVXUnit* unit = query->Spawn();
        handle = *AllocateAsyncHandle(&handle, unit);
    }
    else
    {
        ReportScriptError(
            "Could not find named object named '%s' in function 'SpawnNamed'. Check the spelling.", name->text);
    }

    PushScriptReference(stack, handle);
    ReleaseScriptString(name);
    return 0;
}

int Script_SpawnGroupInHolder(ScriptStack& stack)
{
    ScriptString* settlementName = stack.PopString();
    ScriptString* groupName = stack.PopString();
    CVXNamedObjQuery* group = g_groupQueryNameRegistry->FindNamedQuery(stl::string(groupName->text));
    if (!group)
    {
        ReportScriptError(
            "Could not find group named '%s' in function 'SpawnGroupInHolder'. Check the spelling.", groupName->text);
        ReleaseScriptString(groupName);
        ReleaseScriptString(settlementName);
        PushScriptObjectList(stack, new ScriptObjectList());
        return 0;
    }

    CVXSettlement* settlement = FindScriptSettlement(settlementName->text);
    if (!settlement)
    {
        ReportScriptError(
            "Could not find settlement named '%s' in function 'SpawnGroupInHolder'. Check the spelling.",
            settlementName->text);
        ReleaseScriptString(groupName);
        ReleaseScriptString(settlementName);
        PushScriptObjectList(stack, new ScriptObjectList());
        return 0;
    }

    ScriptObjectList* result = new ScriptObjectList();
    ScriptObjectList* spawned = group->SpawnInHolder(settlement->unitHolderId);
    result->objectIds = spawned->objectIds;
    ReleaseScriptString(groupName);
    ReleaseScriptString(settlementName);
    PushScriptObjectList(stack, result);
    return 0;
}

int Script_ClassPlayerAreaObjs(ScriptStack& stack)
{
    ScriptString* areaName = stack.PopString();
    int playerNumber = stack.Pop<int>();
    ScriptString* className = stack.PopString();

    PushQuery(stack, FindClassPlayerAreaQuery(className->text, playerNumber, areaName->text));
    ReleaseScriptString(className);
    ReleaseScriptString(areaName);
    return 0;
}

int Script_UnitsInSettlement(ScriptStack& stack)
{
    return QuerySettlementUnits(
        stack,
        UnitsInsideSettlement,
        "Could not find settlement named '%s' in function 'UnitsInSettlement'. Check the spelling.",
        "Could not find class named '%s' in function 'UnitsInSettlement'. Check the spelling.");
}

int Script_UnitsAroundSettlement(ScriptStack& stack)
{
    return QuerySettlementUnits(
        stack,
        UnitsAroundSettlement,
        "Could not find settlement named '%s' in function 'UnitsAroundSettlement'. Check the spelling.",
        "Could not find class named '%s' in function 'UnitsAroundSettlement'. Check the spelling.");
}

int Script_UnitsGuardingSettlement(ScriptStack& stack)
{
    ScriptString* className = stack.PopString();
    ScriptString* settlementName = stack.PopString();
    stl::string settlementText(settlementName->text);
    CVXUnitsInSettlementQuery* query = nullptr;

    if (!HasSettlementNamed(settlementText))
    {
        ReportScriptError(
            "Could not find settlement named '%s' in function "
            "'UnitsGuardingSettlement'. Check the spelling.",
            settlementName->text);
    }
    else if (!HasScriptClassDefinition(className->text))
    {
        ReportScriptError(
            "Could not find class named '%s' in function "
            "'UnitsGuardingSettlement'. Check the spelling.",
            className->text);
    }
    else
    {
        query = GetOrCreateUnitsInSettlementQuery(
            stl::string(settlementName->text), stl::string(className->text), GuardingSettlementUnits);
    }

    PushQuery(stack, query);
    ReleaseScriptString(className);
    ReleaseScriptString(settlementName);
    return 0;
}

int Script_BuildingsInSettlement(ScriptStack& stack)
{
    ScriptString* className = stack.PopString();
    ScriptString* settlementName = stack.PopString();
    stl::string settlementText(settlementName->text);
    CVXBuildingsInSettlementQuery* query = nullptr;

    if (!HasSettlementNamed(settlementText))
    {
        ReportScriptError(
            "Could not find settlement named '%s' in function "
            "'BuildingsInSettlement'. Check the spelling.",
            settlementName->text);
    }
    else if (!HasScriptClassDefinition(className->text))
    {
        ReportScriptError(
            "Could not find class named '%s' in function "
            "'BuildingsInSettlement'. Check the spelling.",
            className->text);
    }
    else
    {
        query = GetOrCreateBuildingsInSettlementQuery(
            stl::string(settlementName->text), stl::string(className->text));
    }

    PushQuery(stack, query);
    ReleaseScriptString(className);
    ReleaseScriptString(settlementName);
    return 0;
}

int Script_ClassPlayerObjs(ScriptStack& stack)
{
    int playerNumber = stack.Pop<int>();
    ScriptString* className = stack.PopString();
    CVXClassPlayerAreaQuery* query = nullptr;

    if (playerNumber < FirstScriptPlayerNumber || playerNumber > LastScriptPlayerNumber)
    {
        ReportScriptError("Function \"ClassPlayerObjs\": Player number should be between 1 and 16");
    }
    else if (!HasScriptClassDefinition(className->text))
    {
        ReportScriptError(
            "Could not find class named '%s' in function 'ClassPlayerObjs'. Check the spelling.",
            className->text);
    }
    else
    {
        query = GetOrCreateClassPlayerAreaQuery(
            g_game->GetPlayerByIndex(playerNumber - FirstScriptPlayerNumber), stl::string(className->text), nullptr);
    }

    PushQuery(stack, query);
    ReleaseScriptString(className);
    return 0;
}

int Script_Union(ScriptStack& stack)
{
    return ApplyScriptQuerySetOperation(
        stack, QueryUnion,
        "Parameter #1 in function 'Union' is uninitialized or invalid object.",
        "Parameter #2 in function 'Union' is uninitialized or invalid object.");
}

int Script_Intersect(ScriptStack& stack)
{
    return ApplyScriptQuerySetOperation(
        stack, QueryIntersection,
        "Parameter #1 in function 'Intersect' is uninitialized or invalid object.",
        "Parameter #2 in function 'Intersect' is uninitialized or invalid object.");
}

int Script_Substract(ScriptStack& stack)
{
    return ApplyScriptQuerySetOperation(
        stack, QuerySubtraction,
        "Parameter #1 in function 'Substract' is uninitialized or invalid object.",
        "Parameter #2 in function 'Substract' is uninitialized or invalid object.");
}

int Script_PushNullQuery(ScriptStack& stack)
{
    stack.PushNullObject();
    PushWholeCleanupRecord(stack, QueryValueType);
    return 0;
}

int Script_PushQuery(ScriptStack& stack, const ScriptObjectReference* reference)
{
    char* base = static_cast<char*>(ResolveHandle(reference->handle));
    PushRetainedQueryWithWholeRecord(stack, base ? reinterpret_cast<CVXAQuery*>(base + reference->offset) : 0);
    return 0;
}

int Script_PopQuery(ScriptStack& stack)
{
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (query)
    {
        query->Release();
    }
    return 0;
}

int Script_AssignQuery(ScriptStack& stack)
{
    stack.PopCleanupRecord();
    CVXAQuery* source = stack.PopObject<CVXAQuery>();
    ScriptObjectReference destinationReference = stack.Pop<ScriptObjectReference>();
    ScriptObjectReference* destination =
        ResolveScriptReference<ScriptObjectReference>(stack, destinationReference);
    CVXAQuery* previous = ResolveScriptReference<CVXAQuery>(stack, *destination);
    // Restore the borrowed stack slot before releasing the previous query.
    stack.Push(destinationReference);
    stack.Pop<ScriptObjectReference>();

    if (previous)
    {
        previous->Release();
    }
    destination->handle = source ? source->Handle : kInvalidScriptHandle;
    destination->offset = 0;
    return 0;
}

int Script_EnemyObjs(ScriptStack& stack)
{
    ScriptString* classString = stack.PopString();
    const int playerNumber = stack.Pop<int>();
    CVXAQuery* query = nullptr;
    if (playerNumber < FirstScriptPlayer || playerNumber > LastScriptPlayer)
    {
        ReportScriptError("Function \"EnemyObjs\": Player number should be between 1 and 16");
    }
    else if (!IsRegisteredObjectClass(classString->text))
    {
        ReportScriptError(
            "Could not find class named '%s' in function 'EnemyObjs'. Check the spelling.", classString->text);
    }
    else
    {
        const PlayerState& player = g_game->players[playerNumber - FirstScriptPlayer];
        query = GetOrCreatePlayerFlagsQuery(player.playerIndex, EnemyObjects, stl::string(classString->text));
    }
    PushQuery(stack, query);
    ReleaseScriptString(classString);
    return 0;
}

int Script_ControllableObjs(ScriptStack& stack)
{
    ScriptString* classString = stack.PopString();
    const int playerNumber = stack.Pop<int>();
    CVXAQuery* query = nullptr;
    if (playerNumber < FirstScriptPlayer || playerNumber > LastScriptPlayer)
    {
        ReportScriptError("Function \"ControllableObjs\": Player number should be between 1 and 16");
    }
    else if (!IsRegisteredObjectClass(classString->text))
    {
        ReportScriptError(
            "Could not find class named '%s' in function 'ControllableObjs'. Check the spelling.", classString->text);
    }
    else
    {
        const PlayerState& player = g_game->players[playerNumber - FirstScriptPlayer];
        query = GetOrCreatePlayerFlagsQuery(player.playerIndex, ControllableObjects, stl::string(classString->text));
    }
    PushQuery(stack, query);
    ReleaseScriptString(classString);
    return 0;
}

int Script_FriendlyObjs(ScriptStack& stack)
{
    ScriptString* classString = stack.PopString();
    const int playerNumber = stack.Pop<int>();
    CVXAQuery* query = nullptr;
    if (playerNumber < FirstScriptPlayer || playerNumber > LastScriptPlayer)
    {
        ReportScriptError("Function \"FriendlyObjs\": Player number should be between 1 and 16");
    }
    else if (!IsRegisteredObjectClass(classString->text))
    {
        ReportScriptError(
            "Could not find class named '%s' in function 'FriendlyObjs'. Check the spelling.", classString->text);
    }
    else
    {
        const PlayerState& player = g_game->players[playerNumber - FirstScriptPlayer];
        query = GetOrCreatePlayerFlagsQuery(player.playerIndex, FriendlyObjects, stl::string(classString->text));
    }
    PushQuery(stack, query);
    ReleaseScriptString(classString);
    return 0;
}

int Script_AreaObjs(ScriptStack& stack)
{
    ScriptString* classString = stack.PopString();
    ScriptString* areaString = stack.PopString();
    CVXArea* area = GetAreaByName(stl::string(areaString->text));
    if (!area)
    {
        ReportScriptError(
            "Could not find area named '%s' in function 'AreaObjs'. Check the spelling.", areaString->text);
        PushQuery(stack, nullptr);
        ReleaseScriptString(areaString);
        ReleaseScriptString(classString);
        return 0;
    }
    CVXAQuery* query = nullptr;
    if (!IsRegisteredObjectClass(classString->text))
    {
        ReportScriptError(
            "Could not find class named '%s' in function 'AreaObjs'. Check the spelling.", classString->text);
    }
    else if (area->isCircular)
    {
        const Circle& circle = area->circle;
        query = GetOrCreateCircleAreaQuery(
            circle.center.x, circle.center.y, circle.radius, circle.radiusSquared, stl::string(classString->text));
    }
    else
    {
        query = FindOrCreateCachedRectangleQuery(RectangleArea(area->rectangle), stl::string(classString->text));
    }
    PushQuery(stack, query);
    ReleaseScriptString(classString);
    ReleaseScriptString(areaString);
    return 0;
}

int Script_ObjsInRect(ScriptStack& stack)
{
    ScriptString* classString = stack.PopString();
    const Rect32 rectangle = stack.Pop<Rect32>();
    CVXAQuery* query = nullptr;
    if (!IsRegisteredObjectClass(classString->text))
    {
        ReportScriptError(
            "Could not find class named '%s' in function 'ObjsInRect'. Check the spelling.", classString->text);
    }
    else
    {
        query = FindOrCreateCachedRectangleQuery(RectangleArea(&rectangle), stl::string(classString->text));
    }
    PushQuery(stack, query);
    ReleaseScriptString(classString);
    return 0;
}

int Script_ObjsInCircle(ScriptStack& stack)
{
    ScriptString* classNames = stack.PopString();
    const int radius = stack.Pop<int>();
    const Point32 center = stack.Pop<Point32>();
    const char* text = classNames->text;

    CVXMapAreaQuery* query = nullptr;
    if (!strchr(text, ',') && !IsRegisteredObjectClass(text))
    {
        ReportScriptError("Could not find class named '%s' in function 'ObjsInCircle'. Check the spelling.", text);
    }
    else
    {
        Circle circle;
        circle.Initialize(&center, radius);
        query = GetOrCreateCircleAreaQuery(circle.center.x, circle.center.y, circle.radius,
                                          circle.radiusSquared, stl::string(text));
    }

    PushQuery(stack, query);
    ReleaseScriptString(classNames);
    return 0;
}

int Script_ObjsInSight(ScriptStack& stack)
{
    ScriptString* classNames = stack.PopString();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    const char* text = classNames->text;
    CVXObjsInSightQuery* query = nullptr;

    if (!object)
    {
        ReportScriptError("Parameter #1 in function 'ObjsInSight' is uninitialized or invalid object.");
    }
    else if (!strchr(text, ',') && !IsRegisteredObjectClass(text))
    {
        ReportScriptError("Could not find class named '%s' in function 'ObjsInSight'. Check the spelling.", text);
    }
    else
    {
        query = GetOrCreateObjsInSightQuery(object, stl::string(text), ObjectSightRange, IncludeHiddenObjects);
    }

    PushQuery(stack, query);
    ReleaseScriptString(classNames);
    return 0;
}

int Script_VisibleObjsInSight(ScriptStack& stack)
{
    ScriptString* classNames = stack.PopString();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    const char* text = classNames->text;
    CVXObjsInSightQuery* query = nullptr;

    if (!object)
    {
        ReportScriptError("Parameter #1 in function 'VisibleObjsInSight' is uninitialized or invalid object.");
    }
    else if (!strchr(text, ',') && !IsRegisteredObjectClass(text))
    {
        ReportScriptError("Could not find class named '%s' in function 'VisibleObjsInSight'. Check the spelling.", text);
    }
    else
    {
        query = GetOrCreateObjsInSightQuery(object, stl::string(text), ObjectSightRange, VisibleObjectsOnly);
    }

    PushQuery(stack, query);
    ReleaseScriptString(classNames);
    return 0;
}

int Script_ObjsInRange(ScriptStack& stack)
{
    const int range = stack.Pop<int>();
    ScriptString* classNames = stack.PopString();
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    const char* text = classNames->text;
    CVXObjsInSightQuery* query = nullptr;

    if (!object)
    {
        ReportScriptError("Parameter #1 in function 'ObjsInSight' is uninitialized or invalid object.");
    }
    else if (!IsRegisteredObjectClass(text))
    {
        ReportScriptError("Could not find class named '%s' in function 'ObjsInSight'. Check the spelling.", text);
    }
    else
    {
        query = GetOrCreateObjsInSightQuery(object, stl::string(text), range, IncludeHiddenObjects);
    }

    PushQuery(stack, query);
    ReleaseScriptString(classNames);
    return 0;
}

int Script_AttachedUnits(ScriptStack& stack)
{
    ScriptString* classNames = stack.PopString();
    CVXHero* hero = stack.PopObject<CVXHero>();
    const char* text = classNames->text;
    CVXAttachedUnitsQuery* query = nullptr;

    if (!hero)
    {
        ReportScriptError("Parameter #1 in function 'AttachedUnits' is uninitialized or invalid object.");
    }
    else if (!IsRegisteredObjectClass(text))
    {
        ReportScriptError("Could not find class named '%s' in function 'AttachedUnits'. Check the spelling.", text);
    }
    else
    {
        query = GetAttachedUnitsQuery(hero, stl::string(text));
    }

    PushQuery(stack, query);
    ReleaseScriptString(classNames);
    return 0;
}

int Script_PartyQuery(ScriptStack& stack)
{
    PushRetainedQueryWithWholeRecord(stack, GetPartyQuery());
    return 0;
}

int Script_CastObjToQuery(ScriptStack& stack)
{
    CHandleObject* object = stack.PopObject<CHandleObject>();
    if (!object)
    {
        ReportScriptError("Parameter #1 in function 'Cast Obj->Query' is uninitialized or invalid object.");
        stack.PushNullObject();
        return 0;
    }

    PushQuery(stack, GetOrCreateObjectQuery(object->Handle));
    return 0;
}

int Script_ReduceGroup(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    CVXNamedObjQuery* group = g_groupQueryNameRegistry->FindNamedQuery(stl::string(name->text));
    if (!group)
    {
        ReportScriptError("Could not find group named '%s' in function 'ReduceGroup'. Check the spelling.", name->text);
        ReleaseScriptString(name);
        return 0;
    }

    ScriptObjectList* members = group->GetResults();
    unsigned int remaining = 0;
    if (g_editableGameSettings->groupReductionMode == RemoveTwoThirdsOfGroup)
    {
        remaining = (static_cast<unsigned int>(members->objectIds.size()) * 2u) / 3u;
    }
    else if (g_editableGameSettings->groupReductionMode == RemoveOneThirdOfGroup)
    {
        remaining = static_cast<unsigned int>(members->objectIds.size()) / 3u;
    }

    ScriptObjectList selected;
    for (auto member = members->objectIds.begin(); remaining && member != members->objectIds.end(); ++member)
    {
        CHandleObject* object = static_cast<CHandleObject*>(ResolveHandle(*member));
        if (!object)
        {
            continue;
        }

        CVXUnit* unit = static_cast<CVXUnit*>(object->CastTo(g_unitClassName));
        if (unit && !(unit->dwFlags & GroupReductionExcludedFlag))
        {
            selected.objectIds.push_back(unit->Handle);
            --remaining;
        }
    }

    for (unsigned short handle : selected.objectIds)
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(handle));
        group->RemoveObject(object);
        object->Destroy();
    }

    ReleaseScriptString(name);
    return 0;
}

int RegisterQueryScriptFunctions(ScriptBindingRegistry* registry)
{
    registry->RegisterTypeCallback(
        ScriptObject, ScriptQuery, reinterpret_cast<unsigned int>(Script_CastObjToQuery), kObjectToQueryConversionFlags);
    RegisterQueryFunction(registry, Script_Group, "Group", ScriptQuery, 1, ScriptText);
    RegisterQueryFunction(registry, Script_GetGroupSize, "GetGroupSize", ScriptInteger, 1, ScriptText);
    RegisterQueryFunction(registry, Script_SpawnGroup, "SpawnGroup", ScriptObjectListValue, 1, ScriptText);
    RegisterQueryFunction(registry, Script_SpawnGroupInHolder, "SpawnGroupInHolder", ScriptObjectListValue, 2,
        ScriptText, ScriptText);
    RegisterQueryFunction(registry, Script_SpawnNamed, "SpawnNamed", ScriptObject, 1, ScriptText);
    RegisterQueryFunction(registry, Script_ReduceGroup, "ReduceGroup", ScriptVoid, 1, ScriptText);
    RegisterQueryFunction(registry, Script_ModLevel, "ModLevel", ScriptVoid, 4,
        ScriptText, ScriptInteger, ScriptInteger, ScriptInteger);
    RegisterQueryFunction(registry, Script_Union, "Union", ScriptQuery, 2, ScriptQuery, ScriptQuery);
    RegisterQueryFunction(registry, Script_Intersect, "Intersect", ScriptQuery, 2, ScriptQuery, ScriptQuery);
    RegisterQueryFunction(registry, Script_Substract, "Substract", ScriptQuery, 2, ScriptQuery, ScriptQuery);
    RegisterQueryFunction(registry, Script_Substract, "Subtract", ScriptQuery, 2, ScriptQuery, ScriptQuery);
    RegisterQueryFunction(registry, Script_ClassPlayerAreaObjs, "ClassPlayerAreaObjs", ScriptQuery, 3,
        ScriptText, ScriptInteger, ScriptText);
    RegisterQueryFunction(registry, Script_ClassPlayerObjs, "ClassPlayerObjs", ScriptQuery, 2,
        ScriptText, ScriptInteger);
    RegisterQueryFunction(registry, Script_BuildingsInSettlement, "BuildingsInSettlement", ScriptQuery, 2,
        ScriptText, ScriptText);
    RegisterQueryFunction(registry, Script_UnitsInSettlement, "UnitsInSettlement", ScriptQuery, 2,
        ScriptText, ScriptText);
    RegisterQueryFunction(registry, Script_UnitsAroundSettlement, "UnitsAroundSettlement", ScriptQuery, 2,
        ScriptText, ScriptText);
    RegisterQueryFunction(registry, Script_UnitsGuardingSettlement, "UnitsGuardingSettlement", ScriptQuery, 2,
        ScriptText, ScriptText);
    RegisterQueryFunction(registry, Script_EnemyObjs, "EnemyObjs", ScriptQuery, 2, ScriptInteger, ScriptText);
    RegisterQueryFunction(registry, Script_FriendlyObjs, "FriendlyObjs", ScriptQuery, 2, ScriptInteger, ScriptText);
    RegisterQueryFunction(registry, Script_ControllableObjs, "ControllableObjs", ScriptQuery, 2,
        ScriptInteger, ScriptText);
    RegisterQueryFunction(registry, Script_AreaObjs, "AreaObjs", ScriptQuery, 2, ScriptText, ScriptText);
    RegisterQueryFunction(registry, Script_ObjsInRect, "ObjsInRect", ScriptQuery, 2, ScriptRectangle, ScriptText);
    RegisterQueryFunction(registry, Script_ObjsInCircle, "ObjsInCircle", ScriptQuery, 3,
        ScriptPoint, ScriptInteger, ScriptText);
    RegisterQueryFunction(registry, Script_ObjsInSight, "ObjsInSight", ScriptQuery, 2, ScriptObject, ScriptText);
    RegisterQueryFunction(registry, Script_VisibleObjsInSight, "VisibleObjsInSight", ScriptQuery, 2,
        ScriptObject, ScriptText);
    RegisterQueryFunction(registry, Script_ObjsInRange, "ObjsInRange", ScriptQuery, 3,
        ScriptObject, ScriptText, ScriptInteger);
    RegisterQueryFunction(registry, Script_AttachedUnits, "AttachedUnits", ScriptQuery, 2, ScriptUnit, ScriptText);
    RegisterQueryFunction(registry, Script_PartyQuery, "PartyQuery", ScriptQuery, 0);
    RegisterQueryScriptMethods(registry);
    RegisterNamedObjScriptFunctions(registry);
    return 0;
}

int Script_NamedObj_IsValid(ScriptStack& stack)
{
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::IsValid' called for an uninitialized or invalid object.");
        stack.Push(false);
        return 0;
    }

    stack.Push(query->IsRegistered() != 0);
    query->Release();
    return 0;
}

int Script_Query_count(ScriptStack& stack)
{
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::count' called for an uninitialized or invalid object.");
        stack.Push(0);
        return 0;
    }

    query->Refresh();
    ScriptObjectList* results = query->GetResults();
    stack.Push(static_cast<int>(results->objectIds.size()));
    query->Release();
    return 0;
}

int Script_Query_GetObjList(ScriptStack& stack)
{
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (query)
    {
        query->Refresh();
    }
    else
    {
        ReportScriptError("The function 'Query::GetObjList' called for an uninitialized or invalid object.");
    }

    ScriptObjectList* objects = new ScriptObjectList();
    if (query)
    {
        const stl::deque<unsigned short>& foundIds = query->GetResults()->objectIds;
        stl::deque<unsigned short>& listedIds = objects->objectIds;
        if (listedIds.size() >= foundIds.size())
        {
            listedIds.erase(stl::copy(foundIds.begin(), foundIds.end(), listedIds.begin()), listedIds.end());
        }
        else
        {
            listedIds.insert(listedIds.end(), foundIds.begin(), foundIds.end());
        }
    }

    ++objects->referenceCount;
    stack.PushNullObject();
    stack.Push(objects);
    stack.PushCleanupRecord(ObjectListValueType);
    if (query)
    {
        query->Release();
    }
    return 0;
}

int Script_Query_AddCommand(ScriptStack& stack)
{
    ScriptString* commandName = stack.PopString();
    const unsigned char insertAfterCurrent = stack.Pop<unsigned char>();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::AddCommand' called for an uninitialized or invalid object.");
        ReleaseScriptString(commandName);
        return 0;
    }

    if (!g_editorMode)
    {
        query->Refresh();
        ScriptObjectList* members = query->GetResults();
        for (auto member = members->objectIds.begin(); member != members->objectIds.end(); ++member)
        {
            CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*member));
            if (!object)
            {
                continue;
            }

            CVXCmd* command = DispatchCommandBySignatureType(
                object, commandName->text, NoCommandTarget);
            if (command)
            {
                object->AddCommand(command, insertAfterCurrent);
            }
            else
            {
                ReportScriptError("Query::AddCommand - Command %s not found", commandName->text);
            }
        }
    }

    ReleaseScriptString(commandName);
    query->Release();
    return 0;
}

int Script_Query_SetCommand(ScriptStack& stack)
{
    ScriptString* commandName = stack.PopString();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::SetCommand' called for an uninitialized or invalid object.");
        ReleaseScriptString(commandName);
        return 0;
    }

    if (!g_editorMode)
    {
        query->Refresh();
        ScriptObjectList* members = query->GetResults();
        for (auto member = members->objectIds.begin(); member != members->objectIds.end(); ++member)
        {
            CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*member));
            if (!object)
            {
                continue;
            }

            object->ClearCommands(false);
            CVXCmd* command = DispatchCommandBySignatureType(
                object, commandName->text, NoCommandTarget);
            if (command)
            {
                object->AddCommand(command, 0);
            }
            else
            {
                ReportScriptError("Query::SetCommand - Command %s not found", commandName->text);
            }

            object->RemoveCommand(0);
        }
    }

    ReleaseScriptString(commandName);
    query->Release();
    return 0;
}

int Script_Query_AddCommand_2(ScriptStack& stack)
{
    const Point32 target = stack.Pop<Point32>();
    ScriptString* commandName = stack.PopString();
    const unsigned char insertAfterCurrent = stack.Pop<unsigned char>();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::AddCommand' called for an uninitialized or invalid object.");
        ReleaseScriptString(commandName);
        return 0;
    }

    if (!g_editorMode)
    {
        query->Refresh();
        ScriptObjectList* members = query->GetResults();
        for (auto member = members->objectIds.begin(); member != members->objectIds.end(); ++member)
        {
            CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*member));
            if (!object)
            {
                continue;
            }

            CVXCmd* command = DispatchCommandBySignatureType(
                object, commandName->text, PositionCommandTarget, target.x, target.y);
            if (command)
            {
                object->AddCommand(command, insertAfterCurrent);
            }
            else
            {
                ReportScriptError("Query::AddCommand - Command %s not found", commandName->text);
            }
        }
    }

    ReleaseScriptString(commandName);
    query->Release();
    return 0;
}

int Script_Query_SetCommand_2(ScriptStack& stack)
{
    const Point32 target = stack.Pop<Point32>();
    ScriptString* commandName = stack.PopString();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::SetCommand' called for an uninitialized or invalid object.");
        ReleaseScriptString(commandName);
        return 0;
    }

    if (!g_editorMode)
    {
        query->Refresh();
        ScriptObjectList* members = query->GetResults();
        for (auto member = members->objectIds.begin(); member != members->objectIds.end(); ++member)
        {
            CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*member));
            if (!object)
            {
                continue;
            }

            object->ClearCommands(false);
            CVXCmd* command = DispatchCommandBySignatureType(
                object, commandName->text, PositionCommandTarget, target.x, target.y);
            if (command)
            {
                object->AddCommand(command, 0);
            }
            else
            {
                ReportScriptError("Query::SetCommand - Command %s not found", commandName->text);
            }

            object->RemoveCommand(0);
        }
    }

    ReleaseScriptString(commandName);
    query->Release();
    return 0;
}

int Script_Query_AddCommandOffset(ScriptStack& stack)
{
    const Point32 target = stack.Pop<Point32>();
    ScriptString* commandName = stack.PopString();
    const unsigned char insertAfterCurrent = stack.Pop<unsigned char>();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::AddCommandOffset' called for an uninitialized or invalid object.");
        ReleaseScriptString(commandName);
        return 0;
    }

    if (!g_editorMode)
    {
        query->Refresh();
        ScriptObjectList* results = query->GetResults();
        const Point32 center = GetQueryCommandCenter(results);
        const unsigned int deltaX = static_cast<unsigned int>(target.x) - static_cast<unsigned int>(center.x);
        const unsigned int deltaY = static_cast<unsigned int>(target.y) - static_cast<unsigned int>(center.y);
        for (auto objectId = results->objectIds.begin(); objectId != results->objectIds.end(); ++objectId)
        {
            CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*objectId));
            if (!object)
            {
                continue;
            }

            Point32 position;
            Point32* targetPosition = object->GetTargetPosition(&position);
            CVXCmd* command = DispatchCommandBySignatureType(
                object, commandName->text, PositionCommandTarget,
                static_cast<unsigned int>(targetPosition->x) + deltaX,
                static_cast<unsigned int>(targetPosition->y) + deltaY);
            if (command)
            {
                object->AddCommand(command, insertAfterCurrent);
            }
            else
            {
                ReportScriptError("Query::AddCommandOffset - Command %s not found", commandName->text);
            }
        }
    }

    ReleaseScriptString(commandName);
    query->Release();
    return 0;
}

int Script_Query_SetCommandOffset(ScriptStack& stack)
{
    const Point32 target = stack.Pop<Point32>();
    ScriptString* commandName = stack.PopString();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::SetCommandOffset' called for an uninitialized or invalid object.");
        ReleaseScriptString(commandName);
        return 0;
    }

    if (!g_editorMode)
    {
        query->Refresh();
        ScriptObjectList* results = query->GetResults();
        const Point32 center = GetQueryCommandCenter(results);
        const unsigned int deltaX = static_cast<unsigned int>(target.x) - static_cast<unsigned int>(center.x);
        const unsigned int deltaY = static_cast<unsigned int>(target.y) - static_cast<unsigned int>(center.y);
        for (auto objectId = results->objectIds.begin(); objectId != results->objectIds.end(); ++objectId)
        {
            CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*objectId));
            if (!object)
            {
                continue;
            }

            object->ClearCommands(false);
            Point32 position;
            Point32* targetPosition = object->GetTargetPosition(&position);
            int x = static_cast<int>(static_cast<unsigned int>(targetPosition->x) + deltaX);
            int y = static_cast<int>(static_cast<unsigned int>(targetPosition->y) + deltaY);
            if (x < g_world->bounds.left)
            {
                x = g_world->bounds.left;
            }
            if (x > g_world->bounds.right)
            {
                x = g_world->bounds.right;
            }
            if (y < g_world->bounds.top)
            {
                y = g_world->bounds.top;
            }
            if (y > g_world->bounds.bottom)
            {
                y = g_world->bounds.bottom;
            }
            CVXCmd* command = DispatchCommandBySignatureType(
                object, commandName->text, PositionCommandTarget,
                x, y);
            if (command)
            {
                object->AddCommand(command, 0);
            }
            else
            {
                ReportScriptError("Query::SetCommandOffset - Command %s not found", commandName->text);
            }

            object->RemoveCommand(0);
        }
    }

    ReleaseScriptString(commandName);
    query->Release();
    return 0;
}

int Script_Query_AddCommand_3(ScriptStack& stack)
{
    const ScriptObjectReference target = stack.Pop<ScriptObjectReference>();
    ScriptString* commandName = stack.PopString();
    const unsigned char insertAfterCurrent = stack.Pop<unsigned char>();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::AddCommand' called for an uninitialized or invalid object.");
        ReleaseScriptString(commandName);
        return 0;
    }

    const unsigned int targetHandle = static_cast<unsigned int>(target.handle)
        | (target.offset << kScriptHandleBitCount);
    if (!ResolveHandle(targetHandle))
    {
        ReportScriptError("Parameter #2 in function 'Query::AddCommand' is uninitialized or invalid object.");
        ReleaseScriptString(commandName);
        query->Release();
        return 0;
    }

    if (!g_editorMode)
    {
        query->Refresh();
        ScriptObjectList* results = query->GetResults();
        for (auto objectId = results->objectIds.begin(); objectId != results->objectIds.end(); ++objectId)
        {
            CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*objectId));
            if (!object)
            {
                continue;
            }

            CVXCmd* command = DispatchCommandBySignatureType(
                object, commandName->text, ObjectCommandTarget, target);
            if (command)
            {
                object->AddCommand(command, insertAfterCurrent);
            }
            else if (GetQueryLogger()->reportInvalidThread)
            {
                LogFormatted(GetQueryLogger(), "\r\n ");
                LogFormattedWithContinuationPrefix(
                    GetQueryLogger(), "Query::AddCommandObject - Command %s not found", commandName->text);
            }
        }
    }

    ReleaseScriptString(commandName);
    return 0;
}

int Script_Query_SetCommand_3(ScriptStack& stack)
{
    ScriptObjectReference target = stack.Pop<ScriptObjectReference>();
    ScriptString* command = stack.PopString();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::SetCommand' called for an uninitialized or invalid object.");
        ReleaseScriptString(command);
        return 0;
    }

    if (!ResolveHandle((target.handle | (target.offset << kScriptHandleBitCount))))
    {
        ReportScriptError("Parameter #2 in function 'Query::SetCommand' is uninitialized or invalid object.");
        ReleaseScriptString(command);
        query->Release();
        return 0;
    }

    if (!g_editorMode)
    {
        query->Refresh();
        ScriptObjectList* objects = query->GetResults();
        for (auto objectId = objects->objectIds.begin(); objectId != objects->objectIds.end(); ++objectId)
        {
            CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*objectId));
            if (!object)
            {
                continue;
            }

            object->ClearCommands(false);
            CVXCmd* action = DispatchCommandBySignatureType(object, command->text, ObjectCommandTarget, target);
            if (action)
            {
                object->AddCommand(action, 0);
            }
            else if (GetQueryLogger()->reportInvalidThread)
            {
                LogFormatted(GetQueryLogger(), "\r\n ");
                LogFormattedWithContinuationPrefix(
                    GetQueryLogger(), "Query::SetCommandObject - Command %s not found", command->text);
            }
            object->RemoveCommand(0);
        }
    }

    ReleaseScriptString(command);
    query->Release();
    return 0;
}

int Script_Query_KillCommand(ScriptStack& stack)
{
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::KillCommand' called for an uninitialized or invalid object.");
        return 0;
    }

    if (!g_editorMode)
    {
        query->Refresh();
        ScriptObjectList* objects = query->GetResults();
        for (auto objectId = objects->objectIds.begin(); objectId != objects->objectIds.end(); ++objectId)
        {
            CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*objectId));
            if (object)
                object->RemoveCommand(0);
        }
    }
    query->Release();
    return 0;
}

int Script_Query_ClearCommands(ScriptStack& stack)
{
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::ClearCommands' called for an uninitialized or invalid object.");
        return 0;
    }

    if (!g_editorMode)
    {
        query->Refresh();
        ScriptObjectList* objects = query->GetResults();
        for (auto objectId = objects->objectIds.begin(); objectId != objects->objectIds.end(); ++objectId)
        {
            CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*objectId));
            if (object)
                object->ClearCommands(false);
        }
    }
    query->Release();
    return 0;
}

int Script_Query_Erase(ScriptStack& stack)
{
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::Erase' called for an uninitialized or invalid object.");
        return 0;
    }

    ScriptObjectList* objects = query->GetResults();
    for (auto objectId = objects->objectIds.begin(); objectId != objects->objectIds.end(); ++objectId)
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*objectId));
        if (object && !(object->dwFlags & kQueryEraseExcludedFlag))
            object->Destroy();
    }
    query->Refresh();
    query->Release();
    return 0;
}

int Script_Query_Contains(ScriptStack& stack)
{
    ScriptObjectReference object = stack.Pop<ScriptObjectReference>();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::Contains' called for an uninitialized or invalid object.");
        stack.Push<bool>(false);
        return 0;
    }

    query->Refresh();
    stack.Push<bool>(query->ContainsObject(&object.handle) != 0);
    query->Release();
    return 0;
}

int Script_Query_SetPlayer(ScriptStack& stack)
{
    unsigned int playerNumber = stack.Pop<unsigned int>();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::SetPlayer' called for an uninitialized or invalid object.");
        return 0;
    }

    query->Refresh();
    ScriptObjectList* objects = query->GetResults();
    for (auto objectId = objects->objectIds.begin(); objectId != objects->objectIds.end(); ++objectId)
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*objectId));
        if (object)
            object->SetPlayer(static_cast<int>(playerNumber - 1));
    }
    query->Release();
    return 0;
}

int Script_Query_Damage(ScriptStack& stack)
{
    int damage = stack.Pop<int>();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::Damage' called for an uninitialized or invalid object.");
        stack.Push<int>(0);
        return 0;
    }

    ScriptObjectList* objects = query->GetResults();
    int damagedCount = 0;
    for (auto objectId = objects->objectIds.begin(); objectId != objects->objectIds.end(); ++objectId)
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*objectId));
        if (!IsNullOrDead(object) && object->ApplyDamage(damage))
            ++damagedCount;
    }
    query->Refresh();
    stack.Push(damagedCount);
    query->Release();
    return 0;
}

int Script_Query_Heal(ScriptStack& stack)
{
    int amount = stack.Pop<int>();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::Heal' called for an uninitialized or invalid object.");
        return 0;
    }

    query->Refresh();
    ScriptObjectList* objects = query->GetResults();
    for (auto objectId = objects->objectIds.begin(); objectId != objects->objectIds.end(); ++objectId)
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(*objectId));
        if (IsNullOrDead(object))
            continue;

        int health = static_cast<int>(static_cast<unsigned int>(object->health) + static_cast<unsigned int>(amount));
        if (object->maxhealth < health)
            health = object->maxhealth;
        object->SetHealth(health);
    }
    query->Release();
    return 0;
}

int Script_Query_AddDefCmd(ScriptStack& stack)
{
    unsigned char scriptFlag = stack.Pop<unsigned char>();
    unsigned int queueFlags = stack.Pop<unsigned char>();
    CHandleObject* target = stack.PopObject<CHandleObject>();
    Point32 position = stack.Pop<Point32>();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::AddDefCmd' called for an uninitialized or invalid object.");
        return 0;
    }

    unsigned short targetId = target ? target->Handle : kInvalidObjectHandle;
    query->Refresh();
    ScriptObjectList* objects = query->GetResults();
    ExecuteObjectListDefaultCommand(objects, &position, &targetId, &queueFlags, &scriptFlag, ~0u);
    query->Release();
    return 0;
}

int Script_Query_IsEmpty(ScriptStack& stack)
{
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::IsEmpty' called for an uninitialized or invalid object.");
        stack.Push(true);
        return 0;
    }

    query->Refresh();
    stack.Push(query->IsResultEmpty() != 0);
    query->Release();
    return 0;
}

int Script_DistributeExperience(ScriptStack& stack)
{
    unsigned int experience = stack.Pop<unsigned int>();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::GiveExperience' called for an uninitialized or invalid object.");
        return 0;
    }

    query->Refresh();
    ScriptObjectList* results = query->GetResults();
    unsigned int count = results->objectIds.size();
    unsigned int share = experience / count;
    unsigned int remainder = experience % count;
    for (auto object = results->objectIds.begin(); object != results->objectIds.end(); ++object)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*object));
        if (unit)
        {
            unit->AddExperience(unit->experience + remainder + share, true);
            remainder = 0;
        }
    }
    query->Release();
    return 0;
}

void Script_Query_IssueAreaCommand(ScriptStack& stack, const char* command)
{
    ScriptString* name = stack.PopString();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError(
            "The function 'Query::AttackArea or Query::MoveToArea' called for an uninitialized or invalid object.");
        ReleaseScriptString(name);
        return;
    }

    CVXArea* area = GetAreaByName(stl::string(name->text));
    if (!area)
    {
        ReportScriptError(
            "Could not find area named '%s' in function 'Query::AttackArea or Query::MoveToArea'. Check the spelling.",
            name->text);
    }
    else
    {
        query->Refresh();
        ScriptObjectList* results = query->GetResults();
        for (auto object = results->objectIds.begin(); object != results->objectIds.end(); ++object)
        {
            CVXScriptObj* unit = static_cast<CVXScriptObj*>(ResolveHandle(*object));
            if (IsNullOrDead(unit))
            {
                continue;
            }

            Point32 destination;
            GetRandomPointInArea(&destination, area, kAreaDestinationAttempts);
            unit->ClearCommands(false);
            CVXCmd* order = DispatchCommandBySignatureType(
                unit, command, PositionCommandTarget, destination.x, destination.y);
            if (order)
            {
                unit->AddCommand(order, true);
            }
            unit->RemoveCommand(0);
        }
    }
    query->Release();
    ReleaseScriptString(name);
}

int Script_AttackArea(ScriptStack& stack)
{
    Script_Query_IssueAreaCommand(stack, "advance");
    return 0;
}

int Script_MoveToArea(ScriptStack& stack)
{
    Script_Query_IssueAreaCommand(stack, "move");
    return 0;
}

int Script_NearestObj(ScriptStack& stack)
{
    Point32 position = stack.Pop<Point32>();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::NearestObj' called for an uninitialized or invalid object.");
        stack.PushNullObject();
        return 0;
    }

    query->Refresh();
    ScriptObjectList* results = query->GetResults();
    CVXScriptObj* nearest = nullptr;
    int bestDistance = kNearestObjectDistanceLimit;
    for (auto object = results->objectIds.begin(); object != results->objectIds.end(); ++object)
    {
        CVXScriptObj* candidate = static_cast<CVXScriptObj*>(ResolveHandle(*object));
        if (!candidate)
            continue;

        int distance = candidate->GetDistanceToPoint(position.x, position.y);
        if (distance < bestDistance)
        {
            nearest = candidate;
            bestDistance = distance;
        }
    }
    if (nearest)
        stack.PushHandle(nearest->Handle);
    else
        stack.PushNullObject();
    query->Release();
    return 0;
}

int Script_NearestObj_2(ScriptStack& stack)
{
    CVXMapObj* origin = stack.PopObject<CVXMapObj>();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query || !origin)
    {
        ReportScriptError(!query
            ? "The function 'Query::NearestObj' called for an uninitialized or invalid object."
            : "Parameter #1 in function 'Query::NearestObj' is uninitialized or invalid object.");
        stack.PushNullObject();
        return 0;
    }

    query->Refresh();
    ScriptObjectList* results = query->GetResults();
    CVXMapObj* nearest = nullptr;
    int bestDistance = kNearestObjectDistanceLimit;
    for (auto object = results->objectIds.begin(); object != results->objectIds.end(); ++object)
    {
        CVXMapObj* candidate = static_cast<CVXMapObj*>(ResolveHandle(*object));
        if (!candidate)
            continue;

        int distance = candidate->GetSeparationDistance(origin);
        if (distance < bestDistance)
        {
            nearest = candidate;
            bestDistance = distance;
        }
    }
    if (nearest)
        stack.PushHandle(nearest->Handle);
    else
        stack.PushNullObject();
    query->Release();
    return 0;
}

int Script_Query_AddToGroup(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::AddToGroup' called for an uninitialized or invalid object.");
        ReleaseScriptString(name);
        return 0;
    }

    query->Refresh();
    ScriptObjectList* results = query->GetResults();
    CVXGroupQuery* group = GetOrCreateGroupQuery(name->text);
    for (auto handle = results->objectIds.begin(); handle != results->objectIds.end(); ++handle)
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(*handle));
        if (object)
            group->AddObject(object);
    }

    ReleaseScriptString(name);
    query->Release();
    return 0;
}

int Script_Query_RemoveFromGroup(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::RemoveFromGroup' called for an uninitialized or invalid query.");
        ReleaseScriptString(name);
        return 0;
    }

    query->Refresh();
    const ScriptObjectList snapshot(*query->GetResults());
    CVXGroupQuery* group;
    if (!g_groupQueryNameRegistry->ResolveActiveName(&group, stl::string(name->text)))
    {
        for (auto object = snapshot.objectIds.begin(); object != snapshot.objectIds.end(); ++object)
        {
            CVXMapObj* member = static_cast<CVXMapObj*>(ResolveHandle(*object));
            if (member)
                group->RemoveObject(member);
        }
    }
    else
    {
        ReportScriptError(
            "Could not find group named '%s' in function 'Query::RemoveFromGroup'. Check the spelling.", name->text);
    }
    ReleaseScriptString(name);
    query->Release();
    return 0;
}

int Script_Query_RemoveFromAllGroups(ScriptStack& stack)
{
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::RemoveFromAllGroups' called for an uninitialized or invalid object.");
        return 0;
    }

    query->Refresh();
    ScriptObjectList snapshot(*query->GetResults());
    stl::list<CVXGroupQuery*> groups;
    GroupQueryNameRegistry* registry = g_groupQueryNameRegistry;
    const auto& namedQueries = registry->registryMode == 0 ? registry->secondaryQueries : registry->queries;
    for (const auto& entry : namedQueries)
    {
        groups.push_back(entry.second);
    }
    groups.sort();
    groups.unique();

    for (CVXGroupQuery* group : groups)
    {
        for (unsigned short objectId : snapshot.objectIds)
        {
            CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(objectId));
            if (object)
            {
                group->RemoveObject(object);
            }
        }
    }
    query->Release();
    return 0;
}

int Script_Query_Face(ScriptStack& stack)
{
    Point32 target = stack.Pop<Point32>();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::Face' called for an uninitialized or invalid object.");
        return 0;
    }

    ScriptObjectList* objects = query->GetResults();
    for (unsigned short objectId : objects->objectIds)
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(objectId));
        if (object)
        {
            object->StopAnimation();
            object->FacePoint(target);
            object->ClearCommands(true);
        }
    }
    query->Release();
    return 0;
}

int Script_Query_SetFood(ScriptStack& stack)
{
    int food = stack.Pop<int>();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::SetFood' called for an uninitialized or invalid object.");
        return 0;
    }
    if (food < 0)
    {
        ReportScriptError("Query::SetFood: the parameter should be positive!");
        query->Release();
        return 0;
    }

    ScriptObjectList* objects = query->GetResults();
    for (unsigned short objectId : objects->objectIds)
    {
        CVXUnit* unit = ResolveQueryUnit(objectId);
        if (unit)
        {
            unit->food = food;
            unit->UpdateFoodAvailabilityFlag();
        }
    }
    query->Release();
    return 0;
}

int Script_Query_InHolder(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::InHolder' called for an uninitialized or invalid object.");
        ReleaseScriptString(name);
        stack.Push<int>(0);
        return 0;
    }

    World* world = g_world;
    for (unsigned int index = 0; index < world->settlements.size(); ++index)
    {
        CVXSettlement* settlement = world->settlements[index];
        if (!settlement || settlement->name != name->text)
        {
            continue;
        }

        unsigned int count = 0;
        ScriptObjectList* objects = query->GetResults();
        for (auto object = objects->objectIds.begin(); object != objects->objectIds.end(); ++object)
        {
            CVXUnit* unit = ResolveQueryUnit(*object);
            if (unit && unit->holderId == settlement->unitHolderId)
            {
                ++count;
            }
        }
        ReleaseScriptString(name);
        stack.Push(count);
        query->Release();
        return 0;
    }

    ReportScriptError("Could not find settlement named '%s' in function 'Query::InHolder'. Check the spelling.",
                      name->text);
    ReleaseScriptString(name);
    stack.Push<int>(0);
    query->Release();
    return 0;
}

int Script_Query_AddToHolder(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::AddToHolder' called for an uninitialized or invalid object.");
        ReleaseScriptString(name);
        return 0;
    }

    World* world = g_world;
    for (unsigned int index = 0; index < world->settlements.size(); ++index)
    {
        CVXSettlement* settlement = world->settlements[index];
        if (!settlement || settlement->name != name->text)
        {
            continue;
        }

        ResolveHandle(settlement->unitHolderId);
        ScriptObjectList* objects = query->GetResults();
        for (auto object = objects->objectIds.begin(); object != objects->objectIds.end(); ++object)
        {
            CVXUnit* unit = ResolveQueryUnit(*object);
            if (unit)
            {
                unit->EnterHolder(settlement->unitHolderId, scriptHolderEntryArgument);
            }
        }
        ReleaseScriptString(name);
        query->Release();
        return 0;
    }

    ReportScriptError("Could not find settlement named '%s' in function 'Query::AddToHolder'. Check the spelling.",
                      name->text);
    ReleaseScriptString(name);
    query->Release();
    return 0;
}

int Script_Query_GetAverageDirection(ScriptStack& stack)
{
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::GetAverageDirection' called for an uninitialized or invalid object.");
        stack.Push(Point32{0, 0});
        return 0;
    }

    ScriptObjectList* objects = query->GetResults();
    if (objects->objectIds.empty())
    {
        ReportScriptError("The function 'Query::GetAverageDirection' was called for an empty query");
        stack.Push(Point32{0, 0});
        query->Release();
        return 0;
    }

    unsigned int sumX = 0;
    unsigned int sumY = 0;
    int count = 0;
    for (unsigned short objectId : objects->objectIds)
    {
        CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(objectId));
        sumX += object->direction.x;
        sumY += object->direction.y;
        ++count;
    }

    stack.Push(Point32{static_cast<int>(sumX) / count, static_cast<int>(sumY) / count});
    query->Release();
    return 0;
}

int Script_Query_SetParty(ScriptStack& stack)
{
    bool enabled = stack.Pop<unsigned char>() != 0;
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::SetParty' called for an uninitialized or invalid object.");
        return 0;
    }

    ScriptObjectList* results = query->GetResults();
    if (results->objectIds.empty())
    {
        ReportScriptError("The function 'Query::SetParty' was called for an empty query");
        query->Release();
        return 0;
    }

    for (unsigned short handle : results->objectIds)
    {
        CVXUnit* unit = ResolveQueryObject<CVXUnit>(handle, g_unitClassName);
        if (!unit)
            continue;

        if (enabled)
            g_game->AddPartyUnit(unit);
        else
            g_game->RemovePartyUnit(unit);
    }

    query->Release();
    return 0;
}

int Script_Query_SetMessengerStatus(ScriptStack& stack)
{
    bool enabled = stack.Pop<bool>();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::SetMessengerStatus' called for an uninitialized or invalid object.");
        return 0;
    }

    ScriptObjectList* results = query->GetResults();
    if (results->objectIds.size() == 0)
    {
        ReportScriptError("The function 'Query::SetMessengerStatus' was called for an empty query");
        query->Release();
        return 0;
    }

    for (auto handle = results->objectIds.begin(); handle != results->objectIds.end(); ++handle)
    {
        CObject* candidate = static_cast<CVXMapObj*>(ResolveHandle(*handle));
        CVXScriptObj* object =
            candidate ? static_cast<CVXScriptObj*>(candidate->CastTo(g_scriptObjClassName)) : nullptr;
        if (IsNullOrDead(object))
            continue;

        if (enabled)
        {
            object->dwFlags |= kMessengerFlag;
            if (object->spatialCell)
                object->spatialCell->objectFlags |= kMessengerFlag;
        }
        else
        {
            object->dwFlags &= ~kMessengerFlag;
            if (object->spatialCell)
                RecalculateSpatialCellFlags(object->spatialCell);
        }
    }

    query->Release();
    return 0;
}

int Script_Query_SetFeeding(ScriptStack& stack)
{
    int feeding = stack.Pop<unsigned char>();
    stack.PopCleanupRecord();
    CVXAQuery* query = stack.PopObject<CVXAQuery>();
    if (!query)
    {
        ReportScriptError("The function 'Query::SetFeeding' called for an uninitialized or invalid object.");
        return 0;
    }

    ScriptObjectList* results = query->GetResults();
    if (results->objectIds.empty())
    {
        ReportScriptError("The function 'Query::SetFeeding' was called for an empty query");
        query->Release();
        return 0;
    }

    for (unsigned short handle : results->objectIds)
    {
        CVXUnit* unit = ResolveQueryObject<CVXUnit>(handle, g_unitClassName);
        if (!IsNullOrDead(unit))
            unit->SetFeedingEnabled(feeding);
    }

    query->Release();
    return 0;
}

void RegisterQueryScriptMethods(ScriptBindingRegistry* registry)
{
    registry->RegisterFunction(Script_Query_Erase, "Query::Erase",
        QueryScriptVoid, 1, QueryScriptQuery);
    registry->RegisterFunction(Script_Query_SetPlayer, "Query::SetPlayer",
        QueryScriptVoid, 2, QueryScriptQuery, QueryScriptInteger);
    registry->RegisterFunction(Script_Query_Damage, "Query::Damage",
        QueryScriptInteger, 2, QueryScriptQuery, QueryScriptInteger);
    registry->RegisterFunction(Script_Query_Heal, "Query::Heal",
        QueryScriptVoid, 2, QueryScriptQuery, QueryScriptInteger);
    registry->RegisterFunction(Script_Query_AddDefCmd, "Query::AddDefCmd",
        QueryScriptVoid, 5, QueryScriptQuery, QueryScriptPoint, QueryScriptObject,
        QueryScriptBoolean, QueryScriptBoolean);
    registry->RegisterFunction(Script_NamedObj_IsValid, "Query::IsValid",
        QueryScriptBoolean, 1, QueryScriptQuery);
    registry->RegisterFunction(Script_AssignQuery, kAssignmentOperatorText,
        QueryScriptVoid, 2, QueryScriptQueryReference, QueryScriptQuery);
    registry->RegisterFunction(Script_Query_count, "Query::count",
        QueryScriptInteger, 1, QueryScriptQuery);
    registry->RegisterFunction(Script_Query_IsEmpty, "Query::IsEmpty",
        QueryScriptBoolean, 1, QueryScriptQuery);
    registry->RegisterFunction(Script_Query_Contains, "Query::Contains",
        QueryScriptBoolean, 2, QueryScriptQuery, QueryScriptObject);
    registry->RegisterFunction(Script_Query_ClearCommands, "Query::ClearCommands",
        QueryScriptVoid, 1, QueryScriptQuery);
    registry->RegisterFunction(Script_Query_KillCommand, "Query::KillCommand",
        QueryScriptVoid, 1, QueryScriptQuery);
    registry->RegisterFunction(Script_Query_AddCommand, "Query::AddCommand",
        QueryScriptVoid, 3, QueryScriptQuery, QueryScriptBoolean, QueryScriptString);
    registry->RegisterFunction(Script_Query_AddCommand_2, "Query::AddCommand",
        QueryScriptVoid, 4, QueryScriptQuery, QueryScriptBoolean, QueryScriptString, QueryScriptPoint);
    registry->RegisterFunction(Script_Query_AddCommand_3, "Query::AddCommand",
        QueryScriptVoid, 4, QueryScriptQuery, QueryScriptBoolean, QueryScriptString, QueryScriptObject);
    registry->RegisterFunction(Script_Query_AddCommandOffset, "Query::AddCommandOffset",
        QueryScriptVoid, 4, QueryScriptQuery, QueryScriptBoolean, QueryScriptString, QueryScriptPoint);
    registry->RegisterFunction(Script_Query_SetCommand, "Query::SetCommand",
        QueryScriptVoid, 2, QueryScriptQuery, QueryScriptString);
    registry->RegisterFunction(Script_Query_SetCommand_2, "Query::SetCommand",
        QueryScriptVoid, 3, QueryScriptQuery, QueryScriptString, QueryScriptPoint);
    registry->RegisterFunction(Script_Query_SetCommand_3, "Query::SetCommand",
        QueryScriptVoid, 3, QueryScriptQuery, QueryScriptString, QueryScriptObject);
    registry->RegisterFunction(Script_Query_SetCommandOffset, "Query::SetCommandOffset",
        QueryScriptVoid, 3, QueryScriptQuery, QueryScriptString, QueryScriptPoint);
    registry->RegisterFunction(Script_Query_GetObjList, "Query::GetObjList",
        QueryScriptObjectList, 1, QueryScriptQuery);
    registry->RegisterFunction(Script_DistributeExperience, "DistributeExperience",
        QueryScriptVoid, 2, QueryScriptQuery, QueryScriptInteger);
    registry->RegisterFunction(Script_AttackArea, "AttackArea",
        QueryScriptVoid, 2, QueryScriptQuery, QueryScriptString);
    registry->RegisterFunction(Script_MoveToArea, "MoveToArea",
        QueryScriptVoid, 2, QueryScriptQuery, QueryScriptString);
    registry->RegisterFunction(Script_NearestObj, "NearestObj",
        QueryScriptObject, 2, QueryScriptQuery, QueryScriptPoint);
    registry->RegisterFunction(Script_NearestObj_2, "NearestObj",
        QueryScriptObject, 2, QueryScriptQuery, QueryScriptObject);
    registry->RegisterFunction(Script_NearestObj, "Query::NearestObj",
        QueryScriptObject, 2, QueryScriptQuery, QueryScriptPoint);
    registry->RegisterFunction(Script_NearestObj_2, "Query::NearestObj",
        QueryScriptObject, 2, QueryScriptQuery, QueryScriptObject);
    registry->RegisterFunction(Script_Query_AddToGroup, "Query::AddToGroup",
        QueryScriptVoid, 2, QueryScriptQuery, QueryScriptString);
    registry->RegisterFunction(Script_Query_RemoveFromGroup, "Query::RemoveFromGroup",
        QueryScriptVoid, 2, QueryScriptQuery, QueryScriptString);
    registry->RegisterFunction(Script_Query_RemoveFromAllGroups, "Query::RemoveFromAllGroups",
        QueryScriptVoid, 1, QueryScriptQuery);
    registry->RegisterFunction(Script_Query_Face, "Query::Face",
        QueryScriptVoid, 2, QueryScriptQuery, QueryScriptPoint);
    registry->RegisterFunction(Script_Query_SetFood, "Query::SetFood",
        QueryScriptVoid, 2, QueryScriptQuery, QueryScriptInteger);
    registry->RegisterFunction(Script_Query_InHolder, "Query::InHolder",
        QueryScriptInteger, 2, QueryScriptQuery, QueryScriptString);
    registry->RegisterFunction(Script_Query_AddToHolder, "Query::AddToHolder",
        QueryScriptVoid, 2, QueryScriptQuery, QueryScriptString);
    registry->RegisterFunction(Script_Query_GetAverageDirection, "Query::GetAverageDirection",
        QueryScriptPoint, 1, QueryScriptQuery);
    registry->RegisterFunction(Script_Query_SetParty, "Query::SetParty",
        QueryScriptVoid, 2, QueryScriptQuery, QueryScriptBoolean);
    registry->RegisterFunction(Script_Query_SetMessengerStatus, "Query::SetMessengerStatus",
        QueryScriptVoid, 2, QueryScriptQuery, QueryScriptBoolean);
    registry->RegisterFunction(Script_Query_SetFeeding, "Query::SetFeeding",
        QueryScriptVoid, 2, QueryScriptQuery, QueryScriptBoolean);
}
