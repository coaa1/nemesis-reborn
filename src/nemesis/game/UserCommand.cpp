#include "game/UserCommand.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/Object.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptObjectList.h"
#include "game/Command.h"
#include "game/CommandRegistry.h"
#include "game/Hero.h"
#include "game/Item.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjects.h"
#include "game/ScriptQueries.h"
#include "game/Ship.h"
#include "game/Transportation.h"
#include "game/Unit.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/XmlParser.h"
#include "ui/MapView.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/UserInput.h"
#include "world/MapObject.h"
#include "world/PackedByteGrid.h"
#include "world/RandomMapGenerator.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/list.h"
#include "stl/map.h"
#include "stl/memory.h"
#include "stl/string.h"

namespace
{
enum ItemUseMode
{
    UseWithoutTarget = 0,
    UseAtPosition = 1,
    UseOnTarget = 2
};

const unsigned int ShowOwnerAfterSuccessfulItemUse = 0x200000;

Logger* GetCommandLogger()
{
    if (!g_logger)
        g_logger = new Logger();
    return g_logger;
}

void UpdateCommandObjectCenter(const ScriptObjectList& group)
{
    unsigned int count = group.objectIds.size();
    g_commandObjectCenterX = 0;
    g_commandObjectCenterY = 0;
    for (unsigned short objectId : group.objectIds)
    {
        CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(objectId));
        if (!object)
        {
            --count;
            continue;
        }

        Point32 positionStorage;
        Point32 sumStorage;
        Point32 center = {static_cast<int>(g_commandObjectCenterX), static_cast<int>(g_commandObjectCenterY)};
        Point32* position = object->GetTargetPosition(&positionStorage);
        Point32* sum = center.Add(&sumStorage, position);
        g_commandObjectCenterX = sum->x;
        g_commandObjectCenterY = sum->y;
    }
    if (count)
    {
        g_commandObjectCenterX /= count;
        g_commandObjectCenterY /= count;
    }
}

const unsigned int kUnitObjectFlag = 0x400000;
const unsigned short kNoHolder = 0xffff;
const int kSubdivisionSpacing = 45;
const unsigned int kTerrainCellCenter = 32;
const unsigned int kTerrainCellShift = 6;
const unsigned int kTerrainWordShift = 8;
const unsigned int kTerrainCellsPerWord = 4;
const unsigned char kBlockedCommandTerrain = 13;
const unsigned int kBitsPerByte = 8;

enum CommandTransportMode
{
    kRejectCommandTransport = 0,
    kCheckCommandTerrain = 1,
    kMatchCommandTransport = 2
};

unsigned short GetCommandHolderId(CVXScriptObj* object)
{
    if (!object || !(object->dwFlags & kUnitObjectFlag))
        return kNoHolder;
    return static_cast<CVXUnit*>(object)->holderId;
}

CVXScriptObj* ResolveCommandScriptObject(unsigned short objectId)
{
    CHandleObject* object = static_cast<CHandleObject*>(ResolveHandle(objectId));
    if (!object)
        return nullptr;
    CObject* query = static_cast<CObject*>(object);
    return query ? static_cast<CVXScriptObj*>(query->CastTo(g_scriptObjClassName)) : nullptr;
}

enum CommandArgumentType
{
    ObjectListAndPointArguments = 5
};

const unsigned short InvalidObjectId = 0xffff;

template <class T>
static T* CastObject(void* handleObject, const char* className)
{
    CObject* object = static_cast<CHandleObject*>(handleObject);
    return object ? static_cast<T*>(object->CastTo(className)) : nullptr;
}

CVXShip* FindCarryingShip(const ScriptObjectList& selection)
{
    CVXUnit* passenger = CastObject<CVXUnit>(ResolveHandle(selection.objectIds.front()), g_unitClassName);
    if (!passenger || passenger->holderId == InvalidObjectId)
    {
        return nullptr;
    }
    return static_cast<CVXHolder*>(ResolveHandle(passenger->holderId))->GetShip();
}

void AddMissingObjects(stl::deque<unsigned short>& objectIds, const stl::deque<unsigned short>& additions)
{
    for (auto addition = additions.begin(); addition != additions.end(); ++addition)
    {
        if (stl::find(objectIds.begin(), objectIds.end(), *addition) == objectIds.end())
        {
            objectIds.push_back(*addition);
        }
    }
}

