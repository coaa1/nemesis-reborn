#include "game/PlayerState.h"

#include "base/Object.h"
#include "base/Strings.h"
#include "base/TextParsing.h"
#include "editor/DefaultTool.h"
#include "editor/PlayerDiplomacy.h"
#include "engine/ScriptObjectList.h"
#include "game/AI.h"
#include "game/Party.h"
#include "game/PlayerStatistics.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "game/ScriptQueries.h"
#include "game/Unit.h"
#include "graphics/Palette.h"
#include "resource/HandleObject.h"
#include "resource/IndexedResourceReader.h"
#include "resource/IniConfiguration.h"
#include "resource/PersistStream.h"
#include "resource/TranslationTable.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "ui/GameMenu.h"
#include "ui/MultiplayerLobby.h"
#include "ui/NotificationManager.h"
#include "ui/ScriptInterface.h"
#include "ui/StatusVisible.h"
#include "ui/UserInput.h"
#include "world/Area.h"
#include "world/MapObject.h"
#include "world/RandomMapGenerator.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/list.h"
#include "stl/memory.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
enum DiplomacyFlag : unsigned int
{
    DisableProtection = 0x01,
    ShareSupply = 0x04,
    ShareExploration = 0x10,
    ShareControl = 0x20
};

void SetPlayerMaskBits(unsigned int& mask, unsigned int playerMask, bool enabled)
{
    if (enabled)
        mask |= playerMask;
    else
        mask &= ~playerMask;
}

const int kPlayerCount = 16;
const int kActivePlayerCount = 8;
const int kPlayerColorCount = 13;
const unsigned int kAllied = 1;
const int kPlaying = 1;
const int kDefeated = 2;
const int kVictorious = 3;
const int kExcludedPlayerIndex = 14;
const unsigned int kSelfRelationMask = 1;
const unsigned int kAlliedRelationMask = 2;
const unsigned int kOtherRelationMask = 4;
const unsigned int kColorLoadReturnScale = 0x9ce73abdu;

PlayerState* GetEmbeddedPlayer(int index)
{
    return index < kPlayerCount ? &g_game->players[index] : nullptr;
}

unsigned char QuantizeColorChannel(unsigned char channel)
{
    const unsigned int kChannelMaximum = 255;
    const unsigned int kFiveBitMaximum = 31;
    return (channel >> 3) * kChannelMaximum / kFiveBitMaximum;
}

constexpr unsigned char kLossResult = 1;
constexpr int kNoMapPosition = -1;
constexpr unsigned int kDefaultNotificationFlags = 0xffffffff;

// Players that are still in the game have their own record; everyone else shares the general one.
PlayerGameStatistics& SelectStatistics(const PlayerState* player, int playerIndex)
{
    return player->status == kPlaying ? g_game->playerStatistics[playerIndex] : g_game->gameStatistics;
}

void DestroyController(PlayerState* player)
{
    delete player->ai;
    player->ai = nullptr;
}

void AnnounceDefeat(PlayerState* player)
{
    if (player->name.empty())
    {
        return;
    }

    char message[256];
    TranslateFormat(g_gameLocalization, message, "Player %s1 lost the game", player->name);
    ShowNotification("player_lost", message, kNoMapPosition, kNoMapPosition, kDefaultNotificationFlags);
}

void DefeatPlayer(PlayerState* player)
{
    const int playerIndex = player->playerIndex;
    SelectStatistics(g_game->GetPlayerByIndex(playerIndex), playerIndex).GetOverallScore();
    SelectStatistics(g_game->GetPlayerByIndex(playerIndex), playerIndex).result = kLossResult;
    player->status = kDefeated;

    DestroyController(player);
    RefreshTeamStatusDisplay();
    AnnounceDefeat(player);
}

void ClearPlayerCommands(int playerIndex)
{
    const unsigned int objectMask = GetEmbeddedPlayer(playerIndex)->playerMask;
    RectangleArea wholeMap(g_world->bounds);
    g_world->ClearScriptObjectCommandsInRectangle(&wholeMap, &objectMask);
}

