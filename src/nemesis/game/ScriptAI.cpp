#include "game/ScriptAI.h"

#include "base/Geometry.h"
#include "base/Logger.h"
#include "base/StandardContainers.h"
#include "editor/ConversationEditor.h"
#include "engine/ScriptArguments.h"
#include "engine/ScriptArrays.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptLibrary.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/AI.h"
#include "game/AIExecution.h"
#include "game/AISpatialEvaluation.h"
#include "game/ArmySquad.h"
#include "game/Command.h"
#include "game/CounterUnitTable.h"
#include "game/FlyingUnit.h"
#include "game/Gaika.h"
#include "game/GaikaState.h"
#include "game/GlobalAI.h"
#include "game/NamedQuery.h"
#include "game/Party.h"
#include "game/PlayerState.h"
#include "game/Query.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptExecution.h"
#include "game/ScriptGaika.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "game/ScriptQueries.h"
#include "game/Settlement.h"
#include "game/SiegePlan.h"
#include "game/Squad.h"
#include "game/Unit.h"
#include "platform/DirectoryEnumerator.h"
#include "resource/HandleObject.h"
#include "ui/GameConsole.h"
#include "ui/GameMenu.h"
#include "ui/NotificationManager.h"
#include "ui/ScriptInterface.h"
#include "ui/UserInput.h"
#include "world/CircleUnionRegion.h"
#include "world/MapObject.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/map.h"
#include "stl/memory.h"
#include "stl/set.h"
#include "stl/string.h"

namespace
{
enum
{
    MaxAIHelperParameters = 7,
    ScriptVoidType = 0,
    ScriptBoolType = 7,
    ScriptStringType = 11
};

template<unsigned int ParameterCount>
static int RunAIHelperFromStack(ScriptStack& stack)
{
    ScriptString* arguments[ParameterCount + 2];
    for (int index = ParameterCount + 1; index >= 0; --index)
    {
        arguments[index] = stack.PopString();
    }

    const char* parameters[MaxAIHelperParameters];
    for (unsigned int index = 0; index < MaxAIHelperParameters; ++index)
    {
        parameters[index] = index < ParameterCount ? arguments[index + 2]->text : kEmptyTextLiteral;
    }

    g_aiHelper->RunAIHelper(arguments[0]->text, arguments[1]->text, ParameterCount,
        parameters[0], parameters[1], parameters[2], parameters[3], parameters[4], parameters[5], parameters[6]);
    ReleaseScriptString(arguments[1]);
    ReleaseScriptString(arguments[0]);
    for (unsigned int index = 0; index < ParameterCount; ++index)
    {
        ReleaseScriptString(arguments[index + 2]);
    }
    return 0;
}

enum ScriptBindingType
{
    ScriptVoid = 0,
    ScriptBoolean = 7,
    ScriptStringValue = 11,
    ScriptObjectListValue = 23
};

const int PlayerCount = 16;
const unsigned int AnyAIScriptSlot = 0xffffffffu;
const int WaterRegionCategory = 1;
const unsigned int SquadPlayerBitCount = 4;
const unsigned int SquadPlayerMask = PlayerCount - 1;
const unsigned int SquadIndexMask = 4095;
const unsigned short NullScriptObjectHandle = 0xffff;

Logger* GetScriptAILogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

CVXAI* GetPlayerAI(const PlayerState& player)
{
    return static_cast<CVXAI*>(static_cast<void*>(player.ai));
}

stl::deque<unsigned int>::iterator SquadListEnd(const SquadList& list)
{
    return list.squads ? list.squads->end() : g_emptyUintDequeIterator;
}

const int kPlayerCount = 16;

PlayerState* GetEmbeddedPlayer(int index)
{
    return index < kPlayerCount ? &g_game->players[index] : nullptr;
}

const unsigned short SCRIPT_STRING_VALUE = 11;

void PushScriptString(ScriptStack& stack, const char* text)
{
    stack.Push(CreateScriptString(text));
    stack.PushCleanupRecord(SCRIPT_STRING_VALUE);
}

void PushScriptString(ScriptStack& stack, ScriptString* string)
{
    stack.Push(string);
    unsigned char* record = stack.top;
    unsigned short distance = g_scriptVM->lastCleanupRecord
        ? static_cast<unsigned short>(record - g_scriptVM->lastCleanupRecord) : 0;
    stack.Push(distance);
    stack.Push(static_cast<unsigned short>(11));
    g_scriptVM->lastCleanupRecord = record;
}

void PrintArmyUnitCount(CVXArmy* army, const char* name)
{
    int count = army->GetProperty(name);
    if (count)
        PrintConsoleFormatted(g_game->console, "  %s: %d\n", name, count);
}

enum
{
    ScriptStringValueType = 11,
    NeutralPlayerIndex = 15
};

enum
{
    PlayerSlotCount = 16
};

constexpr unsigned int kPlayerIdentifierMask = 0xf;
constexpr unsigned int kSquadIdentifierShift = 4;

enum
{
    SquadCommandsLocked = 1,
    SquadCommandsUpdating = 8,
    UnitCommandFlag = 0x80000,
    StopSquadCommandIteration = 0x1000000,
    SendSquadOrder = 1,
    TrainOrder = 2
};

ArmySquad* FindScriptSquad(unsigned int handle)
{
    unsigned short squadHandle = static_cast<unsigned short>(handle);
    return GetPlayerSquad(squadHandle & 15, squadHandle >> 4);
}

class ScopedPoppedScriptString
{
public:
    explicit ScopedPoppedScriptString(ScriptStack& stack) : string(stack.PopString())
    {
    }

    ~ScopedPoppedScriptString()
    {
        ReleaseScriptString(string);
    }

    const char* Text() const
    {
        return string->text;
    }

private:
    ScopedPoppedScriptString(const ScopedPoppedScriptString&);
    ScopedPoppedScriptString& operator=(const ScopedPoppedScriptString&);
    ScriptString* string;
};

unsigned int ScriptReferenceToken(const ScriptObjectReference& reference)
{
    return reference.handle | (reference.offset << 16);
}

ScriptObjectList* ResolvePoppedList(ScriptStack& stack, const ScriptObjectReference& reference)
{
    stack.Push(reference);
    return stack.PopObject<ScriptObjectList>();
}

void ReleaseObjectList(ScriptObjectList* list)
{
    if (list && --list->referenceCount == 0 && list->owned == 0)
    {
        delete list;
    }
}

enum SquadFlag
{
    SquadFlagCommandsLocked = 0x1,
    SquadFlagCommandsUpdating = 0x8
};

// How DispatchCommandBySignatureType reads the arguments that follow the command name.
enum CommandArgumentType
{
    CommandWithoutArgument = 0,
    CommandWithObject = 2
};

const unsigned int UnitUnderSquadCommand = 0x80000;
const unsigned int MapObjectEndsSquadCommand = 0x1000000;

// Owns a string popped from the script stack and releases it on every way out.
class ScopedScriptString
{
public:
    explicit ScopedScriptString(ScriptString* ownedString) : string(ownedString)
    {
    }

    ~ScopedScriptString()
    {
        ReleaseScriptString(string);
    }

    const char* Text() const
    {
        return string->text;
    }

private:
    ScopedScriptString(const ScopedScriptString&);
    ScopedScriptString& operator=(const ScopedScriptString&);

    ScriptString* string;
};

// A squad reference holds the player in its low four bits and the squad index above them.
ArmySquad* PopSquad(ScriptStack& stack)
{
    const int playerBits = 4;
    const int playerMask = (1 << playerBits) - 1;
    unsigned short reference = static_cast<unsigned short>(stack.Pop<unsigned int>());
    return GetPlayerSquad(reference & playerMask, reference >> playerBits);
}

bool AcceptsCommands(const ArmySquad* squad)
{
    return squad && !(squad->flags & SquadFlagCommandsLocked);
}

void BeginSquadCommand(ArmySquad* squad, int state, unsigned short flags)
{
    squad->state = static_cast<unsigned short>(state);
    squad->stateSetTime = g_game->commandTime;
    squad->flags = flags | SquadFlagCommandsUpdating;
}

void PrepareForSquadCommand(CVXUnit* unit)
{
    unit->ClearCommands(false);
    unit->SetUnitFlags(UnitUnderSquadCommand, true);
}

void ReplaceCurrentCommand(CVXUnit* unit, CVXCmd* command)
{
    unit->AddCommand(command, false);
    unit->RemoveCommand(0);
}

const unsigned int AllObjectFlags = 0xffffffffu;
const unsigned int UnitObjectFlag = 0x400000u;
const unsigned int UnitStrengthMask = 0xffffu;
const int SpatialCellSize = 256;
const int SpatialRowCells = 128;

enum CircleClassification
{
    CircleOverlaps = 1,
    CircleContains = 2
};

bool IsAIProfile(const char* profile)
{
    return stl::find(g_aiProfileNamesBegin, g_aiProfileNamesEnd, profile) != g_aiProfileNamesEnd;
}

const int kPlayerLimit = 16;
const int kTrainingOpponentLimit = 8;
const unsigned int kTrainingSquadSampleSize = 8;
const unsigned int kTrainingOpponentRelation = 4;
const unsigned short kExcludedTrainingSquadFlag = 4;
const unsigned int kExcludedTrainingMaximumFlag = 0x01000000;
const int kInitialTrainingMaximum = 1;
const int kTrainingLevelThreshold = 5;
const int kOpponentAverageAllowance = 4;
const int kPlayerAverageAllowance = 5;

bool IsTrainingSquad(const ArmySquad* squad)
{
    return squad->evaluation != 0 &&
        squad->units.objectIds.size() >= kTrainingSquadSampleSize &&
        !(squad->flags & kExcludedTrainingSquadFlag);
}

void SampleTrainingSquad(ArmySquad* squad, int& totalLevel, int& unitCount, int* maximumLevel)
{
    for (unsigned int index = 0;
         index < stl::min(squad->units.objectIds.size(), kTrainingSquadSampleSize); ++index)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(squad->units.objectIds[index]));
        if (IsNullOrDead(unit))
            continue;