const unsigned short kInvalidObjectId = 0xffff;
const unsigned int kSetUnitFlagsObjectMask = 0x400000;
const unsigned int kCommandUnitFlag = 0x80000;
const unsigned int kScriptInstructionLimit = 0x0fffffff;
const unsigned int kFormationSpacing = 45;

enum CommandTargetMode
{
    NoCommandTarget,
    PositionCommandTarget,
    ObjectCommandTarget
};

CVXScriptObj* ResolveCommandObject(unsigned short objectId)
{
    CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(objectId));
    CObject* base = object;
    return base ? static_cast<CVXScriptObj*>(base->CastTo(g_scriptObjClassName)) : nullptr;
}

CVXCmd* ResolveCommandMethod(
    CVXScriptObj* object, CommandDefinition* command, const Point32& position, unsigned short targetId,
    unsigned int formationRadius, CommandTargetMode& targetMode)
{
    CVXCmd* method = nullptr;
    if (targetId != kInvalidObjectId)
    {
        method = DispatchCommandBySignatureType(object, command->actionName.c_str(), ObjectCommandTarget,
            static_cast<unsigned int>(targetId));
        targetMode = ObjectCommandTarget;
    }
    if (method)
    {
        return method;
    }

    Point32 adjustedPosition = position;
    if (command->adjustDestination)
    {
        AdjustCommandDestination(object, &adjustedPosition, formationRadius);
    }
    method = DispatchCommandBySignatureType(object, command->actionName.c_str(), PositionCommandTarget,
        adjustedPosition.x, adjustedPosition.y);
    targetMode = PositionCommandTarget;
    if (!method)
    {
        method = DispatchCommandBySignatureType(object, command->actionName.c_str(), NoCommandTarget);
        targetMode = NoCommandTarget;
    }
    return method;
}

void ReportUnresolvedCommand()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    if (g_logger->reportInvalidThread)
    {
        LogFormatted(g_logger, "\r\n ");
        if (!g_logger)
        {
            g_logger = new Logger;
        }
        LogFormattedWithContinuationPrefix(g_logger, "Cmd Not resolved to method");
    }
}

void ExecuteImmediateCommand(CVXScriptObj* object, CVXCmd* method, CommandDefinition* command)
{
    if (object->TryActivateItem(method))
    {
        g_commandParameterOverride = command->requirements;
        g_rolloverTextOverride = command->controlText;
        method->ExecuteScriptCall();
        g_commandParameterOverride = "";
        g_rolloverTextOverride = "";
    }
    delete method;
}

bool ShouldDispatchCommand(CVXScriptObj* object, CVXCmd* method, CommandDefinition* command)
{
    if (!command->interruptsCurrentCommand)
    {
        return true;
    }

    if (object->GetCommandCount() <= 1 && object->GetCommand(0)->method == "idle")
    {
        return true;
    }

    if (object->GetCommand(0)->command &&
        !object->GetCommand(0)->command->interruptsCurrentCommand && object->TryActivateItem(method))
    {
        object->StopScript(0, 0, 0);
        g_commandInterruptionScriptMode = 1;
        object->RunBehaviorScript(0, false);
        object->commands.push_front(method);
        object->StartCurrentCommand(0, false);
        g_commandInterruptionScriptMode = 0;
    }
    return false;
}

enum UserCommandSerializationFlags
{
    UserCommandModifier0 = 1,
    UserCommandModifier1 = 2,
    UserCommandHasX = 4,
    UserCommandHasY = 8,
    UserCommandHasHandle = 16
};

const int kUserCommandPlayerCount = 16;
const unsigned short kInvalidUserCommandHandle = 0xffff;

template<class T>
static T* CastObject(CObject* object, const char* className)
{
    return object ? static_cast<T*>(object->CastTo(className)) : nullptr;
}
}

const char* CVXCmdUseItem::GetClassName()
{
    return g_classNameCVXCmdUseItem;
}

void* CVXCmdUseItem::CastTo(const char* className)
{
    if (className == g_classNameCVXCmdUseItem)
        return this;
    return CVXCmdUser::CastTo(className);
}