const unsigned int kPlayerMask = 0xffff;
const unsigned int kSelfDiplomacy = 0x35;

void SerializeMask(CVXPersistStream* stream, unsigned int& mask, const char* tag)
{
    stream->SerializeInt(&mask, tag);
}

void ResetSelectionContents(PlayerSelection& selection)
{
    selection.unitHandles.clear();
    selection.objectClasses.clear();
    selection.selectionKind = 0;
    selection.selectionPriority = 0;
    selection.control = 1;
}

constexpr unsigned short InvalidObjectId = 0xffff;
constexpr unsigned int UnitObjectFlag = 0x400000;
constexpr unsigned int SecondarySelectionFlag = 0x800000;
constexpr unsigned int ParentSelectionFlag = 0x1000000;
constexpr unsigned int PlayerControlFlag = 0x20;
constexpr int SingleSelectionPriority = 1;
constexpr int UnitSelectionPriority = 3;

enum SelectionKind
{
    EmptySelection = 0,
    IndividualUnitSelection = 1,
    ParentUnitSelection = 2,
    MultipleUnitSelection = 3,
    SecondaryObjectSelection = 4,
    ItemHolderSelection = 5
};

void RebuildSelection(PlayerSelection& selection,
    const stl::list<unsigned short>& savedHandles)
{
    ResetSelectionContents(selection);
    for (auto current = savedHandles.begin(); current != savedHandles.end(); ++current)
    {
        selection.AddObject(&*current);
    }
}

enum SelectionPriority
{
    NoSelectionPriority = 0
};

constexpr unsigned int NoRemainingSelectionPriority = 0;
constexpr unsigned int SelectionControlEnabled = 1;

void ResetSelectionState(PlayerSelection& selection)
{
    selection.selectionKind = EmptySelection;
    selection.selectionPriority = NoRemainingSelectionPriority;
    selection.control = SelectionControlEnabled;
}

void ClearListsAndRebuildSelection(PlayerSelection& selection, const stl::list<unsigned short>& savedHandles)
{
    selection.unitHandles.clear();
    selection.objectClasses.clear();
    ResetSelectionState(selection);
    for (const unsigned short& objectId : savedHandles)
    {
        selection.AddObject(&objectId);
    }
}

CVXScriptObj* ResolveSelectionScriptObject(unsigned short objectId)
{
    CHandleObject* object = static_cast<CHandleObject*>(ResolveHandle(objectId));
    if (!object)
    {
        return nullptr;
    }

    CObject* baseObject = object;
    return baseObject ? static_cast<CVXScriptObj*>(baseObject->CastTo(g_scriptObjClassName)) : nullptr;
}

const unsigned int StonehengeSelectionKind = 4;

ScriptClassDefinition* GetSelectionObjectClass(CVXMapObj* object)
{
    return static_cast<ScriptClassDefinition*>(static_cast<void*>(object->definition));
}
}

int LoadPlayerColors()
{
    char key[32];
    unsigned int redLevel = 0;
    for (int index = 0; index < kPlayerColorCount; ++index)
    {
        sprintf(key, "id%d", index + 1);
        ReadIniColor(g_gameplayConfiguration, "PlayerColors", key, &g_playerColors[index]);
        IniColor& color = g_playerColors[index];
        redLevel = color.red >> 3;
        color.red = QuantizeColorChannel(color.red);
        color.green = QuantizeColorChannel(color.green);
        color.blue = QuantizeColorChannel(color.blue);
    }
    return static_cast<int>(redLevel * kColorLoadReturnScale);
}

void CollectPlayerAndActiveAllies(PlayerState* player, stl::vector<PlayerState*>* output)
{
    output->clear();
    output->push_back(player);
    if (!player->allianceSetting)
        return;

    for (int index = 0; index < kActivePlayerCount; ++index)
    {
        PlayerState* candidate = GetEmbeddedPlayer(index);
        if (player != candidate &&
            (player->diplomacyFlags[candidate->playerIndex] & kAllied) &&
            (candidate->diplomacyFlags[player->playerIndex] & kAllied) && candidate->allianceSetting)
        {
            output->push_back(candidate);
        }
    }
}

