#include "game/AI.h"

#include "app/GameSession.h"
#include "base/Logger.h"
#include "base/StandardContainers.h"
#include "base/Strings.h"
#include "base/TextParsing.h"
#include "engine/ScriptInterpreter.h"
#include "engine/ScriptLibrary.h"
#include "engine/ScriptObjectList.h"
#include "engine/ScriptRegistry.h"
#include "engine/Scriptable.h"
#include "engine/ThreadManager.h"
#include "game/AIExecution.h"
#include "game/ArmySquad.h"
#include "game/Command.h"
#include "game/CounterUnitTable.h"
#include "game/Gaika.h"
#include "game/GaikaState.h"
#include "game/GlobalAI.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "game/ScriptExecution.h"
#include "game/ScriptGaika.h"
#include "game/ScriptMap.h"
#include "game/ScriptObjectLists.h"
#include "game/Settlement.h"
#include "game/Ship.h"
#include "game/Unit.h"
#include "resource/HandleObject.h"
#include "resource/IndexedResourceReader.h"
#include "resource/IniConfiguration.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "ui/GameConsole.h"
#include "ui/GameControlLoader.h"
#include "world/MapObject.h"
#include "world/SmartPathGraph.h"

#include "stl/algorithm.h"
#include "stl/deque.h"
#include "stl/memory.h"
#include "stl/set.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
const unsigned int kAIUpdateThreadId = 1;
const unsigned int kAIUpdateThreadCount = 1;
const int kAIPlayerCount = 16;
const short kEasyAIDifficulty = 1;
const short kNormalAIDifficulty = 2;
const short kHardAIDifficulty = 3;
const unsigned int kInvalidThreadId = 0x12345678;
const unsigned int kExtraAIScriptSlots = 32;
const unsigned int kUnassignedScriptSlot = static_cast<unsigned int>(-1);
const int kLoading = 1;
const short kDefaultAIDifficulty = kHardAIDifficulty;

enum
{
    GaikaScriptSlotBase = 32,
    AIUpdateThreadId = 1,
    AIUpdateInterval = 500,
    AIScriptFilenameCapacity = 256,
    GaikaPriorityChanged = 1
};

void BuildAIScriptFilename(char (&filename)[AIScriptFilenameCapacity], unsigned int script)
{
    strcpy(filename, GetAIStateConstantName(script));
    strcat(filename, g_aiScriptFileSuffix);
}

const unsigned short UnspecifiedScriptType = 0x101;
const unsigned short VoidScriptType = 0;
const unsigned short StringScriptType = 11;
const unsigned short UnspecifiedParameterCount = 0xffff;
const unsigned int LastAIHelperScriptIndex = 127;
const unsigned int ScriptMetadataEntryCount = 16;
const unsigned int AIHelperPathCapacity = 256;

bool HasHelperSignature(const ScriptMetadata& metadata, unsigned int argumentCount)
{
    if (metadata.state != VoidScriptType || metadata.selectedIndex != argumentCount)
    {
        return false;
    }
    for (unsigned int index = 0; index < metadata.selectedIndex; ++index)
    {
        if (metadata.entries[index].state != StringScriptType || metadata.entries[index].typeDetail != 0)
        {
            return false;
        }
    }
    return true;
}

enum
{
    FirstAIScriptSlot = 32,
    ArchiveSaving = 0,
    ArchiveLoading = 1
};

#pragma pack(push, 1)
struct SettlementScriptArgument
{
    unsigned short settlement;
    unsigned int reserved;
};
#pragma pack(pop)

void PersistHelperIdentifier(stl::string& name, unsigned int& id, CVXPersistStream* stream)
{
    {
        XmlTagScope key(stream, "key");
        PersistString(&name, stream, "id");
    }
    {
        XmlTagScope value(stream, "value");
        PersistInt(&id, stream, "id");
    }
}

unsigned short GetSettlementScriptSlot(const CVXSettlement* settlement)
{
    const unsigned int regionCount = g_globalAI->regionsEnd - g_globalAI->regions;
    return static_cast<unsigned short>(regionCount + settlement->settlementNumber + FirstAIScriptSlot);
}

template<class Value, class PersistElement>
static void PersistAIValues(stl::vector<Value>& values, CVXPersistStream* stream, const char* tag,
                            PersistElement persistElement)
{
    PersistTagScope collection(stream, tag);
    unsigned int count;
    {
        XmlTagScope properties(stream, "properties");
        if (stream->loading == ArchiveSaving)
            count = values.size();
        int serializedCount = static_cast<int>(count);
        stream->SerializeInt(&serializedCount, "count");
        count = static_cast<unsigned int>(serializedCount);
        if (stream->loading != ArchiveSaving)
            values.clear();
    }
    for (unsigned int index = 0; index < count; ++index)
    {
        XmlTagScope object(stream, "object");
        if (stream->loading == ArchiveSaving)
        {
            persistElement(values[index], false);
        }
        else
        {
            Value value;
            persistElement(value, true);
            values.push_back(value);
        }
    }
}

union AIArchiveScalar
{
    unsigned int count;
    unsigned short script;
};

constexpr unsigned int kPlayerIdentifierMask = 0xf;
constexpr unsigned int kSquadIdentifierMask = 0xfff;
constexpr unsigned int kSquadIdentifierShift = 4;
constexpr unsigned int kScriptWordMask = 0xffff;
constexpr int kPlayerCount = 16;

unsigned int PackSquadIdentifier(unsigned int playerIndex, unsigned int squadIndex)
{
    return (playerIndex & kPlayerIdentifierMask) |
        ((squadIndex & kSquadIdentifierMask) << kSquadIdentifierShift);
}

PlayerState* GetInlineScriptPlayer(int playerIndex)
{
    return playerIndex < kPlayerCount ? &g_game->players[playerIndex] : nullptr;
}

void SelectAiScript(PlayerState* player, const char* filename)
{
    if (player && player->ai && player->ai->name.c_str()[0])
    {
        strcpy(g_aiScriptPathSuffix, player->ai->name.c_str());
        strcat(g_aiScriptPathSuffix, kDirectorySlashSuffix);
        strcat(g_aiScriptPathSuffix, filename);
        if (g_scriptLibrary->FindScript(g_aiScriptPathBuffer))
        {
            return;
        }
    }

    strcpy(g_aiScriptPathSuffix, filename);
}

enum GaikaFlag
{
    GaikaPrioritized = 1,
    GaikaExplore = 2,
    GaikaNoRecruit = 8,
    GaikaNoAttack = 16
};