void CVXCmdUseItem::Execute()
{
    CVXItem* item = static_cast<CVXItem*>(ResolveHandle(handle));
    if (!item)
    {
        if (GetCommandLogger()->reportInvalidThread)
        {
            LogFormatted(GetCommandLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetCommandLogger(), "No such Item!!!!");
        }
        return;
    }

    const char* error;
    if (item->HasFlag(UseWithoutTarget))
        error = item->Use();
    else if (item->HasFlag(UseOnTarget))
        error = item->UseOnObject(CVXCmdUser::handle);
    else if (item->HasFlag(UseAtPosition))
    {
        const Point32& position = x;
        error = item->UseAtPoint(position.x, position.y);
    }
    else
    {
        if (GetCommandLogger()->reportInvalidThread)
        {
            LogFormatted(GetCommandLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetCommandLogger(), "CAN'T RUN SCRIPT FOR THIS ITEM");
        }
        return;
    }

    if (!error && item->owner && (item->owner->dwFlags & ShowOwnerAfterSuccessfulItemUse))
        item->owner->SetVisible(1);
}

bool CVXCmdUseItem::CanUseWithoutTarget()
{
    CVXItem* item = static_cast<CVXItem*>(ResolveHandle(handle));
    return item && item->HasFlag(UseWithoutTarget);
}

void CVXCmdUseItem::Serialize(CVXPersistStream* archive)
{
    CVXCmdUser::Serialize(archive);
    XmlTagScope scope(archive, "CmdUseItem");
    archive->SerializeUShort(&handle, "handle");
}

void SubdivideScriptObjectList(ScriptObjectList* input, stl::list<ScriptObjectList>* output)
{
    ScriptObjectList remaining(*input);
    int count = static_cast<int>(input->objectIds.size());
    int distance;
    g_gameplayConfiguration->ReadInteger("GamePlay", "SubdivDelta", &distance);
    int minimumDistance = kSubdivisionSpacing * IntegerSquareRoot(input->objectIds.size() - 1);
    if (minimumDistance > distance)
        distance = kSubdivisionSpacing * IntegerSquareRoot(input->objectIds.size() - 1);
    else
        g_gameplayConfiguration->ReadInteger("GamePlay", "SubdivDelta", &distance);

    output->clear();
    while (count != 0)
    {
        output->push_front(ScriptObjectList());
        ScriptObjectList& group = output->front();
        int choice = g_game->randomGenerators[0].NextInt(0, count - 1);
        CVXScriptObj* seed = nullptr;
        if (choice != -1)
        {
            seed = ResolveCommandScriptObject(remaining.objectIds.front());
            group.objectIds.push_back(remaining.objectIds.front());
            remaining.objectIds.erase(remaining.objectIds.begin());
            --count;
        }

        unsigned short seedHolder = GetCommandHolderId(seed);
        for (auto current = remaining.objectIds.begin(); current != remaining.objectIds.end();)
        {
            CVXScriptObj* candidate = ResolveCommandScriptObject(*current);
            if (!candidate)
                continue;
            if ((candidate->dwFlags & kUnitObjectFlag) && GetCommandHolderId(candidate) == seedHolder)
            {
                unsigned int deltaX = static_cast<unsigned int>(seed->position.x) - candidate->position.x;
                unsigned int deltaY = static_cast<unsigned int>(seed->position.y) - candidate->position.y;
                if (IntegerSquareRoot(deltaX * deltaX + deltaY * deltaY) <= static_cast<unsigned int>(distance))
                {
                    group.objectIds.push_back(*current);
                    current = remaining.objectIds.erase(current);
                    --count;
                    continue;
                }
            }
            ++current;
        }
    }
}

void AdjustCommandDestination(CVXScriptObj* object, Point32* position, int radius)
{
    if (object && (object->dwFlags & kUnitObjectFlag) && GetCommandHolderId(object) != kNoHolder)
    {
        position->x += g_game->randomGenerators[0].NextInt(-radius, radius);
        position->y += g_game->randomGenerators[0].NextInt(-radius, radius);
    }
    else
    {
        position->x += object->position.x - g_commandObjectCenterX;
        position->y += object->position.y - g_commandObjectCenterY;
    }

    Rect32 bounds;
    const Rect32& projectedBounds = g_mapView->projectedMapBounds;
    Rect32* terrainBounds = g_mapView->UnprojectTerrainBounds(
        &bounds, projectedBounds.left, projectedBounds.top, projectedBounds.right, projectedBounds.bottom);
    if (position->x < terrainBounds->left)
        position->x = terrainBounds->left;
    if (position->x > terrainBounds->right)
        position->x = terrainBounds->right;
    if (position->y < terrainBounds->top)
        position->y = terrainBounds->top;
    if (position->y > terrainBounds->bottom)
        position->y = terrainBounds->bottom;
}