void DefeatPlayers(stl::vector<PlayerState*>* players)
{
    stl::vector<PlayerState*> defeatedPlayers;
    for (unsigned int index = 0; index < players->size(); ++index)
    {
        PlayerState* player = (*players)[index];
        if (player->status == kPlaying && player->playerIndex < kActivePlayerCount)
        {
            DefeatPlayer(player);
            defeatedPlayers.push_back(player);
            ClearPlayerCommands(player->playerIndex);
        }
    }
    players->assign(defeatedPlayers.begin(), defeatedPlayers.end());
}

void DeclarePlayerVictory(PlayerState* winner, stl::vector<PlayerState*>* winners)
{
    stl::vector<PlayerState*> losers;
    winners->clear();
    winners->push_back(winner);
    if (winner->allianceSetting)
    {
        for (int index = 0; index < kActivePlayerCount; ++index)
        {
            PlayerState* ally = g_game->GetPlayerByIndex(index);
            if (winner != ally &&
                (winner->diplomacyFlags[ally->playerIndex] & kAllied) &&
                (ally->diplomacyFlags[winner->playerIndex] & kAllied) && ally->allianceSetting)
            {
                winners->push_back(ally);
            }
        }
    }

    unsigned int winningMask = 0;
    for (auto position = winners->begin(); position != winners->end(); ++position)
    {
        PlayerState* player = *position;
        if (player->status != kPlaying)
        {
            continue;
        }
        const int index = player->playerIndex;
        PlayerGameStatistics& statistics = GetEmbeddedPlayer(index)->status == kPlaying
            ? g_game->playerStatistics[index] : g_game->gameStatistics.fallbackStatistics;
        statistics.GetOverallScore();
        player->status = kVictorious;

        char message[1024];
        CopyString(message, "You won.");
        g_gameLocalization->TranslateInPlace(message, sizeof(message), kEmptyTextLiteral);
        g_teamStatus->SetPlayerStatusImportant(player->playerIndex, 0, 1);
        g_teamStatus->SetPlayerStatus(player->playerIndex, 1, message, 1);
        RefreshTeamStatusDisplay();
        if (player->ai)
        {
            delete player->ai;
            player->ai = nullptr;
        }
        winningMask |= player->playerMask;
    }
    for (int index = 0; index < kActivePlayerCount; ++index)
    {
        PlayerState* player = GetEmbeddedPlayer(index);
        if (!(player->playerMask & winningMask) && player->status == kPlaying)
        {
            losers.push_back(player);
        }
    }
    DefeatPlayers(&losers);
}

void OneTimeCommandRegistry::MarkCommandUsed(int command)
{
    usedCommands[command] = true;
}

// Compiler gap: not proven equal to the original (different: 40 of 41 trials agree. First difference: memory at 0x10004510: original leaves 0x10001002, rebuilt leaves 0x00001002). The game runs the original machine code for this function.
void OneTimeCommandRegistry::ResetCommand(int command)
{
    auto& commands = usedCommands;
    auto position = commands.lower_bound(command);
    if (position == commands.end() || command < position->first)
    {
        position = commands.insert(position, stl::make_pair(command, false));
    }
    position->second = false;
}

bool OneTimeCommandRegistry::IsCommandUsed(int command)
{
    const auto& commandUsage = usedCommands;
    const auto entry = commandUsage.find(command);
    return entry != commandUsage.end() && entry->second != 0;
}

void OneTimeCommandRegistry::Persist(CVXPersistStream* stream)
{
    auto& commandUsage = usedCommands;
    unsigned int count = commandUsage.size();
    stream->SerializeInt(&count, "one_time_cmds_size");
    if (!stream->loading)
    {
        for (const auto& entry : commandUsage)
        {
            int command = entry.first;
            unsigned char used = entry.second;
            stream->SerializeLong(&command, nullptr);
            stream->SerializeUChar(&used, nullptr);
        }
        return;
    }

    commandUsage.clear();
    for (; count != 0; --count)
    {
        int command;
        unsigned char used;
        stream->SerializeLong(&command, nullptr);
        stream->SerializeUChar(&used, nullptr);
        commandUsage[command] = used;
    }
}