        totalLevel += static_cast<int>(unit->GetLevel());
        ++unitCount;
        if (maximumLevel && (!unit || !(unit->dwFlags & kExcludedTrainingMaximumFlag)) &&
            static_cast<int>(unit->GetLevel()) > *maximumLevel)
        {
            *maximumLevel = static_cast<int>(unit->GetLevel());
        }
    }
}

// Prefers the script in the directory named after the player's AI and falls back to the common one.
void SelectAIScriptPath(int playerIndex, const char* scriptName)
{
    if (playerIndex < kPlayerCount)
    {
        const CVXAI* ai = g_game->players[playerIndex].ai;
        if (ai && ai->name.c_str()[0])
        {
            strcpy(g_aiScriptPathSuffix, ai->name.c_str());
            strcat(g_aiScriptPathSuffix, kDirectorySlashSuffix);
            strcat(g_aiScriptPathSuffix, scriptName);
            if (g_scriptLibrary->FindScript(g_aiScriptPathBuffer))
                return;
        }
    }
    strcpy(g_aiScriptPathSuffix, scriptName);
}

const int kAIPlayerCount = 16;

// Leaves the path of the player's own variant of the script in the path buffer.
bool SelectPlayerAIScript(const PlayerState* player, const char* scriptName)
{
    if (!player || !player->ai)
        return false;

    const char* aiName = player->ai->name.c_str();
    if (!*aiName)
        return false;

    strcpy(g_aiScriptPathSuffix, aiName);
    strcat(g_aiScriptPathSuffix, kDirectorySlashSuffix);
    strcat(g_aiScriptPathSuffix, scriptName);
    return g_scriptLibrary->FindScript(g_aiScriptPathBuffer) != 0;
}

// Prefers the variant of the player's AI over the common script; the path buffer receives the choice.
bool SelectAIScript(int playerIndex, const char* scriptName)
{
    if (!SelectPlayerAIScript(GetEmbeddedPlayer(playerIndex), scriptName))
        strcpy(g_aiScriptPathSuffix, scriptName);
    return g_scriptLibrary->FindScript(g_aiScriptPathBuffer) != 0;
}

void LogUnknownAIScript()
{
    if (!GetScriptAILogger()->reportInvalidThread)
        return;

    LogFormatted(GetScriptAILogger(), "\r\n ");
    LogFormattedWithContinuationPrefix(GetScriptAILogger(), "Unknown script: %s", g_aiScriptPathBuffer);
}

const unsigned int kSquadPlayerMask = 0xf;

// Completes the script path with the variant from the directory named after the player's AI, if there is one.
bool SelectPersonalAIScript(const PlayerState* player, const char* scriptName)
{
    if (!player)
        return false;
    const CVXAI* ai = player->ai;
    if (!ai || !*ai->name.c_str())
        return false;

    strcpy(g_aiScriptPathSuffix, ai->name.c_str());
    strcat(g_aiScriptPathSuffix, kDirectorySlashSuffix);
    strcat(g_aiScriptPathSuffix, scriptName);
    return g_scriptLibrary->FindScript(g_aiScriptPathBuffer) != 0;
}

// Leaves the path of the script to run in g_aiScriptPathBuffer; reports a script that does not exist.
bool SelectAIScript(const PlayerState* player, const char* scriptName)
{
    if (!SelectPersonalAIScript(player, scriptName))
        strcpy(g_aiScriptPathSuffix, scriptName);
    if (g_scriptLibrary->FindScript(g_aiScriptPathBuffer))
        return true;

    LogUnknownAIScript();
    return false;
}

// Player ids in scripts start at 1.
PlayerState* FindPlayerByScriptId(int playerId)
{
    int playerIndex = playerId - 1;
    return playerIndex < kAIPlayerCount ? &g_game->players[playerIndex] : 0;
}

// Lets a script write its result into a local variable for as long as the handle lives.
struct AIScriptResultHandle
{
    explicit AIScriptResultHandle(int& scriptResult)
    {
        unsigned short allocatedHandle;
        reference.handle = *AllocateAsyncHandle(&allocatedHandle, &scriptResult);
        reference.offset = 0;
    }

    ~AIScriptResultHandle()
    {
        ReleaseHandle(reference.handle);
    }

    ScriptObjectReference reference;

private:
    AIScriptResultHandle(const AIScriptResultHandle&);
    AIScriptResultHandle& operator=(const AIScriptResultHandle&);
};

// Puts the path below the directory of the player's AI into g_aiScriptPathBuffer and tells whether that script exists.
bool SelectScriptOfPlayerAI(int playerId, const char* scriptName)
{
    PlayerState* player = g_game->GetPlayerByIndex(playerId - 1);
    CVXAI* ai = player ? player->ai : 0;
    if (!ai || !ai->name.c_str()[0])
        return false;

    strcpy(g_aiScriptPathSuffix, ai->name.c_str());
    strcat(g_aiScriptPathSuffix, kDirectorySlashSuffix);
    strcat(g_aiScriptPathSuffix, scriptName);
    return g_scriptLibrary->FindScript(g_aiScriptPathBuffer) != 0;
}

// Leaves the path of the script in g_aiScriptPathBuffer; a script of the player's own AI hides the common one.
bool FindAIScript(int playerId, const char* scriptName)
{
    if (!SelectScriptOfPlayerAI(playerId, scriptName))
        strcpy(g_aiScriptPathSuffix, scriptName);
    return g_scriptLibrary->FindScript(g_aiScriptPathBuffer) != 0;
}

const int kMaximumPlayerCount = 16;
const unsigned int kVariableBitIndexMask = 31;

// Lets a script write its result into a local variable for as long as this object lives.
class CopyableAIScriptResultHandle
{
public:
    explicit CopyableAIScriptResultHandle(int& scriptResult)
    {
        unsigned short allocatedHandle;
        reference.handle = *AllocateAsyncHandle(&allocatedHandle, &scriptResult);
        reference.offset = 0;
    }

    ~CopyableAIScriptResultHandle()
    {
        ReleaseHandle(reference.handle);
    }

    ScriptObjectReference reference;
};

// Leaves the path of the player's own version of the script in the path buffer, if there is one.
bool FindPlayerAIScript(int playerId, const char* scriptName)
{
    PlayerState* player = g_game->GetPlayerByIndex(playerId - 1);
    if (!player || !player->ai)
        return false;

    const char* aiName = player->ai->name.c_str();
    if (!*aiName)
        return false;

    strcpy(g_aiScriptPathSuffix, aiName);
    strcat(g_aiScriptPathSuffix, kDirectorySlashSuffix);
    strcat(g_aiScriptPathSuffix, scriptName);
    return g_scriptLibrary->FindScript(g_aiScriptPathBuffer) != 0;
}

// Leaves the path of the script to run in the path buffer: the player's own version goes before the common one.
bool FindPlayerOrCommonAIScript(int playerId, const char* scriptName)
{
    if (!FindPlayerAIScript(playerId, scriptName))
        strcpy(g_aiScriptPathSuffix, scriptName);
    return g_scriptLibrary->FindScript(g_aiScriptPathBuffer) != 0;
}

// The AI of the player, or null when there is none or the variable does not exist.
CVXAI* FindAIWithVariableByPlayerId(int playerId, int variable)
{
    int playerIndex = playerId - 1;
    if (variable >= static_cast<int>(g_aiVariableCount) || playerIndex >= kMaximumPlayerCount)
        return 0;
    return g_game->players[playerIndex].ai;
}

// The AI that owns the variable, or null when the player has no AI or the variable does not exist.
CVXAI* FindAIWithVariableByPlayerIndex(int playerIndex, int variable)
{
    if (variable >= static_cast<int>(g_aiVariableCount) || playerIndex >= kPlayerCount)
        return 0;
    return g_game->players[playerIndex].ai;
}

const unsigned int kAIAllFlags = 0xffff;
const unsigned int kAIComing = 1;
const unsigned int kAILeaving = 2;
const unsigned int kAIStaying = 4;
const unsigned int kAIOwn = 1;
const unsigned int kAIAlly = 2;
const unsigned int kAIEnemy = 4;
const unsigned int kAIFriendly = kAIOwn | kAIAlly;
const unsigned int kScenarioNoAI = 1;
const unsigned int kScenarioAdventureChooser = 2;
const unsigned int kScenarioPeaceful = 4;
const unsigned int kScenarioWantDruids = 16;

void RegisterAIScriptBinding(int (*callback)(ScriptStack&), const char* name, const char* signature)
{
    g_scriptRegistry.RegisterFunctionFromSignature(reinterpret_cast<unsigned int>(callback), name,
        reinterpret_cast<const unsigned char*>(signature));
}
}

int Script_RunAIHelper(ScriptStack& stack)
{
    return RunAIHelperFromStack<0>(stack);
}

int Script_RunAIHelper_2(ScriptStack& stack)
{
    return RunAIHelperFromStack<1>(stack);
}