// Compiler gap: not proven equal to the original (different: 158 of 203 trials agree. First difference: return value: original 0x90, rebuilt 0x0). The game runs the original machine code for this function.
void IssueUnboardCommand(ScriptObjectList* selection, Point32 position, int queued)
{
    if (selection->objectIds.empty())
    {
        return;
    }

    CVXShip* ship = FindCarryingShip(*selection);
    if (!ship)
    {
        return;
    }

    ScriptObjectList passengers(*selection);
    for (auto selectedId = selection->objectIds.begin(); selectedId != selection->objectIds.end(); ++selectedId)
    {
        if (CVXHero* hero = CastObject<CVXHero>(ResolveHandle(*selectedId), g_heroClassName))
        {
            AddMissingObjects(passengers.objectIds, hero->army.objectIds);
        }
    }

    CVXCmd* command =
        DispatchCommandBySignatureType(ship, "unboard", ObjectListAndPointArguments, &passengers, position);
    if (queued)
    {
        ship->GiveCommand(command, 1);
    }
    else
    {
        ship->AddCommand(command, 0);
    }
}

bool CheckCommandTransportEligibility(
    CVXShip* expectedTransport, int mode, unsigned int objectId,
    unsigned int x, unsigned int y, bool* available)
{
    *available = true;
    if (mode == kRejectCommandTransport)
        return false;
    if (mode == kCheckCommandTerrain)
    {
        const PackedGrid64x8& terrain = g_world->terrainView->terrainGrid;
        unsigned int adjustedX = x + kTerrainCellCenter;
        unsigned int adjustedY = y + kTerrainCellCenter;
        unsigned int cell = terrain.data[
            (adjustedY >> kTerrainCellShift) * terrain.rowStrideWords + (adjustedX >> kTerrainWordShift)];
        unsigned int shift = ((adjustedX >> kTerrainCellShift) & (kTerrainCellsPerWord - 1)) * kBitsPerByte;
        return static_cast<unsigned char>(cell >> shift) != kBlockedCommandTerrain;
    }
    if (mode != kMatchCommandTransport)
        return true;

    CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(objectId));
    if (!object)
        return true;
    if (object->definition->usesWaterApproach != 0)
        return false;
    CObject* query = static_cast<CObject*>(object);
    if (!query)
        return true;
    CVXUnit* unit = static_cast<CVXUnit*>(query->CastTo(g_unitClassName));
    if (unit)
    {
        CVXHolder* holder = static_cast<CVXHolder*>(ResolveHandle(unit->holderId));
        if (holder && holder->GetShip() != expectedTransport)
            return false;
        *available = holder == nullptr;
    }
    return true;
}

