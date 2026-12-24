#include "game/ScriptGame.h"

#include "app/GameSession.h"
#include "base/Strings.h"
#include "editor/ExplorerState.h"
#include "editor/MapValidation.h"
#include "editor/TestResultsWindow.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptRegistry.h"
#include "engine/ScriptStack.h"
#include "engine/ScriptStrings.h"
#include "game/Building.h"
#include "game/Item.h"
#include "game/MultiplayerGame.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/PlayerScripts.h"
#include "game/PlayerStatistics.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptHeroes.h"
#include "game/ScriptItems.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "game/ScriptPlayers.h"
#include "game/ScriptQueries.h"
#include "game/ScriptUnits.h"
#include "game/Settlement.h"
#include "game/SimulationCommand.h"
#include "resource/File.h"
#include "resource/HandleObject.h"
#include "ui/BasicGame.h"
#include "ui/GameConsole.h"
#include "ui/GameMenu.h"
#include "ui/PropertyDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/UserInput.h"
#include "world/MapFileCodec.h"
#include "world/MapObject.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/memory.h"
#include "stl/string.h"
#include "stl/vector.h"

bool ClassNameLess(const ScriptClassDefinition* left, const ScriptClassDefinition* right)
{
    return strcmp(left->className.c_str(), right->className.c_str()) < 0;
}

namespace
{
enum
{
    PausedGameSpeed = 1,
    EasyDifficulty = 0,
    HardDifficulty = 2,
    ObjectListCleanupType = 0x17
};

const unsigned short ObjListValueType = 0x17;
const unsigned short NoResource = 0xffff;

stl::deque<unsigned short>* GetObjectIds(ScriptObjectList* list)
{
    return list ? &list->objectIds : 0;
}

enum
{
    NoTentsUnchecked = -1,
    DesyncFileOpenMode = 14
};

const int MaxFilenameLength = 256;

// The editor works on scenarios; the game works on saved games, whose extension may be left out.
stl::string BuildScriptFilename(char* name)
{
    char filename[MaxFilenameLength];
    if (g_editorMode)
    {
        CopyString(filename, kScenariosDirectoryPrefix);
        AppendString(filename, name);
    }
    else
    {
        CopyString(filename, name);
        if (!FindStringCharacter(name, '.'))
            AppendString(filename, ".svg");
    }
    return filename;
}

enum ScriptBindingType
{
    ScriptVoid = 0,
    ScriptInt = 1,
    ScriptBool = 7,
    ScriptStringType = 11,
    ScriptObject = 20,
    ScriptUnit = 21,
    ScriptHero = 24,
    ScriptItem = 30,
    ScriptSquad = 41,
    ScriptGaika = 42
};

const unsigned int ItemRecipientFlag = 0x400000;
const int MapChangeLatentParameter = 4;

unsigned int ScriptCallbackId(int (*callback)(ScriptStack&))
{
    return reinterpret_cast<unsigned int>(callback);
}

const unsigned char* ScriptSignature(const char* signature)
{
    return reinterpret_cast<const unsigned char*>(signature);
}

#pragma pack(push, 1)
// An object list as it lies on the script stack.
struct ScriptObjectListValue
{
    unsigned short handle;
    unsigned int offset;
    ScriptObjectList* list;
};
#pragma pack(pop)
}

int Script_SetSpeed(ScriptStack& stack)
{
    int speed = stack.Pop<int>();
    if (g_game->speedChangesDisabled)
        return 0;

    CVXCmdSetSpeed* volatile command = new CVXCmdSetSpeed;
    command->Submit(g_game->currentPlayer);
    if (command)
    {
        command->speed = speed;
        g_game->EnqueueLocalCommand(command);
    }
    return 0;
}

int Script_GetSpeed(ScriptStack& stack)
{
    stack.Push(g_game ? g_game->speed : 0);
    return 0;
}

int Script_Party(ScriptStack& stack)
{
    ScriptObjectList* party = new ScriptObjectList();
    *GetObjectIds(party) = *GetObjectIds(&g_game->party);
    ++party->referenceCount;

    ScriptObjListReference reference;
    reference.resourceId = NoResource;
    reference.offset = 0;
    reference.cachedObject = party;
    stack.Push(reference);
    stack.PushCleanupRecord(ObjListValueType);
    return 0;
}

int Script_GetTime(ScriptStack& stack)
{
    stack.Push(g_game->commandTime);
    return 0;
}

int Script_EndGame(ScriptStack& stack)
{
    unsigned char defeated = stack.Pop<unsigned char>();
    int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    g_endGameMessage = "";
    g_game->EndPlayerGame(&playerIndex, defeated);
    return 0;
}