int Script_RunAIHelper_3(ScriptStack& stack)
{
    return RunAIHelperFromStack<2>(stack);
}

int Script_RunAIHelper_4(ScriptStack& stack)
{
    return RunAIHelperFromStack<3>(stack);
}

int Script_RunAIHelper_5(ScriptStack& stack)
{
    return RunAIHelperFromStack<4>(stack);
}

int Script_RunAIHelper_6(ScriptStack& stack)
{
    return RunAIHelperFromStack<5>(stack);
}

int Script_RunAIHelper_7(ScriptStack& stack)
{
    return RunAIHelperFromStack<6>(stack);
}

int Script_RunAIHelper_8(ScriptStack& stack)
{
    return RunAIHelperFromStack<7>(stack);
}

int Script_StopAIHelper(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    g_aiHelper->StopAIHelper(name->text);
    ReleaseScriptString(name);
    return 0;
}

int Script_IsAIHelperRunning(ScriptStack& stack)
{
    ScriptString* argument = stack.PopString();
    bool running;
    {
        stl::string name(argument->text);
        running = g_aiHelper->helperIds.find(name) != g_aiHelper->helperIds.end();
    }
    stack.Push(running);
    ReleaseScriptString(argument);
    return 0;
}

int RegisterAIHelperScriptFunctions(ScriptBindingRegistry* registry)
{
    registry->RegisterFunction(Script_RunAIHelper, "RunAIHelper", ScriptVoid, 2,
        ScriptStringValue, ScriptStringValue);
    registry->RegisterFunction(Script_RunAIHelper_2, "RunAIHelper", ScriptVoid, 3,
        ScriptStringValue, ScriptStringValue, ScriptStringValue);
    registry->RegisterFunction(Script_RunAIHelper_3, "RunAIHelper", ScriptVoid, 4,
        ScriptStringValue, ScriptStringValue, ScriptStringValue, ScriptStringValue);
    registry->RegisterFunction(Script_RunAIHelper_4, "RunAIHelper", ScriptVoid, 5,
        ScriptStringValue, ScriptStringValue, ScriptStringValue, ScriptStringValue, ScriptStringValue);
    registry->RegisterFunction(Script_RunAIHelper_5, "RunAIHelper", ScriptVoid, 6,
        ScriptStringValue, ScriptStringValue, ScriptStringValue, ScriptStringValue, ScriptStringValue,
        ScriptStringValue);
    registry->RegisterFunction(Script_RunAIHelper_6, "RunAIHelper", ScriptVoid, 7,
        ScriptStringValue, ScriptStringValue, ScriptStringValue, ScriptStringValue, ScriptStringValue,
        ScriptStringValue, ScriptStringValue);
    registry->RegisterFunction(Script_RunAIHelper_7, "RunAIHelper", ScriptVoid, 8,
        ScriptStringValue, ScriptStringValue, ScriptStringValue, ScriptStringValue, ScriptStringValue,
        ScriptStringValue, ScriptStringValue, ScriptStringValue);
    registry->RegisterFunction(Script_RunAIHelper_8, "RunAIHelper", ScriptVoid, 9,
        ScriptStringValue, ScriptStringValue, ScriptStringValue, ScriptStringValue, ScriptStringValue,
        ScriptStringValue, ScriptStringValue, ScriptStringValue, ScriptStringValue);
    registry->RegisterFunction(Script_StopAIHelper, "StopAIHelper", ScriptVoid, 1, ScriptStringValue);
    registry->RegisterFunction(Script_IsAIHelperRunning, "IsAIHelperRunning", ScriptBoolean, 1, ScriptStringValue);
    return 0;
}

int Script_GAIKA_Dump(ScriptStack& stack)
{
    DumpAISettlement(stack.Pop<unsigned int>());
    return 0;
}

int Script_Squad_Dump(ScriptStack& stack)
{
    unsigned int squadId = stack.Pop<unsigned int>();
    if (squadId)
        DumpSquad(PackedSquadId(static_cast<unsigned short>(squadId)));
    return 0;
}

// Compiler gap: not proven equal to the original (different: 80 of 229 trials agree. First difference: call #1 to 006b4c00: stack argument 1 is 0x1000c400 in the original, 0x1001c400 in the rebuilt). The game runs the original machine code for this function.
int Script_SquadList_Dump(ScriptStack& stack)
{
    ScriptSquadList* list = GetSquadList(stack.Pop<int>());
    if (!list || !list->valid)
    {
        return 0;
    }

    while (list->current != SquadListEnd(list->squads))
    {
        DumpSquad(PackedSquadId(list->GetCurrentSquadId()));
        if (list->current == SquadListEnd(list->squads))
        {
            return 0;
        }
        ++list->current;
    }
    return 0;
}

int Script_PrGAIKAStrat(ScriptStack& stack)
{
    unsigned int player = stack.Pop<unsigned int>();
    unsigned int gaika = stack.Pop<unsigned int>();
    unsigned int strategy = EvaluateGAIKAStrategyScript(gaika,
        static_cast<int>(player - 1u));
    const char* name = GetAIStateConstantName(strategy);
    PrintConsoleFormatted(g_game->console, "GetGAIKAStrat for GAIKA %d is %s", gaika, name);
    return 0;
}

int Script_Settlement_IsTeutonTent(ScriptStack& stack)
{
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (!settlement)
    {
        stack.Push(false);
        return 0;
    }

    stl::string tentClass(kTeutonTentClassName);
    CVXMapObj* building = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
    const ScriptClassDefinition* definition = building->GetSelectionClass();
    stack.Push(definition->className == tentClass || definition->alias == tentClass);
    return 0;
}

int Script_SS_STR(ScriptStack& stack)
{
    int state = stack.Pop<int>();
    PushScriptString(stack, state > 0 ? GetAIStateConstantName(state) : "SS_IDLE");
    return 0;
}

int Script_GS_STR(ScriptStack& stack)
{
    int strategy = stack.Pop<int>();
    PushScriptString(stack, strategy > 0 ? GetAIStateConstantName(strategy) : "GS_NONE");
    return 0;
}

int Script_AIV(ScriptStack& stack)
{
    int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    DumpPlayerAIVariables(playerIndex, kEmptyTextLiteral);
    return 0;
}

int Script_AIV_2(ScriptStack& stack)
{
    ScriptString* prefix = stack.PopString();
    int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    DumpPlayerAIVariables(playerIndex, prefix->text);
    ReleaseScriptString(prefix);
    return 0;
}

int Script_LsaStr(ScriptStack& stack)
{
    const int index = stack.Pop<int>();
    const char* text = g_globalAI->objectRegionIndices.regionRecords[index].category == WaterRegionCategory
        ? "water" : "ground";
    stack.Push(CreateScriptString(text));
    stack.PushCleanupRecord(ScriptStringValueType);
    return 0;
}

int Script_DbgAI(ScriptStack& stack)
{
    int playerId = stack.Pop<int>();
    int playerIndex = playerId - 1;
    if (playerIndex < PlayerSlotCount)
    {
        const CVXAI* ai = g_game->players[playerIndex].ai;
        if (ai)
        {
            PrintConsoleFormatted(g_game->console, "Player %d AI: \"%s\", difficulty: %d", playerId, ai->name.c_str(),
                                  static_cast<short>(ai->difficulty));
            return 0;
        }
    }
    PrintConsoleFormatted(g_game->console, "No AI for player %d", playerId);
    return 0;
}

int Script_DbgArmy(ScriptStack& stack)
{
    int playerId = stack.Pop<int>();
    int playerIndex = static_cast<int>(static_cast<unsigned int>(playerId) - 1u);
    if (playerIndex >= kPlayerCount)
        return 0;

    PlayerState* player = &g_game->players[playerIndex];
    if (!player)
        return 0;
    PrintConsoleFormatted(g_game->console, "Player %d Army: ", playerId);
    for (int type = 0; type < 24; ++type)
        PrintArmyUnitCount(player->army, g_unitTypeNames[type]);
    PrintArmyUnitCount(player->army, "GVikingLord");
    PrintArmyUnitCount(player->army, "RLiberatus");
    PrintArmyUnitCount(player->army, "TeutonWolf");
    return 0;
}

// Compiler gap: not proven equal to the original (different: 162 of 168 trials agree. First difference: memory at 0xc: original leaves 0x776569a9, rebuilt leaves 0x79746972). The game runs the original machine code for this function.
int Script_dp(ScriptStack& stack)
{
    const int count = stack.Pop<int>();
    unsigned int playerIndex = g_game->currentPlayer->playerIndex;
    if (playerIndex == PlayerCount - 1)
    {
        playerIndex = 0;
    }
    if (!g_game->players[playerIndex].ai)
    {
        return 0;
    }

    for (int ordinal = 1; ordinal <= count; ++ordinal)
    {
        PlayerState* player = g_game->GetPlayerByIndex(playerIndex);
        if (!player || !player->ai)
        {
            continue;
        }

        const unsigned int index = static_cast<unsigned short>(ordinal);
        CVXAI& ai = *player->ai;
        const int recordCount = ai.laikas.end() - ai.laikas.begin();
        if (index >= static_cast<unsigned int>(recordCount))
        {
            continue;
        }

        LAIKA* record = &ai.laikas[index];
        if (!record)
        {
            continue;
        }
        GaikaRegion* region = g_globalAI ? g_globalAI->GetGaika(record->gaikaId) : nullptr;
        const unsigned int side = g_game->currentPlayer->playerIndex;
        const int x = region->seedPosition.x;
        const int y = region->seedPosition.y;
        ShowNotification("building attacked", "GAIKA Priority", x, y, side);
    }
    return 0;
}