PlayerState::PlayerState()
    : startPoint(0, 0), experienceModifier(0), ai(nullptr), army(nullptr),
      selectionShortcuts{nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr},
      status(0)
{
    for (unsigned int& flags : diplomacyFlags)
    {
        flags = 0;
    }
}

// Compiler gap: not proven equal to the original (different: 55 of 57 trials agree. First difference: memory at 0x79cc44: original leaves 0x00000000, rebuilt leaves 0x000073b8). The game runs the original machine code for this function.
PlayerSelection::PlayerSelection(PlayerState* newPlayer)
    : selectionKind(0), control(1), player(newPlayer)
{
}

PlayerState::~PlayerState()
{
}

void PlayerState::InitializeForPlayer(int index)
{
    const unsigned int mask = (1u << (static_cast<unsigned int>(index) & 31)) & kPlayerMask;
    playerIndex = index;
    playerMask = mask;
    enemyMask = ~mask & kPlayerMask;
    explorationMask = mask;
    visibilityMask = mask;
    supplyMask = mask;
    controlMask = mask;
    diplomacyFlags[index] = kSelfDiplomacy;
    selection.SetPlayer(this);
    for (PlayerSelection& shortcut : selectionShortcuts)
    {
        shortcut.SetPlayer(this);
    }
}

void PlayerState::RecallSelectionShortcut(unsigned int index, int preserveSelection)
{
    if (!preserveSelection)
        selection.Clear();

    PlayerSelection& shortcut = selectionShortcuts[static_cast<unsigned char>(index)];
    if (shortcut.CanControl())
        selection.AddSelection(&shortcut);
}

__declspec(noinline) bool PlayerState::CanUseOneTimeCommand(unsigned int command)
{
    return !oneTimeCommands.IsCommandUsed(static_cast<int>(command));
}

void PlayerState::Persist(CVXPersistStream* stream)
{
    {
        XmlTagScope scope(stream, "Player");
        stream->SerializeUnsignedInt(&playerIndex, "ID");
        SerializeMask(stream, playerMask, "playerflag");
        SerializeMask(stream, supplyMask, "supportflags");
        SerializeMask(stream, controlMask, "controlflags");
        stream->SerializeLong(&experienceModifier, "expmodifier");
        SerializeMask(stream, enemyMask, "enemyflags");
        SerializeMask(stream, explorationMask, "viewflags");
        SerializeMask(stream, visibilityMask, "seeflags");
        stream->SerializeBytes(diplomacyFlags, sizeof(diplomacyFlags), "relations");
        stream->SerializeString(&name, "playername");
        stream->SerializeUnsignedInt(&status, "status");
        SerializeMask(stream, minimapColor, "color");
        stream->SerializeUnsignedInt(&race, "race");
        stream->SerializeUnsignedInt(&control, "control");
        stream->SerializeIntPair(&startPoint.x, "startpoint");
        stream->SerializeUnsignedInt(&allianceSetting, "allied");
    }
    army = static_cast<CVXArmy*>(stream->SerializeObject(army, "army", 0));
    selection.Persist(stream);
    for (PlayerSelection& shortcut : selectionShortcuts)
    {
        shortcut.Persist(stream);
    }
    if (stream->loading == 1)
    {
        BuildRgb555SaturationValuePalette(minimapColor, colorPalette);
    }
    oneTimeCommands.Persist(stream);
}

int CanPlayersWinTogether(const stl::vector<PlayerState*>* players)
{
    if (players->size() < 2)
        return true;
    unsigned int combinedMask = 0;
    for (const PlayerState* player : *players)
    {
        if (player->playerIndex == kExcludedPlayerIndex)
            continue;
        combinedMask |= player->playerMask;
        if (!player->allianceSetting)
            return false;
    }
    for (const PlayerState* player : *players)
    {
        if (player->enemyMask & combinedMask)
            return false;
    }
    return true;
}