constexpr unsigned int InvalidScriptSlot = 0xffffffffu;
constexpr unsigned int FirstDynamicScriptSlot = 3;
constexpr unsigned int ScriptSlotLimit = 32;
constexpr unsigned int AIScriptCallInterval = 100;
constexpr int PlayerCount = 16;

void WritePlayerScriptContext(CVXAI& ai, ScriptExecutionState& state)
{
    char text[20];
    sprintf(text, "%d", ai.player);
    state.context->ReplaceText(text);
}

void PrintAIVariableLine(const char* line)
{
    PrintConsoleFormatted(g_game->console, line);
    FormatSharedString("%s\n", line);
}

const unsigned int kFirstAIScriptSlot = 32;
const unsigned int kAllSquadFlags = 0xffff;
const unsigned int kTransportOppositionKinds = 4;
const unsigned char kEmptyIteratorInitialized = 1;

enum
{
    IniSectionBuckets = 32,
    IniEntryBuckets = 128
};

enum AIDifficulty
{
    DifficultyEasy = 1,
    DifficultyNormal = 2,
    DifficultyHard = 3
};

// By-reference script argument: the handle of a native variable the script writes to.
struct ScriptOutputArgument
{
    unsigned short handle;
    unsigned short unused[2];
};

CVXAI* FindPlayerAI(int playerIndex)
{
    return playerIndex < PlayerCount ? g_game->players[playerIndex].ai : nullptr;
}

bool HasPrefix(const char* text, const char* prefix)
{
    return _memicmp(text, prefix, strlen(prefix)) == 0;
}

void AppendSetBitIndices(char* line, unsigned int mask)
{
    bool needsSeparator = false;
    for (int bit = 0; bit < 32; ++bit)
    {
        if (!(mask & (1u << bit)))
            continue;
        if (needsSeparator)
            strcat(line, kListSeparator);
        sprintf(line + strlen(line), "%d", bit);
        needsSeparator = true;
    }
}

// Prefers the profile's own copy of the script and falls back to the shared one.
void SelectCheckMaikaScript(int playerIndex)
{
    const PlayerState* player = g_game->GetPlayerByIndex(playerIndex);
    const CVXAI* ai = player ? player->ai : nullptr;
    if (ai && *ai->name.c_str())
    {
        strcpy(g_aiScriptPathSuffix, ai->name.c_str());
        strcat(g_aiScriptPathSuffix, kDirectorySlashSuffix);
        strcat(g_aiScriptPathSuffix, g_checkMaikaScriptName);
        if (g_scriptLibrary->FindScript(g_aiScriptPathBuffer))
            return;
    }
    strcpy(g_aiScriptPathSuffix, g_checkMaikaScriptName);
}

bool IsMaikaAccepted(int playerIndex, const MaikaEntry& entry)
{
    int rejection = 0;
    unsigned short handleStorage;
    const unsigned short handle = *AllocateAsyncHandle(&handleStorage, &rejection);
    const ScriptOutputArgument output = {handle};
    SelectCheckMaikaScript(playerIndex);
    const char* error = ExecuteNamedScript(g_scriptLibrary, g_aiScriptPathBuffer, output, playerIndex + 1,
        entry.source, entry.destination, entry.maika);
    ReleaseHandle(handle);
    return !error && !rejection;
}

IniRecord* RecordFromWord(unsigned int record)
{
    return reinterpret_cast<IniRecord*>(record);
}

void CollectSectionKeys(IniFile& configuration, const char* sectionName, stl::set<stl::string>& names)
{
    for (IniRecord* record = RecordFromWord(configuration.GetConfiguration()->FindSectionResultWord(sectionName));
         record; record = RecordFromWord(ReadOptionalRecordLeadingWord(record)))
    {
        names.insert(stl::string(GetOptionalRecordKeyMember(record)));
    }
}

const char* GetDifficultyName(unsigned short difficulty)
{
    switch (difficulty)
    {
    case DifficultyEasy:
        return "Easy";
    case DifficultyNormal:
        return "Normal";
    case DifficultyHard:
        return "Hard";
    default:
        return nullptr;
    }
}

const char* GetVariableConstantName(unsigned int index)
{
    if (!g_aiVariableNameBase)
        return "?!?";
    return g_scriptCompilerDiagnostics->constantDefinitions[g_aiVariableNameBase + index].name;
}

class ScopedScriptResultHandle
{
public:
    explicit ScopedScriptResultHandle(unsigned int& value)
    {
        handle = *AllocateAsyncHandle(&handle, &value);
    }

    ~ScopedScriptResultHandle()
    {
        ReleaseHandle(handle);
    }

    unsigned short handle;
};

char* SelectAIScriptPath(int playerIndex, const char* filename)
{
    if (playerIndex < PlayerCount)
    {
        CVXAI* ai = g_game->players[playerIndex].ai;
        if (ai && *ai->name.c_str())
        {
            strcpy(g_aiScriptPathSuffix, ai->name.c_str());
            strcat(g_aiScriptPathSuffix, kDirectorySlashSuffix);
            strcat(g_aiScriptPathSuffix, filename);
            if (g_scriptLibrary->FindScript(g_aiScriptPathBuffer))
            {
                return g_aiScriptPathBuffer;
            }
        }
    }

    strcpy(g_aiScriptPathSuffix, filename);
    return g_aiScriptPathBuffer;
}

struct ScriptResultReference
{
    unsigned short handle;
    unsigned short reserved[2];
};

void SelectAiScriptByDereferencedName(PlayerState* player, const char* filename)
{
    if (player && player->ai && *player->ai->name.c_str())
    {
        strcpy(g_aiScriptPathSuffix, player->ai->name.c_str());
        strcat(g_aiScriptPathSuffix, kDirectorySlashSuffix);
        strcat(g_aiScriptPathSuffix, filename);
        if (g_scriptLibrary->FindScript(g_aiScriptPathBuffer))
        {
            return;
        }
    }
    strcpy(g_aiScriptPathSuffix, filename);
}

const unsigned int kScriptIdentifierMask = 65535;
const unsigned int kAISectionIndexSize = 32;
const unsigned int kAIEntryIndexSize = 128;
const char kLowercaseToUppercase = 'a' - 'A';

// g_aiProfileNamesBegin, g_aiProfileNamesEnd and g_aiProfileNamesCapacityEnd are the three words of one
// stl::vector<stl::string>: the program grows it as such.
stl::vector<stl::string>& AIProfileNames()
{
    return *reinterpret_cast<stl::vector<stl::string>*>(&g_aiProfileNamesBegin);
}

enum
{
    kStrengthBonusFlag = 0x400,
    kMaxHealthWeightDivisor = 4,
    kStrengthFlagBonus = 3,
    kStrengthLevelOffset = 12,
    kStrengthScale = 1000
};