int Script_EndGame_2(ScriptStack& stack)
{
    ScriptString* message = stack.PopString();
    unsigned char defeated = stack.Pop<unsigned char>();
    int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    int currentPlayerIndex = stl::distance(
        g_game->players, g_game->currentPlayer);
    if (playerIndex == currentPlayerIndex)
    {
        stl::string text(message->text);
        g_endGameMessage = text;
    }
    ReleaseScriptString(message);
    g_game->EndPlayerGame(&playerIndex, defeated);
    return 0;
}

int Script_IsMultiplayer(ScriptStack& stack)
{
    bool isMultiplayer = g_multiplayerSynchronizer
        && g_multiplayerSynchronizer->networkSession
        && g_multiplayerSynchronizer->networkSession->enabledPeerMask != 0;
    stack.Push(isMultiplayer);
    return 0;
}

int Script_SetDifficulty(ScriptStack& stack)
{
    int difficulty = stack.Pop<int>();
    if (difficulty < EasyDifficulty || difficulty > HardDifficulty)
    {
        ReportScriptError("SetDifficulty: The difficulties allowed are 0, 1 and 2 (easy/normal/hard)");
        return 0;
    }
    g_game->difficulty = difficulty;
    return 0;
}

int Script_GetDifficulty(ScriptStack& stack)
{
    stack.Push(g_game->difficulty);
    return 0;
}

int Script_TogglePause(ScriptStack& stack)
{
    CVXCmdSetSpeed* volatile command = new CVXCmdSetSpeed;
    command->Submit(g_game->currentPlayer);
    if (!command)
        return 0;

    if (g_game->speed == PausedGameSpeed)
        command->speed = g_pauseStateBeforePause;
    else
    {
        command->speed = PausedGameSpeed;
        g_pauseStateBeforePause = g_game->speed;
    }
    g_game->EnqueueLocalCommand(command);
    return 0;
}

int Script_GetTeamMilitaryScore(ScriptStack& stack)
{
    int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    stack.Push(GetTeamMilitaryScore(playerIndex));
    return 0;
}

int Script_GetTeamPowerScore(ScriptStack& stack)
{
    int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    stack.Push(GetTeamPowerScore(playerIndex));
    return 0;
}

int Script_GetTeamAchievementsScore(ScriptStack& stack)
{
    int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    stack.Push(GetTeamAchievementsScore(playerIndex));
    return 0;
}

int Script_GetTeamOverallScore(ScriptStack& stack)
{
    int playerIndex = static_cast<int>(stack.Pop<unsigned int>() - 1u);
    stack.Push(GetTeamOverallScore(playerIndex));
    return 0;
}

int Script_NoTents(ScriptStack& stack)
{
    if (g_noTentsCache == NoTentsUnchecked)
    {
        World* world = g_world;
        g_noTentsCache = 1;
        for (unsigned int index = 0; index < world->settlements.size(); ++index)
        {
            CVXSettlement* settlement = world->settlements[index];
            if (!settlement)
                continue;
            CVXBuilding* building = static_cast<CVXBuilding*>(ResolveHandle(settlement->centralBuildingId));
            if (static_cast<ScriptClassDefinition*>(static_cast<void*>(building->definition))->IsDerivedFromName("TTent"))
            {
                g_noTentsCache = 0;
                break;
            }
            world = g_world;
        }
    }
    stack.Push(g_noTentsCache != 0);
    return 0;
}

int Script_SetPlayerStatus(ScriptStack& stack)
{
    bool important = stack.Pop<unsigned char>() != 0;
    ScriptString* value = stack.PopString();
    int key = stack.Pop<int>();
    unsigned int player = stack.Pop<unsigned int>();
    if (g_teamStatus)
        g_teamStatus->SetPlayerStatus(static_cast<int>(player - 1u), key, value->text, important);
    ReleaseScriptString(value);
    return 0;
}

int Script_SetPlayerStatus_2(ScriptStack& stack)
{
    bool important = stack.Pop<unsigned char>() != 0;
    int key = stack.Pop<int>();
    unsigned int player = stack.Pop<unsigned int>();
    if (g_teamStatus)
        g_teamStatus->SetPlayerStatusImportant(static_cast<int>(player - 1u), key, important);
    return 0;
}

int Script_CheckClasses(ScriptStack& stack)
{
    stl::vector<ScriptClassDefinition*> selected;
    for (const auto& entry : g_objectClassRegistry->classes)
    {
        if (entry.first == entry.second->className.c_str())
            selected.push_back(entry.second);
    }
    stl::sort(selected.begin(), selected.end(), ClassNameLess);
    for (ScriptClassDefinition* definition : selected)
        CheckClassRace(stl::string(definition->className.c_str()), definition);
    return 0;
}

int Script_Save_2(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    RequestSaveGame(BuildScriptFilename(name->text));
    ReleaseScriptString(name);
    return 0;
}