int Script_Squad_GetLastAttacker(ScriptStack& stack)
{
    unsigned short squadId = static_cast<unsigned short>(stack.Pop<unsigned int>());
    ArmySquad* squad = GetPlayerSquad(squadId & 0xf, squadId >> 4);
    stack.PushHandle(squad->lastAttackerId);
    return 0;
}

int Script_GAIKA_ApproachingSquads(ScriptStack& stack)
{
    int radius = stack.Pop<int>();
    int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    unsigned int gaikaId = stack.Pop<unsigned int>();
    unsigned int total = 0;
    GaikaRegion* gaika = g_globalAI ? g_globalAI->GetGaika(gaikaId) : 0;
    if (gaika)
    {
        Point32 position;
        Point32 center = gaika->settlement ? *gaika->settlement->GetPosition(&position) : gaika->seedPosition;
        if (playerIndex >= kPlayerCount)
        {
            stack.Push(total);
            return 0;
        }
        PlayerState* player = &g_game->players[playerIndex];
        if (!player)
        {
            stack.Push(total);
            return 0;
        }
        CVXArmy* army = player->army;
        for (unsigned int index = 0; index < army->squads.size(); ++index)
        {
            ArmySquad* squad = army->squads[index];
            if (squad->gaikaIn == gaikaId)
                continue;
            unsigned short destination = squad->GetAssignmentType();
            if (!destination)
                destination = squad->destinationGaika;
            if (destination != gaikaId)
                continue;
            CVXUnit* leader = squad->GetLeader();
            if (!leader)
                continue;
            unsigned int dx = static_cast<unsigned int>(leader->position.x) - static_cast<unsigned int>(center.x);
            unsigned int dy = static_cast<unsigned int>(leader->position.y) - static_cast<unsigned int>(center.y);
            int distance = static_cast<int>(IntegerSquareRoot(dx * dx + dy * dy));
            if (distance < radius)
                total += squad->evaluation;
        }
    }
    stack.Push(total);
    return 0;
}

int Script_IsProtected(ScriptStack& stack)
{
    ScriptString* className = stack.PopString();
    Point32 position = stack.Pop<Point32>();
    int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    if (playerIndex < 0 || playerIndex >= kPlayerCount)
    {
        ReleaseScriptString(className);
        stack.Push(true);
        return 0;
    }

    const Rect32& bounds = g_world->bounds;
    position.x = stl::max(bounds.left, stl::min(position.x, bounds.right));
    position.y = stl::max(bounds.top, stl::min(position.y, bounds.bottom));
    stl::map<stl::string, ScriptClassDefinition*>::iterator entry = g_objectClassRegistry->classes.find(
        stl::string(className->text));
    ScriptClassDefinition* definition = entry == g_objectClassRegistry->classes.end() ? 0 : entry->second;
    ReleaseScriptString(className);
    if (!definition)
    {
        ReportScriptError("IsProtected called with invalid class name");
        stack.Push(true);
        return 0;
    }

    struct ProtectionQuery
    {
        unsigned int mask;
        ScriptClassDefinition* unitClass;
        bool found;
        Circle circle;
    };
    ProtectionQuery query;
    query.mask = ~g_game->players[playerIndex].enemyMask & 0xffffu;
    query.unitClass = definition;
    query.found = false;
    query.circle.center.x = position.x;
    query.circle.center.y = position.y;
    query.circle.radius = static_cast<int>(static_cast<unsigned int>(definition->stepLength) * 2u);
    query.circle.radiusSquared = static_cast<int>(static_cast<unsigned int>(query.circle.radius) *
        static_cast<unsigned int>(query.circle.radius));
    g_world->FindOwnedObjectInCircle(&query.circle, &query);
    stack.Push(query.found);
    return 0;
}

int Script_GAIKA_SetControlFlag(ScriptStack& stack)
{
    constexpr unsigned short ControlFlag = 0x20;
    bool enabled = stack.Pop<bool>();
    int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    unsigned short gaikaId = static_cast<unsigned short>(stack.Pop<unsigned int>());
    if (!gaikaId || playerIndex >= PlayerCount)
    {
        return 0;
    }
    CVXAI* ai = g_game->players[playerIndex].ai;
    if (!ai || gaikaId >= ai->gaikaMap.size())
    {
        return 0;
    }
    unsigned short index = ai->gaikaMap[gaikaId];
    if (!index)
    {
        return 0;
    }
    LAIKA& region = ai->laikas[index];
    if (enabled)
    {
        region.flags |= ControlFlag;
    }
    else
    {
        region.flags &= static_cast<unsigned short>(~ControlFlag);
    }
    return 0;
}

int Script_GAIKA_GetControlFlag(ScriptStack& stack)
{
    constexpr unsigned short ControlFlag = 0x20;
    int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    unsigned short gaikaId = static_cast<unsigned short>(stack.Pop<unsigned int>());
    bool controlled = false;
    if (gaikaId && playerIndex < PlayerCount)
    {
        CVXAI* ai = g_game->players[playerIndex].ai;
        if (ai && gaikaId < ai->gaikaMap.size())
        {
            unsigned short index = ai->gaikaMap[gaikaId];
            controlled = index && (ai->laikas[index].flags & ControlFlag) != 0;
        }
    }
    stack.Push<bool>(controlled);
    return 0;
}

int Script_GAIKA_ControlledNeighbors(ScriptStack& stack)
{
    const unsigned int playerIndex = stack.Pop<unsigned int>() - 1u;
    const unsigned int gaikaId = stack.Pop<unsigned int>();
    CVXGlobalAI* manager = g_globalAI;
    GaikaRegion* gaika = nullptr;
    if (manager)
    {
        gaika = manager->GetGaika(gaikaId);
        manager = g_globalAI;
    }
    int controlledCount = 0;
    for (unsigned short index = 0; index < gaika->adjacentCount; ++index)
    {
        const unsigned int neighborId = gaika->adjacentRegions[index];
        GaikaRegion* neighbor = nullptr;
        if (manager)
        {
            neighbor = manager->GetGaika(neighborId);
            manager = g_globalAI;
        }
        if (neighbor->settlement &&
            static_cast<unsigned int>(neighbor->settlement->player->playerIndex) == playerIndex)
        {
            ++controlledCount;
        }
    }
    stack.Push(controlledCount);
    return 0;
}

int Script_NumSquads(ScriptStack& stack)
{
    const int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    const int count = playerIndex < PlayerCount
        ? static_cast<int>(g_game->players[playerIndex].army->squads.size()) : 0;
    stack.Push(count);
    return 0;
}

int Script_GetSquad(ScriptStack& stack)
{
    constexpr unsigned int PlayerMask = 0x0f;
    constexpr unsigned int SquadShift = 4;
    constexpr unsigned int HandleMask = 0xffff;
    const unsigned int squadIndex = stack.Pop<unsigned int>();
    const unsigned int player = stack.Pop<unsigned int>();
    const unsigned int handle = ((player - 1u) & PlayerMask) | ((squadIndex << SquadShift) & HandleMask);
    stack.Push(handle);
    return 0;
}

int Script_Unit_GetSquad(ScriptStack& stack)
{
    const CVXUnit* unit = stack.PopObject<CVXUnit>();
    stack.Push(unit ? static_cast<unsigned int>(unit->squadId) : 0u);
    return 0;
}

int Script_Squad_Player(ScriptStack& stack)
{
    constexpr unsigned int PlayerMask = 0x0f;
    const unsigned short handle = static_cast<unsigned short>(stack.Pop<unsigned int>());
    stack.Push((handle & PlayerMask) + 1);
    return 0;
}

int Script_Squad_No(ScriptStack& stack)
{
    constexpr unsigned int SquadShift = 4;
    const unsigned short handle = static_cast<unsigned short>(stack.Pop<unsigned int>());
    stack.Push(handle >> SquadShift);
    return 0;
}

int Script_Squad_Eval(ScriptStack& stack)
{
    constexpr unsigned int PlayerMask = 0x0f;
    constexpr unsigned int SquadShift = 4;
    const unsigned short handle = static_cast<unsigned short>(stack.Pop<unsigned int>());
    ArmySquad* squad = GetPlayerSquad(handle & PlayerMask, handle >> SquadShift);
    stack.Push(squad->evaluation);
    return 0;
}

int Script_Squad_State(ScriptStack& stack)
{
    const unsigned short handle = static_cast<unsigned short>(stack.Pop<unsigned int>());
    ArmySquad* squad = GetPlayerSquad(handle & kPlayerIdentifierMask, handle >> kSquadIdentifierShift);
    stack.Push(static_cast<unsigned int>(squad->state));
    return 0;
}

int Script_Squad_SetState(ScriptStack& stack)
{
    const int state = stack.Pop<int>();
    const unsigned short handle = static_cast<unsigned short>(stack.Pop<unsigned int>());
    const int playerIndex = handle & kPlayerIdentifierMask;
    const unsigned int squadIndex = handle >> kSquadIdentifierShift;
    GetPlayerSquad(playerIndex, squadIndex)->state = static_cast<unsigned short>(state);
    const unsigned int commandTime = g_game->commandTime;
    GetPlayerSquad(playerIndex, squadIndex)->stateSetTime = commandTime;
    return 0;
}

int Script_Squad_Size(ScriptStack& stack)
{
    const unsigned short handle = static_cast<unsigned short>(stack.Pop<unsigned int>());
    ArmySquad* squad = GetPlayerSquad(handle & kPlayerIdentifierMask, handle >> kSquadIdentifierShift);
    stack.Push(static_cast<int>(squad->units.objectIds.size()));
    return 0;
}