int EvaluateUnitStrength(CVXUnit* unit)
{
    unsigned int base = static_cast<unsigned int>(unit->maxhealth / kMaxHealthWeightDivisor) + unit->health;
    unsigned int factor = unit->GetLevel() + 1u;
    if (unit->GetUnitFlags(kStrengthBonusFlag))
    {
        factor += kStrengthFlagBonus;
    }
    unsigned int total = static_cast<unsigned int>(unit->defenserange) + unit->defensemelee
        + unit->maxattack + unit->minattack;
    int product = static_cast<int>(total * (factor + kStrengthLevelOffset) * base);
    return product / kStrengthScale + 1;
}

const int kAIPlayerEnabled = 1;
const unsigned short kFirstVisibilityRegion = 1;

void DestroyAIState()
{
    g_aiUnitTrackingEnabled = 0;
    for (int playerIndex = 0; playerIndex < kAIPlayerCount; ++playerIndex)
    {
        PlayerState& player = g_game->players[playerIndex];
        if (player.ai)
        {
            delete player.ai;
            player.ai = nullptr;
        }
    }

    if (!g_globalAI)
    {
        return;
    }
    delete g_globalAI;
    g_globalAI = nullptr;
}
}

unsigned int CVXAI::GetThreadCount()
{
    return CVXScriptable::GetThreadCount() + kAIUpdateThreadCount;
}

void* CreateAI()
{
    return new CVXAI();
}

void CVXAI::DispatchThread(void* context)
{
    ThreadRecord* thread = static_cast<ThreadRecord*>(context);
    if (thread->id == kAIUpdateThreadId)
    {
        Update(thread);
        return;
    }
    if (thread->id != kInvalidThreadId)
    {
        CVXScriptable::DispatchThread(context);
        return;
    }
    if (GetLogger()->reportInvalidThread)
    {
        LogFormatted(GetLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetLogger(), "Invalid thread ID: %d", thread->id);
    }
}

void* CreateAIHelper()
{
    return new CVXAIHelper();
}

const char* CVXAIHelper::GetClassName()
{
    return g_cvxAIHelperClassName;
}

void* CVXAIHelper::CastTo(const char* className)
{
    if (className == g_cvxAIHelperClassName)
        return this;
    return CVXScriptable::CastTo(className);
}

CVXAIHelper::CVXAIHelper(ThreadManager* manager, unsigned int interval)
    : CVXScriptable(manager, 1, 1, 1), helperIds(stl::less<stl::string>()), execInterval(interval)
{
}

CVXAIHelper::~CVXAIHelper()
{
}

void CVXAIHelper::OnScriptFinished(int scriptId, unsigned int result)
{
    for (auto helper = helperIds.begin(); helper != helperIds.end(); ++helper)
    {
        if (helper->second == scriptId)
        {
            helperIds.erase(helper);
            return;
        }
    }
}

int CVXAIHelper::RunAIHelper(const char* name, const char* helperName, unsigned int parameterCount,
    const char* firstArgument, const char* secondArgument, const char* thirdArgument, const char* fourthArgument,
    const char* fifthArgument, const char* sixthArgument, const char* seventhArgument)
{
    unsigned int scriptIndex;
    FindUnusedScriptIndex(&scriptIndex, 0, LastAIHelperScriptIndex);

    char path[AIHelperPathCapacity];
    sprintf(path, "data/ai helpers/%s.vs", helperName);

    ScriptMetadata metadata;
    metadata.state = UnspecifiedScriptType;
    metadata.selectedIndex = UnspecifiedParameterCount;
    for (unsigned int index = 0; index < ScriptMetadataEntryCount; ++index)
    {
        metadata.entries[index].state = UnspecifiedScriptType;
    }

    if (g_scriptLibrary->CompileScriptFileWithMetadata(path, path, false, &metadata))
    {
        ReportScriptError("AI helper %s not found", path);
        return 0;
    }

    if (stl::find(compiledHelpers.begin(), compiledHelpers.end(), path) == compiledHelpers.end())
    {
        compiledHelpers.push_back(path);
    }

    if (!HasHelperSignature(metadata, parameterCount))
    {
        ReportScriptError("Invalid parms for %s AI helper", path);
        return 0;
    }

    switch (metadata.selectedIndex)
    {
    case 0:
        ::ScheduleScriptCall(this, scriptIndex, path, 0, execInterval);
        break;
    case 1:
        ::ScheduleScriptCall(this, scriptIndex, path, 0, execInterval, firstArgument);
        break;
    case 2:
        ::ScheduleScriptCall(this, scriptIndex, path, 0, execInterval, firstArgument, secondArgument);
        break;
    case 3:
        ::ScheduleScriptCall(this, scriptIndex, path, 0, execInterval, firstArgument, secondArgument,
            thirdArgument);
        break;
    case 4:
        ::ScheduleScriptCall(this, scriptIndex, path, 0, execInterval, firstArgument, secondArgument,
            thirdArgument, fourthArgument);
        break;
    case 5:
        ::ScheduleScriptCall(this, scriptIndex, path, 0, execInterval, firstArgument, secondArgument,
            thirdArgument, fourthArgument, fifthArgument);
        break;
    case 6:
        ::ScheduleScriptCall(this, scriptIndex, path, 0, execInterval, firstArgument, secondArgument,
            thirdArgument, fourthArgument, fifthArgument, sixthArgument);
        break;
    case 7:
        ::ScheduleScriptCall(this, scriptIndex, path, 0, execInterval, firstArgument, secondArgument,
            thirdArgument, fourthArgument, fifthArgument, sixthArgument, seventhArgument);
        break;
    }

    helperIds[name] = scriptIndex;
    return 1;
}

void CVXAIHelper::StopAIHelper(const char* name)
{
    if (helperIds.find(name) == helperIds.end())
    {
        return;
    }
    StopScript(helperIds[name], 1, 0);
}