// Compiler gap: not proven equal to the original (different: 220 of 221 trials agree. First difference: call #16 to 005f92d0: stack argument 2 is 0x10289000 in the original, 0x1 in the rebuilt). The game runs the original machine code for this function.
void ExecuteObjectListCommand(
    ScriptObjectList* selection, CommandDefinition* command, Point32* position,
    unsigned short* targetId, unsigned int* queueFlags, unsigned char* scriptFlag, unsigned int depth)
{
    if (selection->objectIds.empty())
    {
        return;
    }

    for (auto objectId = selection->objectIds.begin(); objectId != selection->objectIds.end(); ++objectId)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*objectId));
        if (unit && (unit->dwFlags & kSetUnitFlagsObjectMask))
        {
            unit->SetUnitFlags(kCommandUnitFlag, 1);
        }
    }

    if (command->targetlessSubmissionEnabled)
    {
        ScriptObjectList* eligible = new ScriptObjectList;
        for (auto objectId = selection->objectIds.begin(); objectId != selection->objectIds.end(); ++objectId)
        {
            CVXScriptObj* object = ResolveCommandObject(*objectId);
            if (object && object->CanExecuteCommand(command->index))
            {
                eligible->objectIds.push_back(*objectId);
            }
        }

        g_commandParameterOverride = command->requirements;
        g_rolloverTextOverride = command->controlText;
        ScriptObjectReference target = {*targetId, 0};
        ScriptInterpreter interpreter(
            command->targetlessSubmissionEnabled, eligible, position->x, position->y, target,
            static_cast<unsigned char>(*queueFlags), *scriptFlag, depth + 1, 1);
        interpreter.Execute(kScriptInstructionLimit, nullptr, 0);
        g_commandParameterOverride = "";
        g_rolloverTextOverride = "";
        return;
    }

    unsigned int formationRadius = IntegerSquareRoot(selection->objectIds.size() - 1) * kFormationSpacing;
    bool transportChecked = false;
    bool transportAllowed = true;
    bool unboardRequired = false;
    CVXShip* transport = nullptr;
    CVXMapObj* firstObject = static_cast<CVXMapObj*>(ResolveHandle(selection->objectIds.front()));
    CObject* firstBase = firstObject;
    CVXUnit* firstUnit = firstBase ? static_cast<CVXUnit*>(firstBase->CastTo(g_unitClassName)) : nullptr;
    if (firstUnit && firstUnit->holderId != kInvalidObjectId)
    {
        transport = static_cast<CVXHolder*>(ResolveHandle(firstUnit->holderId))->GetShip();
    }

    for (auto objectId = selection->objectIds.begin(); objectId != selection->objectIds.end(); ++objectId)
    {
        CVXScriptObj* object = ResolveCommandObject(*objectId);
        if (!object || !object->CanExecuteCommand(command->index))
        {
            continue;
        }

        CommandTargetMode targetMode = NoCommandTarget;
        CVXCmd* method = ResolveCommandMethod(object, command, *position, *targetId, formationRadius, targetMode);
        if (!method)
        {
            ReportUnresolvedCommand();
            continue;
        }

        method->command = command;
        if (command->executeImmediately)
        {
            ExecuteImmediateCommand(object, method, command);
            continue;
        }
        if (!ShouldDispatchCommand(object, method, command))
        {
            continue;
        }

        if (!transportChecked)
        {
            transportChecked = true;
            transportAllowed = true;
            if (!command->interruptsCurrentCommand && transport)
            {
                transportAllowed = CheckCommandTransportEligibility(
                    transport, targetMode, *targetId, position->x, position->y, &unboardRequired);
            }
            if (!transportAllowed)
            {
                continue;
            }

            if (unboardRequired)
            {
                if (targetMode == ObjectCommandTarget)
                {
                    CVXMapObj* target = static_cast<CVXMapObj*>(ResolveHandle(*targetId));
                    IssueUnboardCommand(selection, target->position, *queueFlags);
                }
                else if (targetMode == PositionCommandTarget)
                {
                    IssueUnboardCommand(selection, *position, *queueFlags);
                }
            }
        }

        if (transportAllowed)
        {
            object->GiveCommand(method, command->multipleTrainingEnabled ? 0 : *queueFlags);
        }
    }
}

void ExecuteObjectCommand(
    unsigned short objectId, CommandDefinition* command, Point32* position, unsigned short* targetId,
    unsigned int* queueFlags, unsigned char* scriptFlag, unsigned int depth)
{
    ScriptObjectList selection;
    selection.objectIds.push_back(objectId);
    ExecuteObjectListCommand(&selection, command, position, targetId, queueFlags, scriptFlag, depth);
}

void ExecuteObjectListDefaultCommand(ScriptObjectList* selection, Point32* position, unsigned short* targetId,
    unsigned int* queueFlags, unsigned char* scriptFlag, unsigned int depth)
{
    if (selection->objectIds.empty())
        return;

    stl::list<ScriptObjectList> groups;
    SubdivideScriptObjectList(selection, &groups);
    stl::map<stl::string, ScriptObjectList> partitions;
    while (!groups.empty())
    {
        ScriptObjectList& group = groups.front();
        UpdateCommandObjectCenter(group);
        partitions.clear();
        for (unsigned short objectId : group.objectIds)
        {
            CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(objectId));
            stl::string name(object->definition->className.c_str());
            auto partition = partitions.lower_bound(name);
            if (partition == partitions.end() || name < partition->first)
                partition = partitions.insert(partition, stl::make_pair(name, ScriptObjectList(1)));
            partition->second.objectIds.push_back(objectId);
        }

        CVXScriptObj* target = static_cast<CVXScriptObj*>(ResolveHandle(*targetId));
        for (auto& partition : partitions)
        {
            g_objectClassRegistry->classes.find(stl::string(partition.first.c_str()));
            CVXScriptObj* representative =
                static_cast<CVXScriptObj*>(ResolveHandle(partition.second.objectIds.front()));
            CommandMatch match = g_commandCatalog->FindAvailableCommand(representative, target, position,
                reinterpret_cast<unsigned int*>(scriptFlag));
            if (match.command)
                ExecuteObjectListCommand(&partition.second, match.command, position, targetId,
                    queueFlags, scriptFlag, depth);
        }
        groups.pop_front();
    }
}