PlayerSelection::~PlayerSelection()
{
}

void PlayerSelection::CopySelectedObjectIds(ScriptObjectList* destination)
{
    destination->objectIds.assign(unitHandles.begin(), unitHandles.end());
}

ScriptClassDefinition* PlayerSelection::GetCommonClass()
{
    if (objectClasses.empty())
    {
        return nullptr;
    }

    auto currentClass = objectClasses.begin();
    ScriptClassDefinition* commonClass = *currentClass++;
    for (; currentClass != objectClasses.end(); ++currentClass)
    {
        commonClass = commonClass->FindCommonAncestor(*currentClass);
    }

    return commonClass;
}

void PlayerSelection::AddObject(const unsigned short* objectId)
{
    if (stl::find(unitHandles.begin(), unitHandles.end(), *objectId) != unitHandles.end())
    {
        return;
    }

    CHandleObject* resolvedObject = static_cast<CHandleObject*>(ResolveHandle(*objectId));
    CObject* castableObject = resolvedObject;
    CVXScriptObj* object = castableObject
        ? static_cast<CVXScriptObj*>(castableObject->CastTo(g_scriptObjClassName)) : nullptr;
    if (IsNullOrDead(object) || !object->definition)
    {
        return;
    }

    unsigned int priority;
    unsigned int kind;
    if ((object->dwFlags & UnitObjectFlag) != 0)
    {
        priority = UnitSelectionPriority;
        const CVXUnit* unit = static_cast<CVXUnit*>(object);
        kind = unit->attachedHeroId != InvalidObjectId ? IndividualUnitSelection
            : ((object->dwFlags & ParentSelectionFlag) != 0 ? ParentUnitSelection : IndividualUnitSelection);
    }
    else if ((object->dwFlags & SecondarySelectionFlag) != 0)
    {
        priority = SingleSelectionPriority;
        kind = SecondaryObjectSelection;
    }
    else
    {
        CObject* castableScriptObject = object;
        if (!castableScriptObject || !castableScriptObject->CastTo(g_cvxItemHolderClassName))
        {
            return;
        }

        priority = SingleSelectionPriority;
        kind = ItemHolderSelection;
    }

    const bool canControl = (object->player->diplomacyFlags[player->playerIndex] & PlayerControlFlag) != 0;
    if (!canControl)
    {
        if (selectionPriority != NoSelectionPriority)
        {
            return;
        }

        selectionPriority = priority;
        unitHandles.push_back(*objectId);
        objectClasses.push_back(object->GetSelectionClass());
        selectionKind = kind;
        control = 0;
        return;
    }

    if (!control || selectionPriority < priority)
    {
        ResetSelectionContents(*this);
        selectionPriority = priority;
        unitHandles.push_back(*objectId);
        objectClasses.push_back(object->GetSelectionClass());
        selectionKind = kind;
        control = canControl;
        return;
    }

    if (selectionPriority != priority || priority == SingleSelectionPriority)
    {
        return;
    }

    if (kind == ParentUnitSelection)
    {
        stl::list<unsigned short> savedHandles;
        savedHandles.assign(unitHandles.begin(), unitHandles.end());
        ResetSelectionContents(*this);
        for (unsigned short savedId : savedHandles)
        {
            CVXUnit* candidate = static_cast<CVXUnit*>(ResolveHandle(savedId));
            if (!candidate || (candidate->dwFlags & UnitObjectFlag) == 0 || candidate->attachedHeroId != *objectId)
            {
                unitHandles.push_back(savedId);
                objectClasses.push_back(candidate->GetSelectionClass());
            }
        }

        selectionPriority = priority;
        savedHandles.clear();
    }
    else if (kind == IndividualUnitSelection)
    {
        const CVXUnit* unit = static_cast<CVXUnit*>(object);
        for (unsigned short selectedId : unitHandles)
        {
            if ((object->dwFlags & UnitObjectFlag) != 0 && unit->attachedHeroId == selectedId)
            {
                return;
            }
        }
    }

    unitHandles.push_back(*objectId);
    ScriptClassDefinition* objectClass = object->GetSelectionClass();
    if (stl::find(objectClasses.begin(), objectClasses.end(), objectClass) == objectClasses.end())
    {
        objectClasses.push_back(object->GetSelectionClass());
    }

    selectionKind = MultipleUnitSelection;
}