void CVXAIHelper::Persist(CVXPersistStream* stream)
{
    {
        PersistTagScope group(stream, "idmap");
        XmlTagScope properties(stream, "properties");
        int count = 0;
        if (stream->loading == ArchiveSaving)
        {
            count = helperIds.size();
            stream->SerializeInt(&count, "count");
            for (const auto& entry : helperIds)
            {
                stl::string id = entry.first;
                unsigned int value = static_cast<unsigned int>(entry.second);
                PersistHelperIdentifier(id, value, stream);
            }
        }
        else
        {
            stream->SerializeInt(&count, "count");
            helperIds.clear();
            for (unsigned int index = 0; index != static_cast<unsigned int>(count); ++index)
            {
                stl::string id;
                unsigned int value;
                PersistHelperIdentifier(id, value, stream);
                helperIds[id] = static_cast<int>(value);
            }
        }
    }
    stream->SerializeInt(&execInterval, "execinterval");
    PersistAIValues(compiledHelpers, stream, "compiledhelpers",
        [stream](stl::string& value, bool loading)
        {
            if (loading)
                PersistString(&value, stream, "helperscript");
            else
                stream->SerializeString(&value, "helperscript");
        });
    if (stream->loading == ArchiveLoading)
    {
        for (const stl::string& helper : compiledHelpers)
            CompileAIHelperScript(helper);
    }
    CVXScriptable::Persist(stream);
}

void CompileAIHelperScript(stl::string script)
{
    if (g_scriptLibrary->CompileScriptFileWithMetadata(script.c_str(), script.c_str(), false, nullptr))
        throw static_cast<const char*>(g_iniInvalidIntegerError);
}

const char* CVXAI::GetClassName()
{
    return kAiRuntimeClassName;
}

void* CVXAI::CastTo(const char* className)
{
    if (className == kAiRuntimeClassName)
    {
        return this;
    }
    return CVXScriptable::CastTo(className);
}

CVXAI::CVXAI(ThreadManager* manager, int playerIndex, unsigned short gaikaCount)
    : CVXScriptable(manager, 1, 0, 0), laikas(gaikaCount), gaikaMap(gaikaCount, 0),
      variables(g_aiVariableCount, 0)
{
    executionAI = new CExecutionAI(this);
    player = playerIndex;
    difficulty = static_cast<unsigned short>(g_editableGameSettings->players[playerIndex].controlFlags);
    if (difficulty != kEasyAIDifficulty && difficulty != kNormalAIDifficulty && difficulty != kHardAIDifficulty)
    {
        difficulty = kDefaultAIDifficulty;
    }
    name = g_editableGameSettings->players[playerIndex].ai;
    for (unsigned short gaikaId = 0; gaikaId < gaikaCount; ++gaikaId)
    {
        gaikaMap[gaikaId] = gaikaId;
        LAIKA& state = laikas[gaikaId];
        state.gaikaId = gaikaId;
        state.priority = 0;
        state.flags = 0;
        state.strategy = 0;
        state.strategyData = 0;
        state.lastSeen = 0;
    }
}

CVXAI::~CVXAI()
{
    delete executionAI;
}

void CVXAI::InitializeScripts()
{
    CVXScriptable::InitializeScripts(static_cast<unsigned int>(g_globalAI->regionsEnd - g_globalAI->regions) + g_world->settlements.size() + kExtraAIScriptSlots);
    ScheduleThread(kAIUpdateThreadId, 0);
    InitializePlayerAIVariables(player);
    RunAIScript(this, "Main.vs", "void", kUnassignedScriptSlot);
    settlementScripts.clear();
    for (unsigned int index = 0; index < g_world->settlements.size(); ++index)
    {
        settlementScripts.push_back(0);
    }
}

void CVXAI::Persist(CVXPersistStream* stream)
{
    FormatSharedString("CVXAI::Persist()\n");
    CVXScriptable::Persist(stream);
    if (stream->loading == ArchiveLoading)
    {
        executionAI = new CExecutionAI(this);
    }
    executionAI->Persist(stream);
    stream->SerializeUnsignedInt(&player, "player");
    stream->SerializeString(&name, "profile");
    stream->SerializeUShort(&difficulty, "difficulty");

    AIArchiveScalar serialized;
    serialized.count = reinterpret_cast<unsigned int>(stream);
    unsigned int& count = serialized.count;
    int loadedVariable;
    {
        PersistTagScope collection(stream, "Vars");
        {
            XmlTagScope properties(stream, "properties");
            if (stream->loading == ArchiveSaving)
            {
                count = variables.size();
                stream->SerializeInt(&count, "count");
            }
            else
            {
                stream->SerializeInt(&count, "count");
                variables.clear();
            }
        }
        for (unsigned int index = 0; index < count; ++index)
        {
            XmlTagScope object(stream, "object");
            if (stream->loading == ArchiveSaving)
            {
                stream->SerializeLong(&variables[index], "Var");
            }
            else
            {
                DispatchDwordRecordAfterIdentifierLookup(&loadedVariable, stream, "Var");
                variables.push_back(static_cast<unsigned int>(loadedVariable));
            }
        }
    }

    unsigned int shortCount = count;
    unsigned short& entry = serialized.script;
    {
        PersistTagScope collection(stream, "SettlementES");
        {
            XmlTagScope properties(stream, "properties");
            if (stream->loading == ArchiveSaving)
            {
                shortCount = settlementScripts.size();
                stream->SerializeInt(&shortCount, "count");
            }
            else
            {
                stream->SerializeInt(&shortCount, "count");
                settlementScripts.clear();
            }
        }
        for (unsigned int index = 0; index < shortCount; ++index)
        {
            XmlTagScope object(stream, "object");
            if (stream->loading == ArchiveSaving)
            {
                stream->SerializeUShort(&settlementScripts[index], "SES");
            }
            else
            {
                VisitAiPersistenceRecord(&entry, stream, "SES");
                settlementScripts.push_back(entry);
            }
        }
    }
    {
        PersistTagScope collection(stream, "GAIKAMap");
        {
            XmlTagScope properties(stream, "properties");
            if (stream->loading == ArchiveSaving)
            {
                shortCount = gaikaMap.size();
                stream->SerializeInt(&shortCount, "count");
            }
            else
            {
                stream->SerializeInt(&shortCount, "count");
                gaikaMap.clear();
            }
        }
        for (unsigned int index = 0; index < shortCount; ++index)
        {
            XmlTagScope object(stream, "object");
            if (stream->loading == ArchiveSaving)
            {
                stream->SerializeUShort(&gaikaMap[index], "GM");
            }
            else
            {
                VisitAiPersistenceRecord(&entry, stream, "GM");
                gaikaMap.push_back(entry);
            }
        }
    }
    {
        PersistTagScope collection(stream, "LAIKAs");
        {
            XmlTagScope properties(stream, "properties");
            if (stream->loading == ArchiveSaving)
            {
                count = laikas.size();
                stream->SerializeInt(&count, "count");
            }
            else
            {
                stream->SerializeInt(&count, "count");
                laikas.clear();
            }
        }
        for (unsigned int index = 0; index < count; ++index)
        {
            XmlTagScope object(stream, "object");
            if (stream->loading == ArchiveSaving)
            {
                laikas[index].Persist(stream);
            }
            else
            {
                LAIKA value;
                value.Persist(stream);
                laikas.push_back(value);
            }
        }
    }
}