const char* CVXCmdUser::GetClassName()
{
    return g_cmdUserClassName;
}

__declspec(noinline) void* CVXCmdUser::CastTo(const char* className)
{
    if (className == g_cmdUserClassName)
        return this;
    return CObject::CastTo(className);
}

void CVXCmdUser::Serialize(CVXPersistStream* archive)
{
    {
        XmlTagScope baseScope(archive, "CmdBase");
        signed char playerId;
        if (!archive->loading)
        {
            playerId = static_cast<signed char>(player->playerIndex);
            archive->SerializeSChar(&playerId, "playerid");
        }
        else
        {
            archive->SerializeSChar(&playerId, "playerid");
            player = playerId < kUserCommandPlayerCount ? &g_game->players[playerId] : nullptr;
        }
    }

    XmlTagScope userScope(archive, "CmdUser");
    unsigned short coordinateX = static_cast<unsigned short>(x.x);
    unsigned short coordinateY = static_cast<unsigned short>(x.y);
    unsigned char modifiers;

    if (!archive->loading)
    {
        modifiers = static_cast<unsigned char>((modifier1 << 1) | modifier0);
        if (coordinateX != 0)
            modifiers |= UserCommandHasX;
        if (coordinateY != 0)
            modifiers |= UserCommandHasY;
        if (handle != kInvalidUserCommandHandle)
            modifiers |= UserCommandHasHandle;
        archive->SerializeUChar(&modifiers, "modifiers");
    }
    else
    {
        archive->SerializeUChar(&modifiers, "modifiers");
        coordinateX = 0;
        coordinateY = 0;
        modifier0 = modifiers & UserCommandModifier0;
        modifier1 = (modifiers & UserCommandModifier1) >> 1;
        handle = kInvalidUserCommandHandle;
    }

    if (modifiers & UserCommandHasX)
        archive->SerializeUShort(&coordinateX, kCoordinateXText);
    if (modifiers & UserCommandHasY)
        archive->SerializeUShort(&coordinateY, kCoordinateYText);
    if (modifiers & UserCommandHasHandle)
        archive->SerializeUShort(&handle, "handle");

    x.y = static_cast<short>(coordinateY);
    x.x = static_cast<short>(coordinateX);
}

const char* CVXCmdDefault::GetClassName()
{
    return kCmdDefaultRuntimeName;
}

void* CVXCmdDefault::CastTo(const char* className)
{
    if (className == kCmdDefaultRuntimeName || className == g_cmdUserClassName)
        return this;
    return CObject::CastTo(className);
}

void CVXCmdDefault::Execute()
{
    player->selection.Revalidate();
    if (player->selection.unitHandles.empty())
        return;

    ScriptObjectList selection;
    player->selection.CopySelectedObjectIds(&selection);
    unsigned int queueFlags = modifier1;
    unsigned int scriptFlag = modifier0;
    Point32& position = x;
    ExecuteObjectListDefaultCommand(&selection, &position, &handle, &queueFlags,
        reinterpret_cast<unsigned char*>(&scriptFlag), player->playerIndex);
    ReportScriptError(&selection, this, 0);
    g_userInput->UpdateSelection(1);
}

void CVXCmdDefault::Serialize(CVXPersistStream* archive)
{
    CVXCmdUser::Serialize(archive);
}

void __fastcall DestroyObjectListCommandWorkspace(stl::pair<stl::string, ScriptObjectList>* workspace)
{
    workspace->second.CVXPersistent::~CVXPersistent();
    workspace->second.objectIds.~deque();
    workspace->first.~string();
}