void PlayerSelection::RemoveObject(const unsigned short* objectId)
{
    unitHandles.remove(*objectId);

    if (unitHandles.empty())
    {
        objectClasses.clear();
        ResetSelectionState(*this);
        return;
    }

    CVXMapObj* object = static_cast<CVXMapObj*>(ResolveHandle(*objectId));
    if (!object)
    {
        stl::list<unsigned short> savedHandles(unitHandles);
        ClearListsAndRebuildSelection(*this, savedHandles);
        return;
    }

    unsigned short matchingId;
    if (*FindObjectByClass(&matchingId, object->GetSelectionClass()) != InvalidObjectId)
    {
        return;
    }

    objectClasses.remove(object->GetSelectionClass());
}

void PlayerSelection::Clear()
{
    ResetSelectionContents(*this);
}

void PlayerSelection::Revalidate()
{
    stl::list<unsigned short> savedHandles;
    stl::copy(unitHandles.begin(), unitHandles.end(), stl::back_inserter(savedHandles));
    unitHandles.clear();
    objectClasses.clear();
    selectionKind = 0;
    selectionPriority = 0;
    control = 1;
    for (const auto& handle : savedHandles)
    {
        AddObject(&handle);
    }
}

void PlayerSelection::SetPlayer(PlayerState* newPlayer)
{
    player = newPlayer;
    stl::list<unsigned short> savedHandles(unitHandles);
    RebuildSelection(*this, savedHandles);
}

PlayerSelection* PlayerSelection::Assign(PlayerSelection* source)
{
    unitHandles = source->unitHandles;
    objectClasses = source->objectClasses;
    selectionKind = source->selectionKind;
    selectionPriority = source->selectionPriority;
    control = source->control;
    player = source->player;
    return source;
}

void PlayerSelection::AddSelection(const PlayerSelection* source)
{
    for (const unsigned short& objectId : source->unitHandles)
    {
        AddObject(&objectId);
    }
}

unsigned short* PlayerSelection::FindObjectByClass(unsigned short* result, ScriptClassDefinition* objectClass)
{
    if (!objectClass)
    {
        *result = InvalidObjectId;
        return result;
    }

    for (unsigned short objectId : unitHandles)
    {
        CVXScriptObj* object = ResolveSelectionScriptObject(objectId);
        if (object && object->GetSelectionClass() == objectClass)
        {
            *result = objectId;
            return result;
        }
    }

    *result = InvalidObjectId;
    return result;
}