int Script_Squad_SrcGAIKA(ScriptStack& stack)
{
    const unsigned short handle = static_cast<unsigned short>(stack.Pop<unsigned int>());
    ArmySquad* squad = GetPlayerSquad(handle & kPlayerIdentifierMask, handle >> kSquadIdentifierShift);
    stack.Push(static_cast<unsigned int>(squad->sourceGaika));
    return 0;
}

int Script_Squad_DestGAIKA(ScriptStack& stack)
{
    const unsigned short handle = static_cast<unsigned short>(stack.Pop<unsigned int>());
    ArmySquad* squad = GetPlayerSquad(handle & kPlayerIdentifierMask, handle >> kSquadIdentifierShift);
    stack.Push(static_cast<unsigned int>(squad->destinationGaika));
    return 0;
}

int Script_Squad_GAIKAIn(ScriptStack& stack)
{
    const unsigned short handle = static_cast<unsigned short>(stack.Pop<unsigned int>());
    ArmySquad* squad = GetPlayerSquad(handle & kPlayerIdentifierMask, handle >> kSquadIdentifierShift);
    stack.Push(static_cast<unsigned int>(squad->gaikaIn));
    return 0;
}

int Script_Squad_Leader(ScriptStack& stack)
{
    ArmySquad* squad = FindScriptSquad(stack.Pop<unsigned int>());
    CVXUnit* leader = squad->GetLeader();
    stack.PushHandle(leader ? leader->Handle : 0xffff);
    return 0;
}

int Script_Squad_Units(ScriptStack& stack)
{
    const unsigned short squadId = static_cast<unsigned short>(stack.Pop<unsigned int>());
    ScriptObjectList* units = new ScriptObjectList(GetPlayerSquad(squadId & SquadPlayerMask, (squadId >> SquadPlayerBitCount) & SquadIndexMask)->units);
    ++units->referenceCount;
    stack.Push(NullScriptObjectHandle);
    stack.Push<unsigned int>(0);
    stack.Push(units);
    stack.PushCleanupRecord(ScriptObjectListValue);
    return 0;
}

int Script_Squad_SetState_2(ScriptStack& stack)
{
    unsigned int clearFlags = stack.Pop<unsigned int>();
    unsigned int setFlags = stack.Pop<unsigned int>();
    unsigned int state = stack.Pop<unsigned int>();
    ArmySquad* squad = FindScriptSquad(stack.Pop<unsigned int>());
    if (squad)
    {
        squad->state = static_cast<unsigned short>(state);
        squad->flags = static_cast<unsigned short>((squad->flags | setFlags) & ~clearFlags);
        squad->stateSetTime = g_game->commandTime;
    }
    return 0;
}

int Script_Squad_StateTime(ScriptStack& stack)
{
    unsigned int handle = stack.Pop<unsigned int>();
    unsigned int time = g_game->commandTime;
    ArmySquad* squad = FindScriptSquad(handle);
    stack.Push(time - squad->stateSetTime);
    return 0;
}

int Script_Squad_ClrCmd(ScriptStack& stack)
{
    unsigned int clearFlags = stack.Pop<unsigned int>();
    unsigned int setFlags = stack.Pop<unsigned int>();
    unsigned int state = stack.Pop<unsigned int>();
    ArmySquad* squad = FindScriptSquad(stack.Pop<unsigned int>());
    if (!squad || (squad->flags & SquadCommandsLocked))
        return 0;

    squad->state = static_cast<unsigned short>(state);
    squad->stateSetTime = g_game->commandTime;
    unsigned int flags = (squad->flags | setFlags) & ~clearFlags;
    squad->flags = static_cast<unsigned short>(flags | SquadCommandsUpdating);
    for (unsigned short handle : squad->units.objectIds)
    {
        CVXFlyingUnit* unit = static_cast<CVXFlyingUnit*>(ResolveHandle(handle));
        if (unit)
        {
            unit->ClearCommands(true);
            unit->SetUnitFlags(UnitCommandFlag, 1);
        }
    }
    squad->flags = static_cast<unsigned short>(flags);
    return 0;
}

int Script_Squad_SetCmd(ScriptStack& stack)
{
    ScopedScriptString commandName(stack.PopString());
    unsigned int clearFlags = stack.Pop<unsigned int>();
    unsigned int setFlags = stack.Pop<unsigned int>();
    int state = stack.Pop<int>();
    ArmySquad* squad = PopSquad(stack);
    if (!AcceptsCommands(squad))
        return 0;

    unsigned short flags = static_cast<unsigned short>((squad->flags | setFlags) & ~clearFlags);
    BeginSquadCommand(squad, state, flags);

    stl::deque<unsigned short>& members = squad->units.objectIds;
    for (stl::deque<unsigned short>::iterator member = members.begin(); member != members.end(); ++member)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*member));
        if (!unit)
            continue;

        PrepareForSquadCommand(unit);
        CVXCmd* command = DispatchCommandBySignatureType(unit, commandName.Text(), CommandWithoutArgument);
        if (command)
            ReplaceCurrentCommand(unit, command);
        else
            ReportScriptError("Squad::SetCmd - Command %s not found", commandName.Text());

        if (unit->dwFlags & MapObjectEndsSquadCommand)
            break;
    }

    squad->flags = flags;
    return 0;
}

int Script_Squad_SetCmd_2(ScriptStack& stack)
{
    Point32 point = stack.Pop<Point32>();
    ScopedPoppedScriptString command(stack);
    unsigned int clearFlags = stack.Pop<unsigned int>();
    unsigned int setFlags = stack.Pop<unsigned int>();
    unsigned int state = stack.Pop<unsigned int>();
    ArmySquad* squad = FindScriptSquad(stack.Pop<unsigned int>());
    SetSquadCommand(squad, static_cast<unsigned short>(state), setFlags, clearFlags, command.Text(), point.x, point.y);
    return 0;
}

int Script_Squad_SetCmd_3(ScriptStack& stack)
{
    ScriptObjectReference target = stack.Pop<ScriptObjectReference>();
    ScopedScriptString commandName(stack.PopString());
    unsigned int clearFlags = stack.Pop<unsigned int>();
    unsigned int setFlags = stack.Pop<unsigned int>();
    int state = stack.Pop<int>();
    ArmySquad* squad = PopSquad(stack);
    if (!AcceptsCommands(squad))
        return 0;

    unsigned short flags = static_cast<unsigned short>((squad->flags | setFlags) & ~clearFlags);
    BeginSquadCommand(squad, state, flags);
    if (!ResolveHandle(target.handle))
    {
        ReportScriptError("Parameter #5 in function 'Squad::SetCmdObj' is uninitialized or invalid object.");
        return 0;
    }

    stl::deque<unsigned short>& members = squad->units.objectIds;
    for (stl::deque<unsigned short>::iterator member = members.begin(); member != members.end(); ++member)
    {
        CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*member));
        if (!unit)
            continue;

        PrepareForSquadCommand(unit);
        CVXCmd* command = DispatchCommandBySignatureType(unit, commandName.Text(), CommandWithObject, target);
        if (command)
            ReplaceCurrentCommand(unit, command);
        else
            ReportScriptError("Squad::SetCmdObj - Command %s not found", commandName.Text());

        if (unit->dwFlags & MapObjectEndsSquadCommand)
            break;
    }

    squad->flags = flags;
    return 0;
}

int Script_Squad_Siege(ScriptStack& stack)
{
    int attackState = stack.Pop<int>();
    int siegeState = stack.Pop<int>();
    unsigned int maxCatapults = stack.Pop<unsigned int>();
    ScriptObjectReference targetReference = stack.Pop<ScriptObjectReference>();
    ArmySquad* squad = FindScriptSquad(stack.Pop<unsigned int>());
    if (!squad || (squad->flags & SquadCommandsLocked))
        return 0;
    squad->state = static_cast<unsigned short>(attackState);
    squad->stateSetTime = g_game->commandTime;
    unsigned int token = ScriptReferenceToken(targetReference);
    CVXMapObj* target = static_cast<CVXMapObj*>(ResolveHandle(token));
    if (!target)
    {
        ReportScriptError("Parameter #1 in function 'Squad::Siege' is uninitialized or invalid object.");
        return 0;
    }
    SiegeObjectList(&squad->units, target, maxCatapults, siegeState);
    return 0;
}

int Script_ObjList_Siege(ScriptStack& stack)
{
    int siegeState = stack.Pop<int>();
    unsigned int maxCatapults = stack.Pop<unsigned int>();
    ScriptObjectReference targetReference = stack.Pop<ScriptObjectReference>();
    stack.PopCleanupRecord();
    ScriptObjectList* list = stack.Pop<ScriptObjectList*>();
    ScriptObjectReference listReference = stack.Pop<ScriptObjectReference>();
    CVXMapObj* target = static_cast<CVXMapObj*>(ResolveHandle(ScriptReferenceToken(targetReference)));
    if (!target)
    {
        ReportScriptError("Parameter #1 in function 'ObjList::Siege' is uninitialized or invalid object.");
    }
    else
    {
        if (!list)
            list = ResolvePoppedList(stack, listReference);
        SiegeObjectList(list, target, maxCatapults, siegeState);
    }
    if (!list)
    {
        list = ResolvePoppedList(stack, listReference);
        if (!list)
            return 0;
    }
    ReleaseObjectList(list);
    return 0;
}