void CVXAI::SetGaikaPriority(unsigned short entryIndex, int priority)
{
    if (entryIndex == 0 || entryIndex >= laikas.size())
    {
        return;
    }

    LAIKA& entry = laikas[entryIndex];
    const int previousPriority = entry.priority;
    if (previousPriority == priority)
    {
        return;
    }

    entry.priority = priority;
    entry.flags |= GaikaPrioritized;
    if (priority > previousPriority)
    {
        while (entryIndex > 1)
        {
            if (laikas[entryIndex - 1].priority >= priority)
            {
                return;
            }

            --gaikaMap[laikas[entryIndex].gaikaId];
            --entryIndex;
            ++gaikaMap[laikas[entryIndex].gaikaId];
            stl::swap(laikas[entryIndex], laikas[entryIndex + 1]);
        }
        return;
    }

    while (entryIndex + 1u < static_cast<unsigned short>(laikas.size()))
    {
        if (laikas[entryIndex + 1].priority <= priority)
        {
            return;
        }

        ++gaikaMap[laikas[entryIndex].gaikaId];
        --gaikaMap[laikas[entryIndex + 1].gaikaId];
        stl::swap(laikas[entryIndex], laikas[entryIndex + 1]);
        ++entryIndex;
    }
}

void CVXAI::Update(ThreadRecord*)
{
    executionAI->Update();
    ScheduleThread(AIUpdateThreadId, AIUpdateInterval);
}

void CVXAI::WriteStoredIntegerToScriptThreadText(int threadId)
{
    ScriptExecutionState* state = GetScriptThreadState(threadId);
    if (state)
    {
        WritePlayerScriptContext(*this, *state);
    }
}

unsigned int RunAIScript(CVXAI* ai, const char* filename, const char* declaration, unsigned int slot, ...)
{
    const char* scriptPath = ResolveAIScriptPath(ai->player, filename);
    if (!g_scriptLibrary->FindScript(scriptPath))
    {
        return InvalidScriptSlot;
    }

    if (slot == InvalidScriptSlot)
    {
        for (slot = FirstDynamicScriptSlot; slot < ScriptSlotLimit; ++slot)
        {
            if (!ai->GetScriptThreadState(slot))
            {
                break;
            }
        }
        if (slot == ScriptSlotLimit)
        {
            return InvalidScriptSlot;
        }
    }

    va_list arguments;
    va_start(arguments, slot);
    ai->ScheduleScriptCall(slot, scriptPath, 0, AIScriptCallInterval, arguments);
    va_end(arguments);

    ScriptExecutionState* state = ai->GetScriptThreadState(slot);
    if (state)
    {
        WritePlayerScriptContext(*ai, *state);
    }
    return slot;
}

unsigned int CVXAI::GetGaikaStrategy(unsigned int gaikaId)
{
    const unsigned short id = static_cast<unsigned short>(gaikaId);
    if (!id)
    {
        return 0;
    }
    const unsigned short index = id < gaikaMap.size() ? gaikaMap[id] : 0;
    if (!GetScriptThreadState(id + kFirstAIScriptSlot))
    {
        laikas[index].strategy = 0;
    }
    return laikas[index].strategy;
}

void CVXAI::RunGaikaStrategy(unsigned short gaikaId, unsigned int strategy)
{
    const unsigned short entryIndex = gaikaId < gaikaMap.size() ? gaikaMap[gaikaId] : 0;
    if (laikas[entryIndex].strategy != 0)
        StopScript(gaikaId + GaikaScriptSlotBase, 0, 0);
    laikas[entryIndex].strategy = static_cast<unsigned short>(strategy);
    if (static_cast<unsigned short>(strategy) == 0)
        return;

    char filename[AIScriptFilenameCapacity];
    BuildAIScriptFilename(filename, strategy);
    RunAIScript(this, filename, "void, GAIKA gaika", gaikaId + GaikaScriptSlotBase,
        static_cast<unsigned int>(gaikaId));
}

unsigned short CVXAI::GetSettlementEconomyScript(CVXSettlement* settlement)
{
    const unsigned short slot = GetSettlementScriptSlot(settlement);
    if (!GetScriptThreadState(slot))
        settlementScripts[settlement->settlementNumber] = 0;
    return settlementScripts[settlement->settlementNumber];
}

void CVXAI::RunSettlementEconomyScript(CVXSettlement* settlement, unsigned int script)
{
    const unsigned short slot = GetSettlementScriptSlot(settlement);
    if (!GetScriptThreadState(slot))
        settlementScripts[settlement->settlementNumber] = 0;
    if (settlementScripts[settlement->settlementNumber])
    {
        StopScript(GetSettlementScriptSlot(settlement), 0, 0);
    }
    settlementScripts[settlement->settlementNumber] = static_cast<unsigned short>(script);
    if (!static_cast<unsigned short>(script))
        return;

    char filename[256];
    strcpy(filename, GetAIStateConstantName(script));
    strcat(filename, g_aiScriptFileSuffix);
    const SettlementScriptArgument argument = {settlement->Handle, 0};
    RunAIScript(this, filename, "void, Settlement set",
        GetSettlementScriptSlot(settlement), argument);
}

void InitializeAIEmptyDequeIterator()
{
    if (!(g_emptyUintDequeIteratorInitializationFlags & kEmptyIteratorInitialized))
    {
        g_emptyUintDequeIteratorInitializationFlags |= kEmptyIteratorInitialized;
        g_emptyUintDequeIterator = stl::deque<unsigned int>::iterator();
    }
    atexit(CVXBasicGame::DestroyEmptyDequeIteratorAtExit);
}

void VisitAiPersistenceRecord(unsigned short* record, CVXPersistStream* stream, const char* tag)
{
    DoNothing();
    stream->SerializeUShort(record, tag);
}

void DumpPlayerAIVariables(int playerIndex, const char* prefix)
{
    char line[512];
    const CVXAI* ai = FindPlayerAI(playerIndex);
    if (!ai)
    {
        sprintf(line, "No AI for player %d", playerIndex + 1);
        PrintAIVariableLine(line);
        return;
    }

    sprintf(line, "AIVars for player %d (%s*):", playerIndex + 1, prefix);
    PrintAIVariableLine(line);

    for (unsigned short index = 0; index < g_aiVariableCount; ++index)
    {
        const char* name = GetAIVariableName(index);
        if (*prefix && !HasPrefix(name, prefix))
            continue;

        const unsigned int value = ai->variables[index];
        if (value && HasPrefix(name, "AIMV_"))
        {
            sprintf(line, "  %s = %04X (", name, value);
            AppendSetBitIndices(line, value);
            strcat(line, kClosingParenthesisToken);
        }
        else
        {
            sprintf(line, "  %s = %d", name, value);
        }
        PrintAIVariableLine(line);
    }
}