void PlayerSelection::Persist(CVXPersistStream* stream)
{
    PersistTagScope selectionScope(stream, "selection");
    {
        PersistTagScope listScope(stream, "sel_list");
        int objectCount;
        {
            XmlTagScope propertiesScope(stream, "properties");
            if (!stream->loading)
            {
                objectCount = static_cast<int>(unitHandles.size());
                stream->SerializeInt(&objectCount, "count");
            }
            else
            {
                stream->SerializeInt(&objectCount, "count");
                unitHandles.clear();
            }
        }

        auto object = unitHandles.begin();
        for (unsigned int index = 0; index < static_cast<unsigned int>(objectCount); ++index)
        {
            XmlTagScope objectScope(stream, "object");
            if (!stream->loading)
            {
                stream->SerializeHandle(&*object, "sel_item");
                ++object;
            }
            else
            {
                unsigned short objectId = InvalidObjectId;
                DispatchWordRecordAfterIdentifierLookup(&objectId, stream, "sel_item");
                unitHandles.push_back(objectId);
            }
        }
    }

    stream->SerializeUnsignedInt(&selectionPriority, "type");
    stream->SerializeUnsignedInt(&selectionKind, "kind");
    stream->SerializeUnsignedInt(&control, "control");

    int playerIndex;
    if (!stream->loading)
    {
        PlayerState* selectedPlayer = player;
        playerIndex = static_cast<int>(selectedPlayer - g_game->players);
        stream->SerializeInt(&playerIndex, "id");

        int classCount = static_cast<int>(objectClasses.size());
        stream->SerializeInt(&classCount, "classes");
        for (ScriptClassDefinition* objectClass : objectClasses)
        {
            const char* className = objectClass->className.c_str();
            stream->SerializeText(&className, "classid");
        }
        return;
    }

    stream->SerializeInt(&playerIndex, "id");
    player = static_cast<PlayerState*>(static_cast<void*>(&g_game->players[playerIndex]));
    int classCount;
    stream->SerializeInt(&classCount, "classes");
    for (unsigned int index = 0; index < static_cast<unsigned int>(classCount); ++index)
    {
        const char* className;
        stream->SerializeText(&className, "classid");
        const auto found = g_objectClassRegistry->classes.find(stl::string(className));
        objectClasses.push_back(found == g_objectClassRegistry->classes.end() ? nullptr : found->second);
        free(const_cast<char*>(className));
    }
}

int PlayerSelection::CanControl()
{
    CVXScriptObj* object = static_cast<CVXScriptObj*>(ResolveHandle(unitHandles.front()));
    if (control)
    {
        return 1;
    }

    return selectionKind == StonehengeSelectionKind && object &&
        GetSelectionObjectClass(object)->IsDerivedFromName("Stonehenge");
}

unsigned int GetPlayerRelationMask(int sourcePlayer, int targetPlayer)
{
    PlayerState* source = GetEmbeddedPlayer(sourcePlayer);
    if (!source)
        return 0;
    PlayerState* target = GetEmbeddedPlayer(targetPlayer);
    if (!target)
        return 0;
    if (sourcePlayer == targetPlayer)
        return kSelfRelationMask;
    return (source->diplomacyFlags[target->playerIndex] & kAllied) ? kAlliedRelationMask : kOtherRelationMask;
}

Point32 PlayerState::GetInitialCameraPosition()
{
    return Point32{static_cast<int>(startPoint.x), static_cast<int>(startPoint.y)};
}

void PlayerState::ReleaseOwnedGameStateObject()
{
    if (army)
    {
        delete army;
        army = nullptr;
    }
}

void PlayerState::SetDiplomacy(PlayerState* other, unsigned int flags)
{
    if (g_editorMode == 0 && (!g_game || !g_game->CastTo(g_cvxGameAdvClassName)))
    {
        ShowNotification(stl::string("diplomacy changed"), stl::string(""), -1, -1, -1);
    }

    if (other == this)
        return;

    diplomacyFlags[other->playerIndex] = flags;
    SetPlayerMaskBits(enemyMask, other->playerMask, (flags & DisableProtection) == 0);
    SetPlayerMaskBits(explorationMask, other->playerMask, (flags & ShareExploration) != 0);
    SetPlayerMaskBits(other->visibilityMask, playerMask, (flags & ShareExploration) != 0);
    SetPlayerMaskBits(supplyMask, other->playerMask, (flags & ShareSupply) != 0);

    const unsigned int previousControlMask = controlMask;
    SetPlayerMaskBits(controlMask, other->playerMask, (flags & ShareControl) != 0);

    if (g_game->activeMapState &&
        (g_game->currentPlayer == this || g_game->currentPlayer == other) &&
        previousControlMask != controlMask)
    {
        g_userInput->ClearSelection(1);
    }
}

void PlayerState::MarkOneTimeCommandUsed(int command)
{
    oneTimeCommands.MarkCommandUsed(command);
}

void PlayerState::ResetOneTimeCommand(int command)
{
    oneTimeCommands.ResetCommand(command);
}