int Script_AIH_UnitBuilt(ScriptStack& stack)
{
    RegisterUnitWithAI(stack.PopObject<CVXUnit>());
    return 0;
}

int Script_AIO_SendSquad(ScriptStack& stack)
{
    unsigned int weight = stack.Pop<unsigned int>();
    stack.Pop<unsigned int>();
    unsigned int squad = stack.Pop<unsigned int>() & 0xffff;
    unsigned int selection = ParseCurrentScriptDecimalArgument();
    CVXAI* ai = ReadScriptSelectedPlayerFirstWord();
    AddAIExecutionOrder(ai->executionAI, weight, SendSquadOrder, selection, squad,
        static_cast<unsigned char>(squad));
    return 0;
}

int Script_AIO_Train(ScriptStack& stack)
{
    unsigned int weight = stack.Pop<unsigned int>();
    unsigned int count = stack.Pop<unsigned int>();
    ScopedPoppedScriptString unitType(stack);
    unsigned int setIndex = stack.Pop<unsigned int>();
    CVXAI* ai = ReadScriptSelectedPlayerFirstWord();
    AddAIExecutionOrder(ai->executionAI, weight, TrainOrder, setIndex,
        reinterpret_cast<unsigned int>(unitType.Text()), static_cast<unsigned char>(count));
    return 0;
}

int Script_AIGetPlayer(ScriptStack& stack)
{
    stack.Push(ParseCurrentScriptDecimalArgument() + 1u);
    return 0;
}

int Script_AIRun(ScriptStack& stack)
{
    ScriptString* script = stack.PopString();
    int scriptIndex = -1;
    const int playerIndex = ParseCurrentScriptDecimalArgument();
    if (script)
    {
        if (*script->text && playerIndex >= 0 && playerIndex < PlayerCount)
        {
            CVXAI* ai = GetPlayerAI(g_game->players[playerIndex]);
            if (ai)
            {
                scriptIndex = RunAIScript(ai, script->text, "void", AnyAIScriptSlot);
            }
        }
        if (scriptIndex == -1)
        {
            Logger* logger = GetScriptAILogger();
            if (logger->reportInvalidThread)
            {
                logger = GetScriptAILogger();
                LogFormatted(logger, "\r\n ");
                logger = GetScriptAILogger();
                LogFormattedWithContinuationPrefix(logger, "Cannot run '%s' script", script->text);
            }
            PrintConsoleFormatted(g_game->console, "Cannot run '%s' script", script->text);
        }
    }
    ReleaseScriptString(script);
    stack.Push(scriptIndex);
    return 0;
}

int Script_AIExecCmd(ScriptStack& stack)
{
    ScopedScriptString signature(stack.PopString());
    CVXScriptObj* object = stack.PopObject<CVXScriptObj>();
    if (!object)
    {
        ReportScriptError("The function 'AIExecCmd' called for an uninitialized or invalid object.");
        return 0;
    }
    if (g_editorMode)
        return 0;

    CVXCmd* command = DispatchCommandBySignatureType(object, signature.Text(), CommandWithoutArgument);
    if (!command)
    {
        ReportScriptError("AIExecCmd: This object does not have a '%s' command! Command not added.\n",
            signature.Text());
        return 0;
    }
    object->GiveCommand(command, true);
    return 0;
}

int Script_AIAssist(ScriptStack& stack)
{
    int playerIndex = static_cast<int>(g_game->currentPlayer - g_game->players);
    ReplacePlayerAI(playerIndex, "Default", 3);
    return 0;
}

int Script_AIStart(ScriptStack& stack)
{
    int player = stack.Pop<int>();
    if (player >= 1 && player <= PlayerCount)
        ReplacePlayerAI(player - 1, nullptr, 0);
    else
        ReportScriptError("Function \"AIStart\": Player number should be between 1 and 16");
    return 0;
}

int Script_AIStart_2(ScriptStack& stack)
{
    ScriptString* profile = stack.PopString();
    int player = stack.Pop<int>();
    if (player < 1 || player > PlayerCount)
        ReportScriptError("Function \"AIStart\": Player number should be between 1 and 16");
    else if (IsAIProfile(profile->text))
        ReplacePlayerAI(player - 1, profile->text, 0);
    else
        ReportScriptError("AIStart: invalid AI profile");
    ReleaseScriptString(profile);
    return 0;
}

int Script_AIStart_3(ScriptStack& stack)
{
    unsigned int difficulty = stack.Pop<unsigned int>() + 1u;
    ScriptString* profile = stack.PopString();
    int player = stack.Pop<int>();
    if (player < 1 || player > PlayerCount)
        ReportScriptError("Function \"AIStart\": Player number should be between 1 and 16");
    else if (!IsAIProfile(profile->text))
        ReportScriptError("AIStart: invalid AI profile");
    else if (difficulty < 1 || difficulty > 3)
        ReportScriptError("AIStart: invalid diffivulty");
    else
        ReplacePlayerAI(player - 1, profile->text, static_cast<short>(difficulty));
    ReleaseScriptString(profile);
    return 0;
}

int Script_AIStop(ScriptStack& stack)
{
    const int playerId = stack.Pop<int>();
    if (playerId < 1 || playerId > PlayerCount)
    {
        ReportScriptError("Function \"AIStop\": Player number should be between 1 and 16");
    }

    PlayerState& player = g_game->players[playerId - 1];
    if (player.ai)
    {
        delete GetPlayerAI(player);
        player.ai = nullptr;
    }
    return 0;
}

int Script_Eval(ScriptStack& stack)
{
    int* enemy = stack.PopObject<int>();
    int* ally = stack.PopObject<int>();
    int* own = stack.PopObject<int>();
    int range = stack.Pop<int>();
    Point32 position = stack.Pop<Point32>();
    int player = stack.Pop<int>();
    World* world = g_world;
    Circle circle;
    circle.center.x = position.x;
    circle.center.y = position.y;
    circle.radius = range;
    circle.radiusSquared = static_cast<int>(
        static_cast<unsigned int>(range) * static_cast<unsigned int>(range));
    AreaEvaluationVisitor evaluation = {
        AllObjectFlags, static_cast<int>(static_cast<unsigned int>(player) - 1u), 0, 0, 0
    };
    Rect32 bounds;
    circle.GetBoundingRectangle(&bounds);
    bounds.Intersect(&world->bounds);
    const int firstColumn = bounds.left / SpatialCellSize;
    const int lastColumn = bounds.right / SpatialCellSize;
    const unsigned int firstRow = bounds.top / SpatialCellSize;
    const unsigned int lastRow = bounds.bottom / SpatialCellSize;
    bool keepGoing = true;
    for (unsigned int row = firstRow; row <= lastRow && keepGoing; ++row)
    {
        Rect32 tile = {firstColumn * SpatialCellSize, static_cast<int>(row * SpatialCellSize),
            (firstColumn + 1) * SpatialCellSize, static_cast<int>((row + 1) * SpatialCellSize)};
        for (int column = firstColumn; column <= lastColumn; ++column)
        {
            SpatialObjectCell& cell = world->cells[row * SpatialRowCells + column];
            if (cell.objectFlags & evaluation.objectMask)
            {
                int relation = circle.ClassifyRectangle(&tile);
                if (relation == CircleOverlaps || relation == CircleContains)
                {
                    for (CVXMapObj* object = cell.firstObject; object; object = object->nextInCell)
                    {
                        if (relation == CircleOverlaps && circle.ClassifyPoint(&object->position) != CircleContains)
                            continue;
                        if ((object->dwFlags & evaluation.objectMask) &&
                            !evaluation.AccumulateObjectEvaluation(object))
                        {
                            keepGoing = false;
                            break;
                        }
                    }
                }
            }
            if (!keepGoing)
                break;
            tile.Offset(SpatialCellSize, 0);
        }
    }
    *own = evaluation.ownEvaluation;
    *ally = evaluation.allyEvaluation;
    *enemy = evaluation.enemyEvaluation;
    return 0;
}

int Script_EvalGroup(ScriptStack& stack)
{
    ScriptString* groupName = stack.PopString();
    unsigned int total = 0;
    CVXGroupQuery* group;
    if (g_groupQueryNameRegistry->ResolveActiveName(&group, stl::string(groupName->text)) == 0)
    {
        ScriptObjectList* members = group->GetResults();
        for (unsigned short handle : members->objectIds)
        {
            CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(handle));
            if (object && (object->dwFlags & UnitObjectFlag))
                total += CalculateUnitStrength(static_cast<CVXUnit*>(object)) & UnitStrengthMask;
        }
    }
    stack.Push(total);
    ReleaseScriptString(groupName);
    return 0;
}