void ReplacePlayerAI(int playerIndex, const char* name, short difficulty)
{
    CVXAI*& ai = g_game->players[playerIndex].ai;
    if (ai)
    {
        delete ai;
        ai = nullptr;
    }

    ai = new CVXAI(g_game->threadManagers[0], playerIndex,
        static_cast<unsigned short>(g_globalAI->regionsEnd - g_globalAI->regions));

    if (name)
    {
        ai->name = name;
        for (char& letter : ai->name)
        {
            if (letter >= 'a' && letter <= 'z')
            {
                letter -= 'a' - 'A';
            }
        }
    }
    if (difficulty)
    {
        ai->difficulty = difficulty;
    }
    ai->InitializeScripts();
}

unsigned short CVXAI::GetRecordIndex(unsigned short gaikaId)
{
    return gaikaId < gaikaMap.size() ? gaikaMap[gaikaId] : 0;
}

int InitializeAIProfileNames()
{
    g_aiProfileNamesBegin = nullptr;
    g_aiProfileNamesEnd = nullptr;
    g_aiProfileNamesCapacityEnd = nullptr;
    return atexit(DestroyAIProfileNames);
}

void DestroyAIProfileNames()
{
    for (stl::string* profile = g_aiProfileNamesBegin; profile != g_aiProfileNamesEnd; ++profile)
    {
        profile->~string();
        CVXBasicGame::IgnoreOptionalNotification();
    }

    if (g_aiProfileNamesBegin)
    {
        stl::allocator<stl::string>().deallocate(g_aiProfileNamesBegin,
            g_aiProfileNamesCapacityEnd - g_aiProfileNamesBegin);
    }
}

CVXAI* ReadScriptSelectedPlayerFirstWord()
{
    const int playerIndex = ParseDecimalTextInteger(g_scriptVM->context);
    return g_game->players[playerIndex].ai;
}

char* ResolveAIScriptPath(int playerIndex, const char* filename)
{
    return SelectAIScriptPath(playerIndex, filename);
}

unsigned int EvaluateArmyNeedScript(unsigned short army, int playerIndex, unsigned int firstArgument,
    unsigned int secondArgument, unsigned int thirdArgument, unsigned int fourthArgument)
{
    unsigned int scriptResult = 0;
    ScopedScriptResultHandle resultHandle(scriptResult);
    ScriptObjectReference resultReference = {resultHandle.handle, 0};
    char* path = SelectAIScriptPath(playerIndex, g_armyNeedScriptFilename);
    const char* error = ExecuteNamedScript(g_scriptLibrary, path, resultReference, army, playerIndex + 1,
        firstArgument, secondArgument, thirdArgument, fourthArgument);
    return error ? 0 : scriptResult;
}

unsigned int EvaluateRecruitScript(unsigned int playerId, unsigned int recruitId,
    unsigned int argument, unsigned short* recruitResult)
{
    if (GetPlayerSquad(playerId, recruitId)->evaluation == 0)
    {
        return 0;
    }

    unsigned int evaluation = 0;
    unsigned short evaluationHandleStorage;
    const unsigned short evaluationHandle = *AllocateAsyncHandle(&evaluationHandleStorage, &evaluation);
    const ScriptObjectReference evaluationReference = { evaluationHandle, 0 };

    unsigned int selectedRecruit = 0;
    unsigned short recruitHandleStorage;
    const unsigned short recruitHandle = *AllocateAsyncHandle(&recruitHandleStorage, &selectedRecruit);
    const ScriptObjectReference recruitReference = { recruitHandle, 0 };

    SelectAiScript(g_game->GetPlayerByIndex(playerId), g_recruitScriptFilename);
    const char* error = ExecuteNamedScript(g_scriptLibrary, g_aiScriptPathBuffer, evaluationReference,
        PackSquadIdentifier(playerId, recruitId), argument & kScriptWordMask, recruitReference);

    *recruitResult = static_cast<unsigned short>(selectedRecruit);
    const unsigned int regionCount = static_cast<unsigned int>(
        stl::distance(g_globalAI->regions, g_globalAI->regionsEnd));
    if (static_cast<unsigned short>(selectedRecruit) >= regionCount)
    {
        *recruitResult = 0;
    }

    ReleaseHandle(recruitHandle);
    ReleaseHandle(evaluationHandle);
    return error ? 0 : evaluation;
}

bool ExecuteSendSquadScript(int playerIndex, unsigned int squadIndex, unsigned short argument)
{
    int accepted = 0;
    unsigned short handleStorage;
    const unsigned short handle = *AllocateAsyncHandle(&handleStorage, &accepted);
    const ScriptObjectReference reference = { handle, 0 };

    SelectAiScript(GetInlineScriptPlayer(playerIndex), g_sendSquadScriptFilename);
    const char* error = ExecuteNamedScript(g_scriptLibrary, g_aiScriptPathBuffer, reference,
        PackSquadIdentifier(playerIndex, squadIndex), argument);
    const bool success = !error && accepted != 0;
    ReleaseHandle(handle);
    return success;
}

int EvaluateMaxTakeScript(int playerId, unsigned short argument, int* taken)
{
    int maximum = 0;
    unsigned short maximumHandleStorage;
    const unsigned short maximumHandle = *AllocateAsyncHandle(&maximumHandleStorage, &maximum);
    const ScriptObjectReference maximumReference = { maximumHandle, 0 };

    *taken = 0;
    unsigned short takenHandleStorage;
    const unsigned short takenHandle = *AllocateAsyncHandle(&takenHandleStorage, taken);
    const ScriptObjectReference takenReference = { takenHandle, 0 };

    SelectAiScript(g_game->GetPlayerByIndex(playerId), g_maxTakeScriptFilename);
    const char* error = ExecuteNamedScript(g_scriptLibrary, g_aiScriptPathBuffer, maximumReference,
        playerId + 1, argument, takenReference);
    const int maximumTaken = error || maximum < 0 ? 0 : maximum;
    ReleaseHandle(takenHandle);
    ReleaseHandle(maximumHandle);
    return maximumTaken;
}

