#include "game/PlayerBonus.h"

#include "base/Logger.h"
#include "editor/ConversationEditor.h"
#include "engine/Scriptable.h"
#include "game/GameSettings.h"
#include "game/ScriptAI.h"
#include "game/ScriptMap.h"
#include "game/Settlement.h"
#include "game/Squad.h"
#include "platform/CRuntime.h"
#include "platform/DirectoryEnumerator.h"
#include "resource/HandleObject.h"
#include "resource/PersistStream.h"
#include "resource/TranslationTable.h"
#include "resource/XmlParser.h"
#include "ui/GameControlLoader.h"
#include "ui/MultiplayerLobby.h"
#include "world/ExplorationMap.h"
#include "world/MapObject.h"
#include "world/World.h"

#include "stl/algorithm.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
enum class PersistentClassId : unsigned short
{
    HandleObject = 0xb,
    DestinationLock = 0xc,
    RetryPath = 0xd,
    CooperativePath = 0xe,
    SimplePath = 0xf,
    Unit = 0x10,
    Decoration = 0x11,
    ScriptObject = 0x12,
    Building = 0x13,
    Barrack = 0x14,
    Hero = 0x15,
    Holder = 0x16,
    ItemHolder = 0x17,
    Outpost = 0x18,
    GroupQuery = 0x19,
    NamedObjectQuery = 0x1a,
    Settlement = 0x1b,
    TownHall = 0x1c,
    Wagon = 0x1d,
    Warehouse = 0x1e,
    ItemPointCommand = 0x1f,
    VoidCommand = 0x20,
    PointCommand = 0x21,
    ObjectCommand = 0x22,
    ItemObjectCommand = 0x23,
    ArrowShot = 0x24,
    Feedback = 0x25,
    Formation = 0x26,
    Area = 0x27,
    AdventureArea = 0x28,
    Druid = 0x29,
    MapObject = 0x2a,
    ClassPlayerAreaQuery = 0x2b,
    SetOperationQuery = 0x2c,
    SettlementBuildingsQuery = 0x2d,
    SettlementUnitsQuery = 0x2e,
    PlayerFlagsQuery = 0x2f,
    RectangleFilteredQuery = 0x30,
    AlternateComplexQuery = 0x31,
    ObjectsInSightQuery = 0x32,
    AttachedUnitsQuery = 0x33,
    PartyQuery = 0x34,
    ObjectQuery = 0x35,
    FireSmoke = 0x36,
    FireSmokePoint = 0x37,
    Gate = 0x38,
    Ship = 0x39,
    Tavern = 0x3a,
    Teleport = 0x3b,
    Ghost = 0x3c,
    Army = 0x3d,
    AI = 0x3e,
    Squad = 0x3f,
    GlobalSpells = 0x40,
    Fog = 0x41,
    ExplorationMap = 0x42,
    AIHelper = 0x43,
    TilePathfinder = 0x44,
    SmartPathfinder = 0x45,
    SettingsReader = 0x46,
    CompactConfiguration = 0x47,
    ExtendedConfiguration = 0x48,
    DerivedExtendedConfiguration = 0x49,
    AlternateExtendedConfiguration = 0x4a,
    MultiplayerSettings = 0x4b,
    ConversationFeedback = 0x4c,
    Item = 0x4d,
    Sacrifice = 0x4e,
    SequenceManager = 0x4f,
    Sequence = 0x50,
    PlayerBonus = 0x51,
    FlyingUnit = 0x52,
    ConversationFeedbackManager = 0x53,
    TeamStatus = 0x54,
    Catapult = 0x55,
    CatapultShot = 0x56,
    PlayerScripts = 0x57,
    ProtectiveSacrifice = 0x58,
};

const unsigned int kBonusPlayerCount = 8;
const unsigned int kBonusCallInterval = 100;
const unsigned short kNoSettlementHandle = 0xffff;

struct BonusScriptTarget
{
    unsigned short settlementId;
    unsigned short firstReserved;
    unsigned short secondReserved;
};

Logger* GetBonusLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

const unsigned int kNoBonusScript = ~0u;

void FormatBonusDisplayName(char* displayName)
{
    if (!displayName[0])
    {
        return;
    }

    bool previousSpace = false;
    for (unsigned int index = 1; ; ++index)
    {
        char character = displayName[index];
        if (isupper(character) && !previousSpace)
        {
            character = static_cast<char>(tolower(character));
        }
        previousSpace = character == ' ';
        displayName[index] = character;
        if (!character)
        {
            return;
        }
    }
}
}

void* CreateCVXPlayerBonus()
{
    return new CVXPlayerBonus(false);
}

const char* CVXPlayerBonus::GetClassName()
{
    return g_playerBonusClassName;
}

void* CVXPlayerBonus::CastTo(const char* className)
{
    if (className == g_playerBonusClassName)
    {
        return this;
    }
    return CVXScriptable::CastTo(className);
}

CVXPlayerBonus::CVXPlayerBonus() : CVXScriptable(g_game->threadManagers[0], 1, 1, 1)
{
}

CVXPlayerBonus::~CVXPlayerBonus()
{
}