int Script_NeedTraining(ScriptStack& stack)
{
    int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    int maximumLevel = kInitialTrainingMaximum;
    int totalLevel = 0;
    int unitCount = 0;
    for (int otherPlayerIndex = 0; otherPlayerIndex < kTrainingOpponentLimit; ++otherPlayerIndex)
    {
        PlayerState* otherPlayer = &g_game->players[otherPlayerIndex];
        if (GetPlayerRelationMask(otherPlayerIndex, playerIndex) != kTrainingOpponentRelation)
            continue;

        CVXArmy* army = otherPlayer->army;
        if (static_cast<int>(army->squads.size() * sizeof(ArmySquad*)) <= 0)
            continue;

        for (int squadIndex = 0; ; ++squadIndex)
        {
            ArmySquad* squad = army->squads[squadIndex];
            if (IsTrainingSquad(squad))
                SampleTrainingSquad(squad, totalLevel, unitCount, &maximumLevel);
            if (squadIndex + 1 >= static_cast<int>(army->squads.size()))
                break;
        }
    }

    if (maximumLevel > kTrainingLevelThreshold && unitCount != 0)
    {
        int levelLimit = totalLevel / unitCount + kOpponentAverageAllowance;
        if (levelLimit < maximumLevel)
            maximumLevel = levelLimit;

        unitCount = 0;
        totalLevel = 0;
        CVXArmy* army = g_game->players[playerIndex].army;
        if (static_cast<int>(army->squads.size() * sizeof(ArmySquad*)) > 0)
        {
            for (int squadIndex = 0; ; ++squadIndex)
            {
                ArmySquad* squad = g_game->players[playerIndex].army->squads[squadIndex];
                if (IsTrainingSquad(squad))
                    SampleTrainingSquad(squad, totalLevel, unitCount, nullptr);
                army = g_game->players[playerIndex].army;
                if (squadIndex + 1 >= static_cast<int>(army->squads.size()))
                    break;
            }
            if (unitCount != 0)
            {
                stack.Push<bool>(totalLevel / unitCount + kPlayerAverageAllowance < maximumLevel);
                return 0;
            }
        }
    }
    stack.Push<bool>(false);
    return 0;
}

int Script_IsAIPlayer(ScriptStack& stack)
{
    int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    bool isAI = false;
    if (playerIndex < kPlayerLimit)
    {
        PlayerState* player = &g_game->players[playerIndex];
        if (player)
            isAI = player->ai != nullptr;
    }
    stack.Push<bool>(isAI);
    return 0;
}

int Script_GetCounterUnits(ScriptStack& stack)
{
    ScriptIntArray** weights = stack.PopObject<ScriptIntArray*>();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();
    if (settlement)
        AccumulateGlobalCounterUnitWeights(settlement, *weights);
    else
        ReportScriptError("Parameter #Settlement in function 'GetCounterUnits' is uninitialized or invalid object.");
    return 0;
}

int Script_AIRun_2(ScriptStack& stack)
{
    ScriptString* scriptName = stack.PopString();
    int playerIndex = stack.Pop<int>() - 1;

    SelectAIScriptPath(playerIndex, scriptName->text);
    if (g_scriptLibrary->FindScript(g_aiScriptPathBuffer))
    {
        ExecuteNamedScript(g_scriptLibrary, g_aiScriptPathBuffer);
    }
    else if (GetScriptAILogger()->reportInvalidThread)
    {
        LogFormatted(GetScriptAILogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetScriptAILogger(), "Unknown script: %s", g_aiScriptPathBuffer);
    }

    ReleaseScriptString(scriptName);
    return 0;
}

int Script_AIRun_3(ScriptStack& stack)
{
    int argument = stack.Pop<int>();
    ScriptString* script = stack.PopString();
    int playerIndex = stack.Pop<int>() - 1;

    if (SelectAIScript(playerIndex, script->text))
        ExecuteNamedScript(g_scriptLibrary, g_aiScriptPathBuffer, argument);
    else
        LogUnknownAIScript();

    ReleaseScriptString(script);
    return 0;
}

int Script_AIRun_4(ScriptStack& stack)
{
    int secondArgument = stack.Pop<int>();
    int firstArgument = stack.Pop<int>();
    ScriptString* script = stack.PopString();
    int playerIndex = stack.Pop<int>() - 1;

    if (SelectAIScript(playerIndex, script->text))
        ExecuteNamedScript(g_scriptLibrary, g_aiScriptPathBuffer, firstArgument, secondArgument);
    else
        LogUnknownAIScript();

    ReleaseScriptString(script);
    return 0;
}

int Script_AIRun_5(ScriptStack& stack)
{
    int thirdArgument = stack.Pop<int>();
    int secondArgument = stack.Pop<int>();
    int firstArgument = stack.Pop<int>();
    ScriptString* script = stack.PopString();
    int playerIndex = stack.Pop<int>() - 1;

    if (SelectAIScript(playerIndex, script->text))
        ExecuteNamedScript(g_scriptLibrary, g_aiScriptPathBuffer, firstArgument, secondArgument, thirdArgument);
    else
        LogUnknownAIScript();

    ReleaseScriptString(script);
    return 0;
}

int Script_AIRun_6(ScriptStack& stack)
{
    int fourthArgument = stack.Pop<int>();
    int thirdArgument = stack.Pop<int>();
    int secondArgument = stack.Pop<int>();
    int firstArgument = stack.Pop<int>();
    ScriptString* script = stack.PopString();
    int playerIndex = stack.Pop<int>() - 1;

    if (SelectAIScript(playerIndex, script->text))
        ExecuteNamedScript(g_scriptLibrary, g_aiScriptPathBuffer, firstArgument, secondArgument, thirdArgument,
            fourthArgument);
    else
        LogUnknownAIScript();

    ReleaseScriptString(script);
    return 0;
}

int Script_AIRun_7(ScriptStack& stack)
{
    int fifthArgument = stack.Pop<int>();
    int fourthArgument = stack.Pop<int>();
    int thirdArgument = stack.Pop<int>();
    int secondArgument = stack.Pop<int>();
    int firstArgument = stack.Pop<int>();
    ScriptString* scriptName = stack.PopString();
    int playerId = stack.Pop<int>();

    if (SelectAIScript(FindPlayerByScriptId(playerId), scriptName->text))
    {
        ExecuteNamedScript(g_scriptLibrary, g_aiScriptPathBuffer,
            firstArgument, secondArgument, thirdArgument, fourthArgument, fifthArgument);
    }
    ReleaseScriptString(scriptName);
    return 0;
}

int Script_Settlement_AIRun(ScriptStack& stack)
{
    ScriptString* scriptName = stack.PopString();
    CVXSettlement* settlement = stack.PopObject<CVXSettlement>();

    PlayerState* player = g_game->GetPlayerByIndex(settlement->player->playerIndex);
    if (SelectAIScript(player, scriptName->text))
    {
        ScriptObjectReference settlementReference;
        settlementReference.handle = *AllocateAsyncHandle(&settlementReference.handle, settlement);
        settlementReference.offset = 0;
        ExecuteNamedScript(g_scriptLibrary, g_aiScriptPathBuffer, settlementReference);
        ReleaseHandle(settlementReference.handle);
    }
    ReleaseScriptString(scriptName);
    return 0;
}

int Script_GAIKA_AIRun(ScriptStack& stack)
{
    int playerId = stack.Pop<int>();
    ScriptString* scriptName = stack.PopString();
    unsigned int gaika = stack.Pop<unsigned int>();

    if (SelectAIScript(FindPlayerByScriptId(playerId), scriptName->text))
        ExecuteNamedScript(g_scriptLibrary, g_aiScriptPathBuffer, gaika, playerId);
    ReleaseScriptString(scriptName);
    return 0;
}

int Script_Squad_AIRun(ScriptStack& stack)
{
    ScriptString* scriptName = stack.PopString();
    unsigned short squad = static_cast<unsigned short>(stack.Pop<unsigned int>());

    // The low bits of a squad id hold the index of its player.
    PlayerState* player = &g_game->players[squad & kSquadPlayerMask];
    if (SelectAIScript(player, scriptName->text))
        ExecuteNamedScript(g_scriptLibrary, g_aiScriptPathBuffer, squad);
    ReleaseScriptString(scriptName);
    return 0;
}

int Script_AIIRun(ScriptStack& stack)
{
    ScriptString* script = stack.PopString();
    int playerId = stack.Pop<int>();

    int scriptResult = 0;
    if (FindAIScript(playerId, script->text))
    {
        AIScriptResultHandle resultHandle(scriptResult);
        ExecuteNamedScript(g_scriptLibrary, g_aiScriptPathBuffer, resultHandle.reference);
    }
    else
    {
        LogUnknownAIScript();
    }

    ReleaseScriptString(script);
    stack.Push(scriptResult);
    return 0;
}

int Script_AIIRun_2(ScriptStack& stack)
{
    int firstArgument = stack.Pop<int>();
    ScriptString* script = stack.PopString();
    int playerId = stack.Pop<int>();

    int scriptResult = 0;
    if (FindAIScript(playerId, script->text))
    {
        AIScriptResultHandle resultHandle(scriptResult);
        ExecuteNamedScript(g_scriptLibrary, g_aiScriptPathBuffer, resultHandle.reference, firstArgument);
    }
    else
    {
        LogUnknownAIScript();
    }

    ReleaseScriptString(script);
    stack.Push(scriptResult);
    return 0;
}

int Script_AIIRun_3(ScriptStack& stack)
{
    int secondArgument = stack.Pop<int>();
    int firstArgument = stack.Pop<int>();
    ScriptString* script = stack.PopString();
    int playerId = stack.Pop<int>();

    int scriptResult = 0;
    if (FindAIScript(playerId, script->text))
    {
        AIScriptResultHandle resultHandle(scriptResult);
        ExecuteNamedScript(g_scriptLibrary, g_aiScriptPathBuffer, resultHandle.reference, firstArgument,
                           secondArgument);
    }
    else
    {
        LogUnknownAIScript();
    }

    ReleaseScriptString(script);
    stack.Push(scriptResult);
    return 0;
}