int Script_Load_2(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    RequestLoadGame(BuildScriptFilename(name->text));
    ReleaseScriptString(name);
    return 0;
}

int Script_ChMap(ScriptStack& stack)
{
    ScriptString* name = stack.PopString();
    RequestMapChange(stl::string(name->text));
    ReleaseScriptString(name);
    return 0;
}

int Script_Desync(ScriptStack& stack)
{
    CFile* file = g_openFile("desync_test.txt", DesyncFileOpenMode, nullptr);
    g_game->DumpSynchronizationState(file);
    delete file;
    return 0;
}

int Script_TestSave(ScriptStack& stack)
{
    CaptureToolWindowState();
    DestroyAllPropertyDialogs();
    return 0;
}

int Script_TestLoad(ScriptStack& stack)
{
    RestoreToolWindowState();
    return 0;
}

int Script_Pause(ScriptStack& stack)
{
    g_game->OnPlayerDefeated(1);
    return 0;
}

int Script_EdgeOfForever(ScriptStack& stack)
{
    const char* scopeStack = *g_scopeStack;
    PrintConsoleFormatted(g_game->console, "ScopeStack: [%s]", scopeStack);
    return 0;
}

int Script_TestAdventure(ScriptStack& stack)
{
    int errors;
    ValidateAdventureIntegrity(&errors, ReportValidationMessageToConsole);
    return 0;
}

int Script_TestAdventureDebug(ScriptStack& stack)
{
    int errors;
    ValidateAdventureIntegrity(&errors, PrintValidationMessage);
    return 0;
}

int Script_SettlementCount(ScriptStack& stack)
{
    PrintConsoleFormatted(g_game->console, "Settlement count: %d", static_cast<int>(g_world->settlements.end() - g_world->settlements.begin()));
    for (int index = 0; index < g_world->settlements.end() - g_world->settlements.begin(); ++index)
    {
        CVXSettlement* settlement = g_world->settlements[index];
        if (!settlement)
        {
            PrintConsoleFormatted(g_game->console, "  this settlement is NULL");
            continue;
        }
        PrintConsoleFormatted(g_game->console, "  %d building(s)", static_cast<int>(settlement->areaObjectIds.size()));
    }
    return 0;
}

int Script_GetItem(ScriptStack& stack)
{
    ScriptString* itemId = stack.PopString();
    CVXScriptObj* object = g_userInput->GetFirstSelectedObject();
    if (object && (object->dwFlags & ItemRecipientFlag))
    {
        CVXItem* item = CreateItemById(itemId->text);
        if (item)
        {
            object->AddItem(item);
            NotifySelectedObjectItemAdded(object, item);
        }
    }
    ReleaseScriptString(itemId);
    return 0;
}

int RegisterAdditionalGameScriptFunctions(ScriptBindingRegistry* registry)
{
    registry->RegisterFunctionFromSignature(ScriptCallbackId(Script_GAIKA_SetControlFlag), "GAIKA::SetControlFlag",
        ScriptSignature("void, GAIKA g, int player, bool value"));
    registry->RegisterFunctionFromSignature(ScriptCallbackId(Script_GAIKA_GetControlFlag), "GAIKA::GetControlFlag",
        ScriptSignature("bool, GAIKA g, int player"));
    registry->RegisterFunctionFromSignature(ScriptCallbackId(Script_GAIKA_ControlledNeighbors), "GAIKA::ControlledNeighbors",
        ScriptSignature("int, GAIKA g, int player"));
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Unit_SetFreedom), "Unit::SetFreedom", ScriptVoid, 2, ScriptUnit, ScriptBool);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_EndGame_2), "EndGame", ScriptVoid, 3, ScriptInt, ScriptBool, ScriptStringType);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Hero_IsArmyOutside), "Hero::IsArmyOutside", ScriptBool, 1, ScriptHero);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_RandomPathCast), "RandomPathCast", ScriptVoid, 0);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_DiplAreAllied), "DiplAreAllied", ScriptBool, 2, ScriptInt, ScriptInt);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Squad_GetLastAttacker), "Squad::GetLastAttacker", ScriptObject, 1, ScriptSquad);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_GAIKA_ApproachingSquads), "GAIKA::ApproachingSquads",
        ScriptInt, 3, ScriptGaika, ScriptInt, ScriptInt);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_SetUseCount), "SetUseCount", ScriptVoid, 1, ScriptInt);
    RegisterScriptFunction(registry, ScriptCallbackId(Script_Item_SetUseCount), "Item::SetUseCount", ScriptVoid, 2, ScriptItem, ScriptInt);
    RegisterLatentScriptFunction(registry, ScriptCallbackId(Script_WaitForMapChange), "WaitForMapChange",
        MapChangeLatentParameter, ScriptVoid, 0);
    return 0;
}