unsigned int EvaluateGAIKAStrategyScript(unsigned int parameter, int playerIndex)
{
    int strategy = 0;
    unsigned short handleStorage;
    const unsigned short handle = *AllocateAsyncHandle(&handleStorage, &strategy);
    const ScriptObjectReference reference = { handle, 0 };

    SelectAiScript(GetInlineScriptPlayer(playerIndex), g_gaikaStrategyScriptFilename);
    const char* error = ExecuteNamedScript(g_scriptLibrary, g_aiScriptPathBuffer, reference,
        static_cast<unsigned short>(parameter), playerIndex + 1);
    const int selectedStrategy = strategy;
    ReleaseHandle(handle);
    return error || selectedStrategy < 0 ? 0 : static_cast<unsigned short>(selectedStrategy);
}

int RunCheckMAIKAScript(int playerIndex, unsigned short source,
    unsigned short destination, unsigned short maika)
{
    unsigned int rejected = 0;
    unsigned short handleStorage;
    const unsigned short handle = *AllocateAsyncHandle(&handleStorage, &rejected);
    const ScriptResultReference reference = { handle, { 0, 0 } };
    SelectAiScriptByDereferencedName(GetInlineScriptPlayer(playerIndex), g_checkMaikaScriptName);
    const char* error = ExecuteNamedScript(g_scriptLibrary, g_aiScriptPathBuffer, reference,
        playerIndex + 1, source, destination, maika);
    const unsigned int rejectionResult = error ? 1 : rejected;
    ReleaseHandle(handle);
    return rejectionResult;
}

unsigned short GetSettlementEconomyScript(CVXSettlement* settlement, int playerIndex)
{
    int economyScript = 0;
    unsigned short handleStorage;
    const unsigned short handle = *AllocateAsyncHandle(&handleStorage, &economyScript);
    const ScriptResultReference resultReference = { handle, { 0, 0 } };
    const ScriptResultReference settlementReference = { settlement->Handle, { 0, 0 } };
    SelectAiScriptByDereferencedName(g_game->GetPlayerByIndex(playerIndex), g_getEconomyScriptName);
    const char* error = ExecuteNamedScript(g_scriptLibrary, g_aiScriptPathBuffer,
        resultReference, settlementReference, playerIndex + 1);
    if (error)
    {
        ReleaseHandle(handle);
        return 0;
    }
    const int selectedScript = economyScript;
    ReleaseHandle(handle);
    return selectedScript < 0 ? 0 : static_cast<unsigned short>(selectedScript);
}

int CalculateGAIKAPriority(int playerIndex, unsigned short argument)
{
    int priority = 0;
    unsigned short handleStorage;
    const unsigned short handle = *AllocateAsyncHandle(&handleStorage, &priority);
    const ScriptResultReference reference = { handle, { 0, 0 } };
    SelectAiScriptByDereferencedName(GetInlineScriptPlayer(playerIndex), g_calcGaikaPriorityScriptName);
    const char* error = ExecuteNamedScript(g_scriptLibrary, g_aiScriptPathBuffer, reference,
        playerIndex + 1, argument);
    const int calculatedPriority = error || priority < 0 ? 0 : priority;
    ReleaseHandle(handle);
    return calculatedPriority;
}

unsigned short FindEligibleRecruitmentCandidate(int playerIndex, unsigned short sourceFilter,
    unsigned short destinationFilter)
{
    for (const MaikaEntry& entry : g_globalAI->maikaHistory)
    {
        if (sourceFilter && sourceFilter != entry.source)
            continue;
        if (destinationFilter && destinationFilter != entry.destination)
            continue;
        if (IsMaikaAccepted(playerIndex, entry) && entry.maika)
            return entry.maika;
    }
    return 0;
}

const char* GetAIStateConstantName(unsigned int index)
{
    if (!g_aiStateConstantNameBase)
        return "?!?";
    return g_scriptCompilerDiagnostics->constantDefinitions[
        g_aiStateConstantNameBase + (index & kScriptIdentifierMask)].name;
}

const char* GetAIVariableName(unsigned int index)
{
    if (!g_aiVariableNameBase)
        return "?!?";
    return g_scriptCompilerDiagnostics->constantDefinitions[
        g_aiVariableNameBase + (index & kScriptIdentifierMask)].name;
}

void LoadAIConstantNames(const char* filename)
{
    IniFile configuration(kAISectionIndexSize, kAIEntryIndexSize, g_memoryPointerPool, 0);
    if (!configuration.LoadFromFile(filename))
        CollectAiConfigurationKeyNames();
}

void CollectAiConfigurationKeyNames()
{
    IniFile configuration;
    CollectSectionKeys(configuration, "SquadStates", g_aiStateAndScriptConstantNames);
    CollectSectionKeys(configuration, "GAIKAStrat", g_aiStateAndScriptConstantNames);
    CollectSectionKeys(configuration, "EconomyScripts", g_aiStateAndScriptConstantNames);
    CollectSectionKeys(configuration, "Vars.All", g_aiVariableNames);
    CollectSectionKeys(configuration, "Vars.Easy", g_aiVariableNames);
    CollectSectionKeys(configuration, "Vars.Normal", g_aiVariableNames);
    CollectSectionKeys(configuration, "Vars.Hard", g_aiVariableNames);
}

void RegisterAIProfile(const char* name)
{
    if (name)
    {
        char uppercaseName[128];
        strcpy(uppercaseName, name);
        for (int index = 0; index < static_cast<int>(strlen(name)); ++index)
        {
            char letter = uppercaseName[index];
            if (letter >= 'a' && letter <= 'z')
                letter -= kLowercaseToUppercase;
            uppercaseName[index] = letter;
        }
        AIProfileNames().push_back(stl::string(uppercaseName));
    }

    char path[256];
    strcpy(path, "data/ai/");
    if (name)
    {
        strcat(path, name);
        strcat(path, kDirectorySlashSuffix);
    }
    strcat(path, "ai.ini");
    LoadAIConstantNames(path);
}

void InitializePlayerAIVariables(int playerIndex)
{
    if (!g_aiVariableCount)
        return;
    CVXAI* ai = FindPlayerAI(playerIndex);
    if (!ai)
        return;

    IniFile defaults(IniSectionBuckets, IniEntryBuckets, g_memoryPointerPool, 0);
    defaults.LoadFromFile("data/ai/ai.ini");
    const char* difficultyName = GetDifficultyName(ai->difficulty);
    if (!difficultyName)
        return;
    char difficultySection[32] = "Vars.";
    strcat(difficultySection, difficultyName);

    IniFile profile(IniSectionBuckets, IniEntryBuckets, g_memoryPointerPool, 0);
    const char* profileName = ai->name.c_str();
    if (*profileName)
    {
        char path[256] = "data/ai/";
        strcat(path, profileName);
        strcat(path, "/ai.ini");
        profile.LoadFromFile(path);
    }

    IniConfiguration* profileValues = profile.GetConfiguration();
    IniConfiguration* defaultValues = defaults.GetConfiguration();
    for (unsigned short index = 0; index < g_aiVariableCount; ++index)
    {
        const char* name = GetVariableConstantName(index);
        int value = 0;
        // Each read reports an error when the entry is missing, so the next source is tried.
        if (profileValues->ReadInteger(difficultySection, name, &value)
            && profileValues->ReadInteger("Vars.All", name, &value)
            && defaultValues->ReadInteger(difficultySection, name, &value))
        {
            defaultValues->ReadInteger("Vars.All", name, &value);
        }
        ai->variables[index] = value;
    }
}