void CVXPlayerBonus::StartPlayerBonusScript(unsigned int playerId, stl::string scriptName,
                                          CVXSettlement* settlement)
{
    if (g_scriptLibrary->CompileScriptFile(scriptName.c_str(), scriptName.c_str(),
                                         "void, Settlement set, int playerid", false))
    {
        if (GetBonusLogger()->reportInvalidThread)
        {
            LogFormatted(GetBonusLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetBonusLogger(), "Error compiling bonus script %s",
                                               scriptName.c_str());
        }
        return;
    }
    if (stl::find(bonusScripts.begin(), bonusScripts.end(), scriptName) == bonusScripts.end())
    {
        bonusScripts.push_back(scriptName);
    }
    BonusScriptTarget target = {settlement ? static_cast<unsigned short>(settlement->Handle) :
                                            kNoSettlementHandle, 0, 0};
    ::ScheduleScriptCall(this, playerId, scriptName.c_str(), 0, kBonusCallInterval, target, playerId + 1);
}

void CVXPlayerBonus::InitializePlayerBonuses(TVXBasicGameSettings* mapSettings)
{
    bool initialized[kBonusPlayerCount] = {};
    stl::vector<FixedStringPair> scripts;
    EnumerateBonusScripts(&scripts);

    for (CVXSettlement* settlement : g_world->settlements)
    {
        if (!settlement || initialized[settlement->player->playerIndex])
        {
            continue;
        }

        CVXMapObj* centralBuilding = static_cast<CVXMapObj*>(ResolveHandle(settlement->centralBuildingId));
        if (!centralBuilding->GetSelectionClass()->IsDerivedFromName("BaseTownhall"))
        {
            continue;
        }

        unsigned int playerId = settlement->player->playerIndex;
        initialized[playerId] = true;
        unsigned int scriptIndex = mapSettings->players[playerId].configurationMode;
        if (scriptIndex == kNoBonusScript || scriptIndex >= scripts.size())
        {
            continue;
        }

        unsigned int ownerId = settlement->GetPlayerId();
        FixedStringPair& script = scripts[mapSettings->players[ownerId].configurationMode];
        StartPlayerBonusScript(settlement->GetPlayerId(), stl::string(script.scriptPath), settlement);
    }

    for (unsigned int playerId = 0; playerId < kBonusPlayerCount; ++playerId)
    {
        PlayerData& player = mapSettings->players[playerId];
        if (initialized[playerId] || !player.active || player.configurationMode == kNoBonusScript ||
            player.configurationMode >= scripts.size())
        {
            continue;
        }

        StartPlayerBonusScript(playerId, stl::string(scripts[player.configurationMode].scriptPath), nullptr);
    }
}

__declspec(noinline) bool CompareBonusScriptNames(FixedStringPair left, FixedStringPair right)
{
    return strcmp(left.displayName, right.displayName) < 0;
}

void EnumerateBonusScripts(stl::vector<FixedStringPair>* scripts)
{
    DialogFileSearch search;
    char displayName[256];
    FixedStringPair empty;
    for (const char* error = g_findFirst(&search, "Data/BonusScripts"); !error; error = g_findNext(&search))
    {
        if (search.attributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            continue;
        }

        const char* extension = strchr(search.filename, '.');
        if (!extension || _stricmp(extension + 1, "vs") != 0)
        {
            continue;
        }

        empty.scriptPath[0] = '\0';
        empty.displayName[0] = '\0';
        scripts->push_back(empty);

        FixedStringPair& script = scripts->back();
        sprintf(script.scriptPath, "Data/BonusScripts/%s", search.filename);

        unsigned int nameLength = static_cast<unsigned int>(extension - search.filename);
        strncpy(displayName, search.filename, nameLength);
        displayName[nameLength] = '\0';
        FormatBonusDisplayName(displayName);
        strcpy(script.displayName, displayName);
    }

    stl::sort(scripts->begin(), scripts->end(), CompareBonusScriptNames);

    for (FixedStringPair& script : *scripts)
    {
        const char* separator = strchr(script.displayName, ' ');
        if (separator)
        {
            const char* suffix = separator + 1;
            memmove(script.displayName, suffix, strlen(suffix) + 1);
        }
        TranslateFormat(g_gameLocalization, script.displayName, "%s1", script.displayName);
    }
}

void CVXPlayerBonus::Persist(CVXPersistStream* stream)
{
    {
        PersistTagScope compiledScripts(stream, "compiledscripts");
        int count;
        {
            XmlTagScope properties(stream, "properties");
            if (!stream->loading)
            {
                count = bonusScripts.size();
            }
            stream->SerializeInt(&count, "count");
            if (stream->loading)
            {
                bonusScripts.clear();
            }
        }
        for (unsigned int index = 0; index < static_cast<unsigned int>(count); ++index)
        {
            XmlTagScope object(stream, "object");
            if (!stream->loading)
            {
                stream->SerializeString(&bonusScripts[index], "bonusscript");
            }
            else
            {
                stl::string scriptName;
                scriptName.reserve(7);
                PersistString(&scriptName, stream, "bonusscript");
                bonusScripts.push_back(scriptName);
            }
        }
    }
    if (stream->loading == 1)
    {
        for (const stl::string& scriptName : bonusScripts)
        {
            CompileBonusScript(scriptName);
        }
    }
    CVXScriptable::Persist(stream);
}

void CompileBonusScript(stl::string scriptName)
{
    if (g_scriptLibrary->CompileScriptFile(scriptName.c_str(), scriptName.c_str(),
                                         "void, Settlement set, int playerid", 0))
    {
        const char* errorMessage = g_iniInvalidIntegerError;
        throw errorMessage;
    }
}

FixedStringPair* FixedStringPair::Assign(const FixedStringPair* source)
{
    strcpy(scriptPath, source->scriptPath);
    strcpy(displayName, source->displayName);
    return this;
}