int Script_AIIRun_4(ScriptStack& stack)
{
    int thirdArgument = stack.Pop<int>();
    int secondArgument = stack.Pop<int>();
    int firstArgument = stack.Pop<int>();
    ScriptString* script = stack.PopString();
    int playerId = stack.Pop<int>();

    int scriptResult = 0;
    if (FindAIScript(playerId, script->text))
    {
        AIScriptResultHandle resultHandle(scriptResult);
        ExecuteNamedScript(g_scriptLibrary, g_aiScriptPathBuffer, resultHandle.reference, firstArgument,
                           secondArgument, thirdArgument);
    }
    else
    {
        LogUnknownAIScript();
    }

    ReleaseScriptString(script);
    stack.Push(scriptResult);
    return 0;
}

int Script_AIIRun_5(ScriptStack& stack)
{
    int fourthArgument = stack.Pop<int>();
    int thirdArgument = stack.Pop<int>();
    int secondArgument = stack.Pop<int>();
    int firstArgument = stack.Pop<int>();
    ScriptString* script = stack.PopString();
    int playerId = stack.Pop<int>();

    int scriptResult = 0;
    if (FindPlayerOrCommonAIScript(playerId, script->text))
    {
        CopyableAIScriptResultHandle resultHandle(scriptResult);
        ExecuteNamedScript(g_scriptLibrary, g_aiScriptPathBuffer, resultHandle.reference,
                           firstArgument, secondArgument, thirdArgument, fourthArgument);
    }
    else
    {
        LogUnknownAIScript();
    }

    ReleaseScriptString(script);
    stack.Push(scriptResult);
    return 0;
}

int Script_AIIRun_6(ScriptStack& stack)
{
    int fifthArgument = stack.Pop<int>();
    int fourthArgument = stack.Pop<int>();
    int thirdArgument = stack.Pop<int>();
    int secondArgument = stack.Pop<int>();
    int firstArgument = stack.Pop<int>();
    ScriptString* script = stack.PopString();
    int playerId = stack.Pop<int>();

    int scriptResult = 0;
    if (FindPlayerOrCommonAIScript(playerId, script->text))
    {
        CopyableAIScriptResultHandle resultHandle(scriptResult);
        ExecuteNamedScript(g_scriptLibrary, g_aiScriptPathBuffer, resultHandle.reference,
                           firstArgument, secondArgument, thirdArgument, fourthArgument, fifthArgument);
    }
    else
    {
        LogUnknownAIScript();
    }

    ReleaseScriptString(script);
    stack.Push(scriptResult);
    return 0;
}

int Script_AIVar(ScriptStack& stack)
{
    int variable = stack.Pop<int>();
    int playerId = stack.Pop<int>();

    CVXAI* ai = FindAIWithVariableByPlayerId(playerId, variable);
    stack.Push<int>(ai ? ai->variables[variable] : 0);
    return 0;
}

int Script_AIVar_2(ScriptStack& stack)
{
    unsigned int bit = stack.Pop<unsigned int>();
    int variable = stack.Pop<int>();
    int playerId = stack.Pop<int>();

    CVXAI* ai = FindAIWithVariableByPlayerId(playerId, variable);
    if (!ai)
    {
        stack.Push<int>(0);
        return 0;
    }

    unsigned int mask = 1u << (bit & kVariableBitIndexMask);
    stack.Push<bool>((ai->variables[variable] & mask) != 0);
    return 0;
}

int Script_SetAIVar(ScriptStack& stack)
{
    int value = stack.Pop<int>();
    int variable = stack.Pop<int>();
    int playerIndex = stack.Pop<int>() - 1;

    CVXAI* ai = FindAIWithVariableByPlayerIndex(playerIndex, variable);
    if (ai)
        ai->variables[variable] = value;
    return 0;
}

int Script_SetAIVar_2(ScriptStack& stack)
{
    bool value = stack.Pop<bool>();
    int bit = stack.Pop<int>();
    int variable = stack.Pop<int>();
    int playerIndex = stack.Pop<int>() - 1;

    CVXAI* ai = FindAIWithVariableByPlayerIndex(playerIndex, variable);
    if (!ai)
        return 0;

    unsigned int mask = 1u << bit;
    if (value)
        ai->variables[variable] |= mask;
    else
        ai->variables[variable] &= ~mask;
    return 0;
}

int RegisterAIConstantsAndScriptBindings()
{
    g_scriptRegistry.RegisterConstant("AI_NONE", 0);
    g_scriptRegistry.RegisterConstant("AI_ALL", kAIAllFlags);
    g_scriptRegistry.RegisterConstant("AI_COMING", kAIComing);
    g_scriptRegistry.RegisterConstant("AI_LEAVING", kAILeaving);
    g_scriptRegistry.RegisterConstant("AI_STAYING", kAIStaying);
    g_scriptRegistry.RegisterConstant("AI_OWN", kAIOwn);
    g_scriptRegistry.RegisterConstant("AI_ALLY", kAIAlly);
    g_scriptRegistry.RegisterConstant("AI_ENEMY", kAIEnemy);
    g_scriptRegistry.RegisterConstant("AI_FRIENDLY", kAIFriendly);
    g_scriptRegistry.RegisterConstant("SF_NOAI", kScenarioNoAI);
    g_scriptRegistry.RegisterConstant("SF_ADVCHOOSER", kScenarioAdventureChooser);
    g_scriptRegistry.RegisterConstant("SF_PEACEFUL", kScenarioPeaceful);
    g_scriptRegistry.RegisterConstant("GS_NONE", 0);
    g_scriptRegistry.RegisterConstant("ES_NONE", 0);
    g_scriptRegistry.RegisterConstant("SF_WANTDRUIDS", kScenarioWantDruids);

    stl::destroy(g_aiProfileNamesBegin, g_aiProfileNamesEnd);
    g_aiProfileNamesEnd = g_aiProfileNamesBegin;
    RegisterAIProfile(0);
    DialogFileSearch entry;
    for (const char* status = g_findFirst(&entry, "data/ai/"); !status; status = g_findNext(&entry))
    {
        if ((entry.attributes & FILE_ATTRIBUTE_DIRECTORY) && entry.filename[0] != '.')
        {
            RegisterAIProfile(entry.filename);
        }
    }

    stl::sort(g_aiProfileNamesBegin, g_aiProfileNamesEnd);

    g_aiStateConstantNameBase = static_cast<unsigned short>(g_scriptCompilerDiagnostics->constantCount);
    g_scriptRegistry.RegisterConstant("SS_IDLE", 0);
    unsigned int index = 1;
    for (stl::set<stl::string>::const_iterator name = g_aiStateAndScriptConstantNames.begin();
         name != g_aiStateAndScriptConstantNames.end(); ++name)
    {
        g_scriptRegistry.RegisterConstant(name->c_str(), index++);
    }

    g_aiVariableCount = g_aiVariableNameCount;
    g_aiVariableNameBase = static_cast<unsigned short>(g_scriptCompilerDiagnostics->constantCount);
    index = 0;
    for (stl::set<stl::string>::const_iterator name = g_aiVariableNames.begin();
         name != g_aiVariableNames.end(); ++name)
    {
        g_scriptRegistry.RegisterConstant(name->c_str(), index++);
    }
    RegisterAIScriptBinding(Script_AIVar, "AIVar", "int, int idPlayer, int var");
    RegisterAIScriptBinding(Script_AIVar_2, "AIVar", "bool, int idPlayer, int var, int bit");
    RegisterAIScriptBinding(Script_SetAIVar, "SetAIVar", "void, int idPlayer, int var, int value");
    RegisterAIScriptBinding(Script_SetAIVar_2, "SetAIVar", "void, int idPlayer, int var, int bit, bool value");
    RegisterAIScriptBinding(Script_AIRun_2, "AIRun", "void, int idPlayer, str script");
    RegisterAIScriptBinding(Script_AIRun_3, "AIRun", "void, int idPlayer, str script, int i1");
    RegisterAIScriptBinding(Script_AIRun_4, "AIRun", "void, int idPlayer, str script, int i1, int i2");
    RegisterAIScriptBinding(Script_AIRun_5, "AIRun", "void, int idPlayer, str script, int i1, int i, int i3");
    RegisterAIScriptBinding(Script_AIRun_6, "AIRun", "void, int idPlayer, str script, int i1, int i2, int i3, int i4");
    RegisterAIScriptBinding(Script_AIRun_7, "AIRun", "void, int idPlayer, str script, int i1, int i2, int i3, int i4, int i5");
    RegisterAIScriptBinding(Script_AIIRun, "AIIRun", "int, int idPlayer, str script");
    RegisterAIScriptBinding(Script_AIIRun_2, "AIIRun", "int, int idPlayer, str script, int i1");
    RegisterAIScriptBinding(Script_AIIRun_3, "AIIRun", "int, int idPlayer, str script, int i1, int i2");
    RegisterAIScriptBinding(Script_AIIRun_4, "AIIRun", "int, int idPlayer, str script, int i1, int i, int i3");
    RegisterAIScriptBinding(Script_AIIRun_5, "AIIRun", "int, int idPlayer, str script, int i1, int i2, int i3, int i4");
    RegisterAIScriptBinding(Script_AIIRun_6, "AIIRun", "int, int idPlayer, str script, int i1, int i2, int i3, int i4, int i5");
    RegisterAIScriptBinding(Script_Settlement_AIRun, "Settlement::AIRun", "void, Settlement set, str script");
    RegisterAIScriptBinding(Script_GAIKA_AIRun, "GAIKA::AIRun", "void, GAIKA g, str script, int idPlayer");
    RegisterAIScriptBinding(Script_Squad_AIRun, "Squad::AIRun", "void, Squad sq, str script");

    g_aiStateAndScriptConstantNames.clear();
    g_aiVariableNames.clear();
    return 1;
}