CVXShip* FindAvailableAITransportShip(int groupId, const char* destination, int x, int y, int ownerId)
{
    ScriptObjectList* ships = g_globalAI->FindRegionUnitQueue(groupId);
    if (!ships)
    {
        return nullptr;
    }

    CVXShip* lastShip = nullptr;
    for (auto position = ships->objectIds.begin(); position != ships->objectIds.end();)
    {
        CVXShip* ship = static_cast<CVXShip*>(ResolveHandle(*position));
        lastShip = ship;
        if (IsNullOrDead(ship))
        {
            position = ships->objectIds.erase(position);
            lastShip = nullptr;
            continue;
        }
        if (ship->player->playerIndex != ownerId)
        {
            ++position;
            lastShip = nullptr;
            continue;
        }
        CVXCmd* command = ship->GetCommand(0);
        if (!command)
        {
            ++position;
            continue;
        }
        if (command->method == "advance")
        {
            ArmySquad* squad = GetUnitSquad(ship);
            if (!squad)
            {
                return ship;
            }
            unsigned short regionId = squad->GetAssignmentType();
            if (!regionId)
            {
                regionId = squad->destinationGaika;
            }
            if (!g_globalAI)
            {
                return ship;
            }
            GaikaRegion* region = g_globalAI->GetGaika(regionId);
            if (!region)
            {
                return ship;
            }
            unsigned int opposition = 0;
            unsigned short amounts[2];
            region->AccumulateMatchingRegionSquadAmounts(
                amounts, &opposition, kAllSquadFlags, ship->player->playerIndex, kTransportOppositionKinds, 0);
            if (!opposition)
            {
                return ship;
            }
        }
        if (command->method == "idle")
        {
            return ship;
        }
        if (command->method == "boardunit" && *ship->GetAiTransportSignal() == destination)
        {
            TransportSearchState searchPosition = ship->GetTransportSearchPosition();
            if (searchPosition.firstValue == x && searchPosition.secondValue == y)
            {
                return ship;
            }
        }
        ++position;
        lastShip = nullptr;
    }
    return lastShip;
}

int FindAiTransportRoute(unsigned int source, unsigned int destination, unsigned int category,
    char* filter, int firstFilterOption, int secondFilterOption, stl::deque<unsigned short>* path)
{
    return FindFilteredGraphPath(source, destination, category, filter, firstFilterOption, secondFilterOption, path);
}

int CalculateUnitStrength(CVXUnit* unit)
{
    return EvaluateUnitStrength(unit);
}

int CalculateUnitStrengthById(unsigned short objectId)
{
    CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(objectId));
    return unit ? EvaluateUnitStrength(unit) : 0;
}

void InitializeAI(TVXBasicGameSettings* mapSettings)
{
    if (g_editorMode || !g_aiEnabled)
    {
        g_aiUnitTrackingEnabled = 0;
        return;
    }

    g_aiUnitTrackingEnabled = 1;
    LoadCounterUnits();
    g_globalAI = new CVXGlobalAI;
    g_globalAI->BuildRegions();

    for (int playerIndex = 0; playerIndex < kAIPlayerCount; ++playerIndex)
    {
        const PlayerData& settings = mapSettings->players[playerIndex];
        if (settings.control == kAIPlayerEnabled && !settings.ai.empty())
        {
            PlayerState& player = g_game->players[playerIndex];
            CVXAI* playerAI = new CVXAI(g_game->threadManagers[0], playerIndex,
                static_cast<unsigned short>(g_globalAI->GetRegionCount()));
            player.ai = playerAI;
            playerAI->InitializeScripts();
        }
    }

    if (g_pendingAIUnits)
    {
        for (auto handleIterator = g_pendingAIUnits->objectIds.begin();
             handleIterator != g_pendingAIUnits->objectIds.end(); ++handleIterator)
        {
            CVXUnit* unit = static_cast<CVXUnit*>(ResolveHandle(*handleIterator));
            if (unit)
            {
                RegisterUnitWithAI(unit);
            }
        }
        delete g_pendingAIUnits;
        g_pendingAIUnits = nullptr;
    }

    CVXGlobalAI* globalAI = g_globalAI;
    for (unsigned short index = kFirstVisibilityRegion; index < globalAI->GetRegionCount(); ++index)
    {
        globalAI->GetRegion(index).UpdatePlayerVisibility();
    }
}

void PersistAI(CVXPersistStream* persist)
{
    FormatSharedString("VXAIPersist()\n");
    persist->SerializeUnsignedInt(&g_aiUnitTrackingEnabled, "AIInitted");
    persist->SerializeUnsignedInt(&g_aiEnabled, "AIEnabled");
    if (persist->loading == kLoading)
    {
        const unsigned int savedTrackingEnabled = g_aiUnitTrackingEnabled;
        DestroyAIState();
        g_aiUnitTrackingEnabled = savedTrackingEnabled;
        if (!g_aiEnabled)
        {
            return;
        }
        LoadCounterUnits();
        g_globalAI = new CVXGlobalAI;
    }
    g_globalAI->Persist(persist);
    for (int playerIndex = 0; playerIndex < kAIPlayerCount; ++playerIndex)
    {
        PlayerState& player = g_game->players[playerIndex];
        player.ai = static_cast<CVXAI*>(persist->SerializeObject(player.ai, "AI", 0));
    }
}

void ReleaseAI()
{
    DestroyAIState();
}

void InitializeAIProfiles()
{
    if (!g_aiEnabled)
    {
        return;
    }

    CVXGlobalAI::CompileProfileDirectory(nullptr);
    for (unsigned int index = 0; index < g_aiProfileNamesEnd - g_aiProfileNamesBegin; ++index)
    {
        CVXGlobalAI::CompileProfileDirectory(g_aiProfileNamesBegin[index].c_str());
    }
    RegisterAIExecutionScripts();
}
