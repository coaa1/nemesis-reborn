#include "game/GameSettings.h"

#include "app/GameSession.h"
#include "base/HandlePool.h"
#include "base/Logger.h"
#include "base/Memory.h"
#include "base/Object.h"
#include "base/Strings.h"
#include "base/TextParsing.h"
#include "editor/PlayerDiplomacy.h"
#include "engine/ScriptRegistry.h"
#include "game/AI.h"
#include "game/Game.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "graphics/Palette.h"
#include "resource/File.h"
#include "resource/HPFileSystem.h"
#include "resource/IndexedHandlePool.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/TranslationTable.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "ui/MultiplayerLobby.h"
#include "ui/SelectionController.h"
#include "world/MapFileCodec.h"
#include "world/MapMetadata.h"
#include "world/RandomMapGenerator.h"
#include "world/RandomMapSettings.h"
#include "world/RandomMapTemplate.h"
#include "world/TerrainDefinition.h"

#include "stl/algorithm.h"
#include "stl/string.h"

namespace
{
const unsigned int kPlayerSlotCount = 16;

void CopyCommonRandomMapOptions(RandomMapSettings& destination, const RandomMapSettings& source)
{
    destination.randomMapXml = source.randomMapXml;
    destination.mapSize = source.mapSize;
    for (unsigned int index = 0; index < 8; ++index)
        destination.teams[index] = source.teams[index];
    for (unsigned int index = 0; index < 8; ++index)
        destination.races[index] = source.races[index];
    destination.noDecorations = source.noDecorations;
    destination.noItemHolders = source.noItemHolders;
    destination.noOutposts = source.noOutposts;
    destination.noRuins = source.noRuins;
    destination.noShipyards = source.noShipyards;
    destination.noStonehenge = source.noStonehenge;
    destination.noStrongholds = source.noStrongholds;
    destination.noTeleports = source.noTeleports;
    destination.noTeutonTents = source.noTeutonTents;
    destination.noTrees = source.noTrees;
    destination.noVillages = source.noVillages;
    destination.noWildlife = source.noWildlife;
}

const int kMultiplayerOptionCount = 8;
const unsigned int kUnsignedPlayerCount = 16;
const unsigned int kRandomMapPlayerCount = 8;

void CopyRandomMapOptions(RandomMapSettings& destination, const RandomMapSettings& source)
{
    destination.CVXPersistent::operator=(source);
    destination.randomMapXml = source.randomMapXml;
    destination.mapSize = source.mapSize;
    stl::copy(source.teams, source.teams + kRandomMapPlayerCount, destination.teams);
    stl::copy(source.races, source.races + kRandomMapPlayerCount, destination.races);
    destination.noDecorations = source.noDecorations;
    destination.noItemHolders = source.noItemHolders;
    destination.noOutposts = source.noOutposts;
    destination.noRuins = source.noRuins;
    destination.noShipyards = source.noShipyards;
    destination.noStonehenge = source.noStonehenge;
    destination.noStrongholds = source.noStrongholds;
    destination.noTeleports = source.noTeleports;
    destination.noTeutonTents = source.noTeutonTents;
    destination.noTrees = source.noTrees;
    destination.noVillages = source.noVillages;
    destination.noWildlife = source.noWildlife;
}

enum
{
    DefaultSeason = 1,
    NoStartPlayer = -1
};

bool IsAttribute(const XmlElement& element, unsigned int index, const char* name)
{
    return index < element.attributeCount && stricmp(element.attributes[index].name, name) == 0;
}

int ParseInteger(const stl::string& text)
{
    return ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(text.c_str()));
}

const int kCreateForWriting = 15;
const unsigned int kXmlLineBufferSize = 2048;

// An element being written; it keeps a copy of its tag name for as long as it is open.
struct ScenarioXmlElement
{
    explicit ScenarioXmlElement(const char* tagName) : tagName(tagName), ownedTagName(tagName)
    {
    }

    const char* tagName;
    stl::string ownedTagName;
};

// Writes indented XML into one line buffer; the first error is kept and turns every later call into a no-op.
class ScenarioXmlWriter
{
public:
    explicit ScenarioXmlWriter(CFile* output) : output(output), error(nullptr)
    {
    }

    const char* Error() const
    {
        return error;
    }

    void Indent(unsigned int depth)
    {
        if (!error)
        {
            memset(buffer, '\t', depth);
            Write(depth);
        }
    }

    void WriteTag(const char* format, const ScenarioXmlElement& element)
    {
        if (!error)
        {
            Write(sprintf(buffer, format, element.tagName));
        }
    }

    void WriteAttribute(const char* attributeName, const stl::string& value)
    {
        if (BeginAttributeLine())
        {
            sprintf(buffer, "%s", value.c_str());
            WriteEscapedAttribute(attributeName);
        }
    }

    void WriteAttribute(const char* attributeName, int value)
    {
        if (BeginAttributeLine())
        {
            sprintf(buffer, "%d", value);
            WriteEscapedAttribute(attributeName);
        }
    }

private:
    void Write(unsigned int length)
    {
        error = output->Write(buffer, length, nullptr);
    }

    // Every attribute starts on its own line, three levels deep.
    bool BeginAttributeLine()
    {
        if (!error)
        {
            sprintf(buffer, "\r\n");
            Write(strlen(buffer));
        }
        Indent(3);
        return !error;
    }

    // The unescaped value is expected in the buffer.
    void WriteEscapedAttribute(const char* attributeName)
    {
        sprintf(buffer, "%s=\"%s\"", attributeName, EscapeXmlText(buffer).c_str());
        Write(strlen(buffer));
    }

    CFile* output;
    const char* error;
    char buffer[kXmlLineBufferSize];
};

void WriteScenarioProperties(ScenarioXmlWriter& writer, const ScenarioSettings& settings,
                                    const stl::string& seasonName)
{
    const ScenarioXmlElement properties("properties");
    writer.Indent(2);
    writer.WriteTag("<%s", properties);
    writer.WriteAttribute("adventure", static_cast<int>(settings.adventure));
    writer.WriteAttribute("name", settings.name);
    writer.WriteAttribute("author", settings.author);
    writer.WriteAttribute("description", settings.description);
    writer.WriteAttribute("last_edited_map", settings.lastEditedMap);
    writer.WriteAttribute("start_map", settings.startMap);
    writer.WriteAttribute("victory_condition", settings.victoryCondition);
    writer.WriteAttribute("victory_threshold", settings.victoryThreshold);
    writer.WriteAttribute("single_only", static_cast<int>(settings.singleOnly));
    writer.WriteAttribute("start_player", settings.startPlayer);
    writer.WriteAttribute("season", seasonName);
    writer.WriteAttribute("user_interface", settings.userInterface);
    writer.WriteTag("/>\r\n", properties);
}

enum PlayerRace
{
    RaceGaul,
    RaceRoman,
    RaceCarthage,
    RaceIberian,
    RaceRandom,
    RaceMutable
};

enum PlayerControl
{
    ControlHuman,
    ControlComputer,
    ControlBoth,
    ControlRescue,
    ControlDisabled
};

const unsigned int DefaultDifficulty = 3;
const int PlayerRelationCount = 16;

unsigned int ToRgb555(const IniColor& color)
{
    return ((color.red >> 3) << 10) | ((color.green >> 3) << 5) | (color.blue >> 3);
}

const char* GetRaceText(unsigned int race)
{
    switch (race)
    {
    case RaceGaul:
        return g_raceTextGaul;
    case RaceRoman:
        return g_raceTextRoman;
    case RaceCarthage:
        return g_raceTextCarthage;
    case RaceIberian:
        return g_raceTextIberian;
    case RaceRandom:
        return g_raceTextRandom;
    case RaceMutable:
        return g_raceTextMutable;
    default:
        return NULL;
    }
}

const char* GetControlText(unsigned int control)
{
    switch (control)
    {
    case ControlHuman:
        return g_controlTextHuman;
    case ControlComputer:
        return g_controlTextComputer;
    case ControlBoth:
        return g_controlTextBoth;
    case ControlRescue:
        return g_controlTextRescue;
    case ControlDisabled:
        return g_controlTextDisabled;
    default:
        return NULL;
    }
}

__forceinline const char* WriteText(CFile* stream, const char* text)
{
    return stream->Write(text, strlen(text), NULL);
}

__forceinline const char* WriteIndent(CFile* stream, char* buffer, int depth)
{
    memset(buffer, '\t', depth);
    return stream->Write(buffer, depth, NULL);
}

// Puts the attribute on a line of its own.
template <class Value>
static __forceinline const char* WriteAttribute(CFile* stream, char* buffer, const char* attribute,
                                                const char* format, Value value)
{
    sprintf(buffer, "\r\n");
    if (const char* error = WriteText(stream, buffer))
        return error;
    if (const char* error = WriteIndent(stream, buffer, 2))
        return error;
    sprintf(buffer, format, value);
    sprintf(buffer, "%s=\"%s\"", attribute, EscapeXmlText(buffer).c_str());
    return WriteText(stream, buffer);
}

enum
{
    DefaultRace = 4,
    DefaultControl = 1,
    DefaultControlFlags = 3,
    SelfRelationFlags = 0x35
};

const int kOptionPlayerCount = 8;
const int kDefaultMapSize = 2;
const unsigned int kSelfRelationFlags = 0x35;

void AssignDefaultPlayerName(stl::string& name, int playerIndex)
{
    char defaultName[1024];
    TranslateFormat(g_gameLocalization, defaultName, "Player %d1", playerIndex + 1);
    name.assign(defaultName);
}

Logger* GetSynchronizerLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

#pragma pack(push, 1)
struct RetryTimerRecord
{
    unsigned short leadingTag;
    int (__cdecl *callback)(const void*);
    unsigned short secondTag;
    int secondArgument;
    int category;
    unsigned int timerEvent;
    unsigned int timerContext;
    unsigned int timestamp;
    unsigned int orderingKey;
    unsigned int secondaryOrderingKey;
};
#pragma pack(pop)

const int kSignedPlayerCount = 16;
const unsigned int kPlayerXmlReadBufferSize = 2048;
const unsigned int kRelationTextLength = 128;
const unsigned int kRelationDigits = 8;

enum
{
    GaulRace = 0,
    RomanRace = 1,
    CarthageRace = 2,
    IberianRace = 3,
    RandomRace = 4,
    MutableRace = 5
};

enum
{
    HumanControl = 0,
    ComputerControl = 1,
    BothControl = 2,
    RescueControl = 3,
    DisabledControl = 4
};

const unsigned int kRelationCount = 16;

enum
{
    kNegativeTwoSentinel = -2,
    kDeleteSettingsStorage = 1
};

enum
{
    SettingsXmlBufferCapacity = 2048,
    PlayerXmlOpenFlags = 0x41,
    SettingsPlayerCount = 16,
    SinglePlayerVariant = 0,
    MultiplayerVariant = 1,
    EditorVariant = 2
};

const int kInitialPlayerSlotCount = 16;
const unsigned int kDefaultWorldPopulation = 100;
const unsigned int kUseScenarioDefault = static_cast<unsigned int>(-1);
const int kUnspecifiedMapSize = -1;

enum
{
    ScenarioPlayerCount = 16,
    ScenarioPathCapacity = 256
};

enum SettingsVariant
{
    SinglePlayerSettings,
    MultiplayerSettings,
    EditorSettings
};

const unsigned int kSettingsPlayerSlots = 16;

Logger* GetSettingsLogger()
{
    if (g_logger)
    {
        return g_logger;
    }
    g_logger = new Logger;
    return g_logger;
}

const unsigned int kSettingsXmlBufferCapacity = 2048;

void MergeArchivedPlayer(PlayerData& player, const PlayerData& archived)
{
    const unsigned int control = player.control;
    stl::string ai = player.ai;
    const unsigned int color = player.color;
    const unsigned int controlFlags = player.controlFlags;
    player = archived;
    player.control = control;
    player.ai = ai;
    player.controlFlags = controlFlags;
    player.color = color;
}

enum AIPlayerNation
{
    GaelicNation,
    RomanNation,
    CarthaginianNation,
    IberianNation
};

enum
{
    kEditorPlayerCount = 16
};

void CopyTrailingCommonOptions(TVXBasicGameSettings& destination, const TVXBasicGameSettings& source)
{
    destination.worldPopulation = source.worldPopulation;
    destination.startingGold = source.startingGold;
    destination.gameSpeed = source.gameSpeed;
    destination.fogOfWar = source.fogOfWar;
    destination.exploration = source.exploration;
    destination.season = source.season;
    destination.difficulty = source.difficulty;
    destination.configurationValue = source.configurationValue;
    destination.sizeX = source.sizeX;
    destination.sizeY = source.sizeY;
}

enum
{
    kSessionPlayerCount = 16,
    kPlayerFileWriteMode = 14,
    kSinglePlayerGame = 0,
    kMultiplayerGame = 1,
    kEditorGame = 2
};

void CopySessionValues(TVXGameSettings& destination, const TVXGameSettings& source)
{
    destination.colorize = source.colorize;
    destination.syncSeed = source.syncSeed;
    destination.normalSeed = source.normalSeed;
    destination.playDemo = source.playDemo;
}

enum
{
    kReleaseSettingsAllocation = 1,
    kMultiplayerPlayerCount = 16
};

enum
{
    kGameTypeSingle = 0,
    kGameTypeMultiplayer = 1,
    kGameTypeEditor = 2,
    kGameTypeUnknown = 3,
    kMaximumPlayerId = 16,
    kColorChannelLimit = 256,
    kDefaultPlayerDifficulty = 2
};

void LogSettingsError(const char* message)
{
    if (!GetSynchronizerLogger()->reportInvalidThread)
    {
        return;
    }
    LogFormatted(GetSynchronizerLogger(), "\r\n ");
    LogFormattedWithContinuationPrefix(GetSynchronizerLogger(), message);
}

bool IsText(const stl::string& text, const char* expected)
{
    return CompareStringsIgnoreAsciiCase(reinterpret_cast<const unsigned char*>(text.c_str()),
        reinterpret_cast<const unsigned char*>(expected)) == 0;
}

// Consumes "a.b.c.d" from its end; the last number read is or-ed into the highest byte.
unsigned int ParseAddress(stl::string& address)
{
    stl::string part;
    unsigned int value = 0;
    for (int shift = 0; shift < 32; shift += 8)
    {
        unsigned int dot = address.rfind('.');
        if (dot < address.size())
        {
            part.assign(address, dot + 1);
            address.erase(dot);
            value |= atoi(part.c_str()) << shift;
        }
    }
    return value | atoi(address.c_str()) << 24;
}

// Walks the attributes of an element. An attribute is taken only if it has the expected name, so one pass over
// the expected names handles any run of attributes written in the usual order.
class XmlAttributeCursor
{
public:
    explicit XmlAttributeCursor(const XmlElement& element) : element(element), position(0), tookAny(false)
    {
    }

    bool AtEnd() const
    {
        return position >= element.attributeCount;
    }

    bool Take(const char* name)
    {
        if (AtEnd() || _stricmp(element.attributes[position].name, name) != 0)
        {
            return false;
        }
        ++position;
        tookAny = true;
        return true;
    }

    const char* TakenValue() const
    {
        return element.attributes[position - 1].value;
    }

    // Ends a pass: an attribute with none of the expected names is stepped over.
    void FinishPass()
    {
        if (!tookAny)
        {
            ++position;
        }
        tookAny = false;
    }

private:
    const XmlElement& element;
    unsigned int position;
    bool tookAny;
};

void ReportSettingsError(const char* message)
{
    if (GetSettingsLogger()->reportInvalidThread)
    {
        LogFormatted(GetSettingsLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetSettingsLogger(), message);
    }
}

const unsigned int kRandomSeedMultiplier = 0x87654321u;
const int kAutomaticSetting = -1;
const unsigned char kComputerPlayerControl = 2;

unsigned int ComputeSettingsChecksum(const GameSettings& settings)
{
    unsigned int weightedSum = settings.sharedControl + settings.sharedSupport * 2u;
    weightedSum = settings.randomMap + weightedSum * 2u;
    weightedSum = settings.noFog + weightedSum * 2u;
    weightedSum = settings.noExploration + weightedSum * 2u;
    weightedSum = settings.playerCount + weightedSum * 2u;
    weightedSum += settings.speed;
    weightedSum += settings.worldPopulation;
    weightedSum += settings.startingGold;
    weightedSum += settings.mapSize;
    weightedSum += settings.randomSeed;
    weightedSum += settings.disabledFeatures;
    weightedSum += settings.noBonus;
    return (weightedSum << 16) + g_buildNumber;
}

enum AINation
{
    CarthageNation = 2
};

const unsigned int kTrackedAINameCount = 256;

stl::string Concatenate(const stl::string& head, const char* tail, unsigned int tailLength)
{
    stl::string joined(head.size() + tailLength, ' ');
    stl::copy(tail, tail + tailLength, stl::copy(head.begin(), head.end(), joined.begin()));
    return stl::string(joined);
}

// Formats "<name> (<label>)".
__forceinline stl::string LabelAIName(const stl::string& name, const stl::string& label)
{
    const stl::string openedName = Concatenate(name, " (", strlen(" ("));
    const stl::string labelledName = Concatenate(openedName, label.data(), label.size());
    return Concatenate(labelledName, kClosingParenthesisToken, strlen(kClosingParenthesisToken));
}

// Picks a random name, preferring one that no other AI player carries yet.
unsigned int ReserveAINameIndex(unsigned int* usedNames, unsigned int lastIndex)
{
    unsigned int nameIndex;
    unsigned int attempts = 0;
    for (; attempts < kTrackedAINameCount; ++attempts)
    {
        nameIndex = g_game->randomGenerators[0].NextInt(0, lastIndex);
        if (nameIndex < kTrackedAINameCount && !usedNames[nameIndex])
        {
            break;
        }
    }
    if (attempts == kTrackedAINameCount)
    {
        nameIndex = g_game->randomGenerators[0].NextInt(0, lastIndex);
    }
    if (nameIndex < kTrackedAINameCount)
    {
        usedNames[nameIndex] = 1;
    }
    return nameIndex;
}

// The settings are persistent objects, but their class does not declare that base yet.
CVXPersistent* AsPersistent(TVXBasicGameSettings* settings)
{
    return reinterpret_cast<CVXPersistent*>(settings);
}
}

PlayerData& PlayerData::operator=(const PlayerData& source)
{
    if (this == &source)
        return *this;

    race = source.race;
    control = source.control;
    enemyFlags = source.enemyFlags;
    ai = source.ai;
    controlFlags = source.controlFlags;
    configurationValue = source.configurationValue;
    configurationLimit = source.configurationLimit;
    configurationMode = source.configurationMode;
    name = source.name;
    color = source.color;
    configurationFlags = source.configurationFlags;
    stl::copy(source.relations, source.relations + kPlayerSlotCount, relations);
    playerIndex = source.playerIndex;
    return *this;
}

ScenarioSettings& ScenarioSettings::operator=(const ScenarioSettings& source)
{
    if (this == &source)
        return *this;

    adventure = source.adventure;
    name = source.name;
    author = source.author;
    description = source.description;
    lastEditedMap = source.lastEditedMap;
    startMap = source.startMap;
    victoryCondition = source.victoryCondition;
    victoryThreshold = source.victoryThreshold;
    singleOnly = source.singleOnly;
    userInterface = source.userInterface;
    startPlayer = source.startPlayer;
    season = source.season;
    return *this;
}

TVXBasicGameSettings* TVXBasicGameSettings::CopyCommonFrom(const TVXBasicGameSettings* source)
{
    text = source->text;
    animateDecors = source->animateDecors;
    random = source->random;
    CopyCommonRandomMapOptions(randomMap, source->randomMap);
    for (unsigned int index = 0; index < 16; ++index)
        players[index] = source->players[index];
    scenario = source->scenario;
    worldPopulation = source->worldPopulation;
    startingGold = source->startingGold;
    gameSpeed = source->gameSpeed;
    fogOfWar = source->fogOfWar;
    exploration = source->exploration;
    season = source->season;
    difficulty = source->difficulty;
    configurationValue = source->configurationValue;
    sizeX = source->sizeX;
    sizeY = source->sizeY;
    return this;
}

void* TVXGameMultiSettings::Clone()
{
    TVXGameMultiSettings* copy = new TVXGameMultiSettings();
    copy->TVXGameSettings::CopyOptionsFrom(this);
    stl::copy(multiplayerOptions, multiplayerOptions + kMultiplayerOptionCount, copy->multiplayerOptions);
    return copy;
}

TVXGameSettings* TVXGameSettings::CopyOptionsFrom(const TVXGameSettings* source)
{
    text = source->text;
    animateDecors = source->animateDecors;
    random = source->random;
    CopyRandomMapOptions(randomMap, source->randomMap);
    for (unsigned int playerIndex = 0; playerIndex < kUnsignedPlayerCount; ++playerIndex)
    {
        players[playerIndex] = source->players[playerIndex];
    }
    scenario = source->scenario;
    worldPopulation = source->worldPopulation;
    startingGold = source->startingGold;
    gameSpeed = source->gameSpeed;
    fogOfWar = source->fogOfWar;
    exploration = source->exploration;
    season = source->season;
    difficulty = source->difficulty;
    configurationValue = source->configurationValue;
    sizeX = source->sizeX;
    sizeY = source->sizeY;
    colorize = source->colorize;
    syncSeed = source->syncSeed;
    normalSeed = source->normalSeed;
    playDemo = source->playDemo;
    return this;
}

ScenarioSettings::ScenarioSettings()
    : adventure(false), singleOnly(false), userInterface(0), startPlayer(NoStartPlayer), season(0)
{
}

const char* ScenarioSettings::ParseTag(unsigned int unused, void* node)
{
    const XmlElement& element = *static_cast<const XmlElement*>(node);
    if (stricmp(element.name, "game") == 0 || stricmp(element.name, "properties") != 0)
    {
        return nullptr;
    }

    stl::string seasonName = GetSeasonName(DefaultSeason);
    unsigned int index = 0;
    while (index < element.attributeCount)
    {
        const unsigned int firstUnread = index;
        if (IsAttribute(element, index, "adventure"))
        {
            adventure = ParseInteger(UnescapeXmlText(element.attributes[index++].value)) != 0;
        }
        if (IsAttribute(element, index, "name"))
        {
            name = UnescapeXmlText(element.attributes[index++].value).c_str();
        }
        if (IsAttribute(element, index, "author"))
        {
            author = UnescapeXmlText(element.attributes[index++].value).c_str();
        }
        if (IsAttribute(element, index, "description"))
        {
            description = UnescapeXmlText(element.attributes[index++].value).c_str();
        }
        if (IsAttribute(element, index, "last_edited_map"))
        {
            lastEditedMap = UnescapeXmlText(element.attributes[index++].value).c_str();
        }
        if (IsAttribute(element, index, "start_map"))
        {
            startMap = UnescapeXmlText(element.attributes[index++].value).c_str();
        }
        if (IsAttribute(element, index, "victory_condition"))
        {
            victoryCondition = UnescapeXmlText(element.attributes[index++].value).c_str();
        }
        if (IsAttribute(element, index, "victory_threshold"))
        {
            victoryThreshold = UnescapeXmlText(element.attributes[index++].value).c_str();
        }
        if (IsAttribute(element, index, "single_only"))
        {
            singleOnly = ParseInteger(UnescapeXmlText(element.attributes[index++].value)) != 0;
        }
        if (IsAttribute(element, index, "start_player"))
        {
            startPlayer = ParseInteger(UnescapeXmlText(element.attributes[index++].value));
        }
        if (IsAttribute(element, index, "season"))
        {
            seasonName = UnescapeXmlText(element.attributes[index++].value).c_str();
        }
        if (IsAttribute(element, index, "user_interface"))
        {
            userInterface = ParseInteger(UnescapeXmlText(element.attributes[index++].value));
        }
        if (index == firstUnread)
        {
            ++index;
        }
    }

    season = ParseSeason(seasonName.c_str());
    return nullptr;
}

// Compiler gap: not proven equal to the original (different: 74 of 276 trials agree. First difference: call #2: original calls 000000fb, rebuilt calls 00000000). The game runs the original machine code for this function.
const char* ScenarioSettings::SaveXml(const char* filename)
{
    const char* openError = nullptr;
    const FileHandle file(g_openFile(filename, kCreateForWriting, &openError));
    if (openError)
    {
        return openError;
    }

    const ScenarioXmlElement game("game");
    ScenarioXmlWriter writer(file.stream);
    writer.Indent(1);
    writer.WriteTag("<%s>\r\n", game);
    if (writer.Error())
    {
        return writer.Error();
    }

    const stl::string seasonName(GetSeasonName(season));
    WriteScenarioProperties(writer, *this, seasonName);
    writer.Indent(1);
    writer.WriteTag("</%s>\r\n", game);
    return writer.Error();
}

// Compiler gap: not proven equal to the original (different: 88 of 116 trials agree. First difference: call #8 to 005fd5b0: stack argument 1 is 0x29 in the original, 0x2f737470 in the rebuilt). The game runs the original machine code for this function.
void ScenarioSettings::Persist(CVXPersistStream* archive)
{
    XmlTagScope section(archive, "gamedata");
    archive->SerializeUnsignedInt(&adventure, "adventure");
    archive->SerializeString(&name, "gamename");
    archive->SerializeString(&author, "gameauthor");
    archive->SerializeString(&description, "gamedescr");
    archive->SerializeString(&lastEditedMap, "lastedited");
    archive->SerializeString(&startMap, "startmap");
    archive->SerializeString(&victoryCondition, "victorycond");
    if (archive->loading == 1 && !victoryCondition.empty())
    {
        const stl::string scriptPath = "data/GameScripts/" + victoryCondition + g_aiScriptFileSuffix;
        if (!g_scriptLibrary->FindScript(scriptPath.c_str()))
        {
            g_scriptLibrary->CompileScriptFile(scriptPath.c_str(), scriptPath.c_str(), "void, int player, str param", 0);
        }
    }
    archive->SerializeString(&victoryThreshold, "victorythresh");
    archive->SerializeUnsignedInt(&singleOnly, "singleonly");
    archive->SerializeLong(&userInterface, "ui");
    archive->SerializeLong(&startPlayer, "startplayer");
    archive->SerializeUnsignedInt(&season, "season");
}

PlayerData::PlayerData()
    : race(RaceRandom), control(ControlComputer), enemyFlags(0), configurationValue(0), configurationLimit(0),
      color(0), configurationFlags(0)
{
    FillMemory(relations, 0, sizeof(relations));
    playerIndex = -1;
    configurationMode = -1;
    controlFlags = DefaultDifficulty;
}

void PlayerData::ResetForPlayer(int playerSlot)
{
    race = DefaultRace;
    control = DefaultControl;
    configurationValue = 0;
    configurationLimit = 0;
    color = 0;
    configurationFlags = 0;
    FillMemory(relations, 0, sizeof(relations));
    playerIndex = playerSlot;
    controlFlags = DefaultControlFlags;
    relations[playerSlot] = SelfRelationFlags;
    color = ToRgb555(g_playerColors[playerSlot]);
    char buffer[1024];
    TranslateFormat(g_gameLocalization, buffer, "Player %d1", playerSlot + 1);
    name = buffer;
}

void PlayerData::InitializePlayerIdentity(int playerSlot)
{
    playerIndex = playerSlot;
    relations[playerSlot] = kSelfRelationFlags;
    color = ToRgb555(g_playerColors[playerSlot]);
    AssignDefaultPlayerName(name, playerSlot);
}

void PlayerData::ReadFromPlayer(const PlayerState* player)
{
    color = player->minimapColor;
    configurationFlags = player->allianceSetting;
    CopyMemory(relations, player->diplomacyFlags, sizeof(relations));
    playerIndex = player->playerIndex;
    name.assign(player->name.begin(), player->name.end());
    configurationValue = player->startPoint.x;
    configurationLimit = player->startPoint.y;
    control = player->control;
    race = player->race;
}

void PlayerData::ApplyToPlayer(PlayerState* player)
{
    player->minimapColor = color;
    player->allianceSetting = configurationFlags;
    for (int index = 0; index < kSignedPlayerCount; ++index)
    {
        player->SetDiplomacy(&g_game->players[index], relations[index]);
    }
    player->playerIndex = playerIndex;
    player->name = name;
    player->startPoint.x = configurationValue;
    player->startPoint.y = configurationLimit;
    player->race = race;
    player->control = control;
    BuildRgb555SaturationValuePalette(color, player->colorPalette);
}

// Compiler gap: not proven equal to the original (different: 220 of 261 trials agree. First difference: call #19 to 0070aa80: stack argument 1 is 0x10008008 in the original, 0x1001000b in the rebuilt). The game runs the original machine code for this function.
const char* PlayerData::SaveXml(CFile* stream)
{
    stl::string raceText;
    stl::string controlText;
    stl::string relationDigits;

    if (const char* text = GetRaceText(race))
        raceText = text;
    if (const char* text = GetControlText(control))
        controlText = text;
    for (int player = 0; player < PlayerRelationCount; ++player)
    {
        char digits[256];
        sprintf(digits, "%08x", relations[player]);
        relationDigits += stl::string(digits);
    }

    const stl::string elementName(g_playerDataXmlTag);
    char buffer[65536];
    if (const char* error = WriteIndent(stream, buffer, 1))
        return error;
    if (const char* error = stream->Write(buffer, sprintf(buffer, "<%s", g_playerDataXmlTag), NULL))
        return error;
    if (const char* error = WriteAttribute(stream, buffer, "id", "%d", playerIndex))
        return error;
    if (const char* error = WriteAttribute(stream, buffer, "name", "%s", name.c_str()))
        return error;
    if (const char* error = WriteAttribute(stream, buffer, "race", "%s", raceText.c_str()))
        return error;
    if (const char* error = WriteAttribute(stream, buffer, "control", "%s", controlText.c_str()))
        return error;
    if (const char* error = WriteAttribute(stream, buffer, "AI", "%s", ai.c_str()))
        return error;
    if (const char* error = WriteAttribute(stream, buffer, "difficulty", "%d", controlFlags))
        return error;
    if (const char* error = WriteAttribute(stream, buffer, "startx", "%d", configurationValue))
        return error;
    if (const char* error = WriteAttribute(stream, buffer, "starty", "%d", configurationLimit))
        return error;
    if (const char* error = WriteAttribute(stream, buffer, "color", "%d", color))
        return error;
    if (const char* error = WriteAttribute(stream, buffer, "allied", "%d", configurationFlags))
        return error;
    if (const char* error = WriteAttribute(stream, buffer, "bonus", "%d", configurationMode))
        return error;
    if (const char* error = WriteAttribute(stream, buffer, "relations", "%s", relationDigits.c_str()))
        return error;
    return stream->Write(buffer, sprintf(buffer, "/>\r\n"), NULL);
}

const char* PlayerData::LoadXml(CFile* stream)
{
    XmlParseContext parser(this, g_memoryPointerPool, 0);
    const char* error = static_cast<const char*>(parser.ParseStream(stream, kPlayerXmlReadBufferSize));
    if (error && GetSynchronizerLogger()->reportInvalidThread)
    {
        LogFormatted(GetSynchronizerLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetSynchronizerLogger(), "Error Loading CVXPlayerData\n");
    }
    return error;
}

const char* PlayerData::ParseTag(unsigned int unused, void* node)
{
    const XmlElement& element = *static_cast<const XmlElement*>(node);
    stl::string raceName;
    stl::string controlName;
    stl::string relationText;
    stl::string relationDigits;
    int allied = 0;
    const char* error = nullptr;
    if (stricmp(element.name, "playerdata") == 0)
    {
        unsigned int index = 0;
        while (index < element.attributeCount)
        {
            bool consumed = false;
            if (stricmp(element.attributes[index].name, "id") == 0)
            {
                playerIndex = ParseDecimalTextInteger(
                    reinterpret_cast<const unsigned char*>(UnescapeXmlText(element.attributes[index].value).c_str()));
                if (++index >= element.attributeCount)
                {
                    break;
                }
                consumed = true;
            }
            if (stricmp(element.attributes[index].name, "name") == 0)
            {
                name = UnescapeXmlText(element.attributes[index].value).c_str();
                if (++index >= element.attributeCount)
                {
                    break;
                }
                consumed = true;
            }
            if (stricmp(element.attributes[index].name, "race") == 0)
            {
                raceName = UnescapeXmlText(element.attributes[index].value).c_str();
                if (++index >= element.attributeCount)
                {
                    break;
                }
                consumed = true;
            }
            if (stricmp(element.attributes[index].name, "control") == 0)
            {
                controlName = UnescapeXmlText(element.attributes[index].value).c_str();
                if (++index >= element.attributeCount)
                {
                    break;
                }
                consumed = true;
            }
            if (stricmp(element.attributes[index].name, "AI") == 0)
            {
                ai = UnescapeXmlText(element.attributes[index].value).c_str();
                if (++index >= element.attributeCount)
                {
                    break;
                }
                consumed = true;
            }
            if (stricmp(element.attributes[index].name, "difficulty") == 0)
            {
                controlFlags = ParseDecimalTextInteger(
                    reinterpret_cast<const unsigned char*>(UnescapeXmlText(element.attributes[index].value).c_str()));
                if (++index >= element.attributeCount)
                {
                    break;
                }
                consumed = true;
            }
            if (stricmp(element.attributes[index].name, "startx") == 0)
            {
                configurationValue = ParseDecimalTextInteger(
                    reinterpret_cast<const unsigned char*>(UnescapeXmlText(element.attributes[index].value).c_str()));
                if (++index >= element.attributeCount)
                {
                    break;
                }
                consumed = true;
            }
            if (stricmp(element.attributes[index].name, "starty") == 0)
            {
                configurationLimit = ParseDecimalTextInteger(
                    reinterpret_cast<const unsigned char*>(UnescapeXmlText(element.attributes[index].value).c_str()));
                if (++index >= element.attributeCount)
                {
                    break;
                }
                consumed = true;
            }
            if (stricmp(element.attributes[index].name, "color") == 0)
            {
                color = ParseDecimalTextInteger(
                    reinterpret_cast<const unsigned char*>(UnescapeXmlText(element.attributes[index].value).c_str()));
                if (++index >= element.attributeCount)
                {
                    break;
                }
                consumed = true;
            }
            if (stricmp(element.attributes[index].name, "allied") == 0)
            {
                allied = ParseDecimalTextInteger(
                    reinterpret_cast<const unsigned char*>(UnescapeXmlText(element.attributes[index].value).c_str()));
                if (++index >= element.attributeCount)
                {
                    break;
                }
                consumed = true;
            }
            if (stricmp(element.attributes[index].name, "bonus") == 0)
            {
                configurationMode = ParseDecimalTextInteger(
                    reinterpret_cast<const unsigned char*>(UnescapeXmlText(element.attributes[index].value).c_str()));
                if (++index >= element.attributeCount)
                {
                    break;
                }
                consumed = true;
            }
            if (stricmp(element.attributes[index].name, "relations") == 0)
            {
                relationText = UnescapeXmlText(element.attributes[index].value).c_str();
                if (++index >= element.attributeCount)
                {
                    break;
                }
                consumed = true;
            }
            if (!consumed)
            {
                ++index;
            }
        }

        bool validRace = true;
        if (raceName == "Gaul")
            race = GaulRace;
        else if (raceName == "Roman")
            race = RomanRace;
        else if (raceName == "Random")
            race = RandomRace;
        else if (raceName == "Mutable")
            race = MutableRace;
        else if (raceName == "Carthage")
            race = CarthageRace;
        else if (raceName == "Iberian")
            race = IberianRace;
        else if (raceName == "Select")
            race = RandomRace;
        else
            validRace = false;

        bool validControl = false;
        if (validRace)
        {
            validControl = true;
            if (controlName == "Human")
                control = HumanControl;
            else if (controlName == "Computer")
                control = ComputerControl;
            else if (controlName == "Both")
                control = BothControl;
            else if (controlName == "Rescue")
                control = RescueControl;
            else if (controlName == "Disabled")
                control = DisabledControl;
            else
                validControl = false;
        }

        if (validRace && validControl)
        {
            configurationFlags = allied;
            if (relationText.size() == kRelationTextLength)
            {
                for (unsigned int offset = 0; offset < kRelationTextLength; offset += kRelationDigits)
                {
                    unsigned int relation;
                    relationDigits = relationText.substr(offset, kRelationDigits);
                    sscanf(relationDigits.c_str(), "%08x", &relation);
                    relations[offset / kRelationDigits] = relation;
                }
            }
            else
            {
                error = g_invalidCompressionArgumentError;
            }
        }
        else
        {
            error = g_invalidCompressionArgumentError;
        }
    }
    return error;
}

void PlayerData::Persist(CVXPersistStream* archive)
{
    XmlTagScope scope(archive, "playerdata");
    archive->SerializeUnsignedInt(&race, "race");
    archive->SerializeUnsignedInt(&control, "control");
    archive->SerializeUnsignedInt(&enemyFlags, "real");
    archive->SerializeInt(&configurationMode, "bonusindex");
    archive->SerializeString(&ai, "aiscript");
    archive->SerializeLong(&controlFlags, "difficulty");
    archive->SerializeLong(&configurationValue, "startx");
    archive->SerializeLong(&configurationLimit, "starty");
    archive->SerializeString(&name, "name");
    archive->SerializeInt(&color, "color");
    archive->SerializeUnsignedInt(&configurationFlags, "allied");
    archive->SerializeUnsignedInt(&playerIndex, "id");
    for (unsigned int i = 0; i < kRelationCount; ++i)
    {
        archive->SerializeInt(&relations[i], "relation");
    }
}

int ReturnNegativeTwoSentinel()
{
    return kNegativeTwoSentinel;
}

int CompareIntegersDescending(const int* first, const int* second)
{
    return static_cast<int>(static_cast<unsigned int>(*second) - static_cast<unsigned int>(*first));
}

const char* GetSettingsReaderTypeToken()
{
    return kSettingsReaderTypeToken;
}

void* TVXBasicGameSettings::CastTo(const char* className)
{
    if (className == kSettingsReaderTypeToken)
    {
        return this;
    }
    return CVXPersistent::CastTo(className);
}

const char* GetCompactConfigurationTypeToken()
{
    return kCompactConfigurationTypeToken;
}

void* TVXEditSettings::CastTo(const char* className)
{
    if (className == kCompactConfigurationTypeToken)
    {
        return this;
    }
    if (className == kSettingsReaderTypeToken)
    {
        return this;
    }
    return CVXPersistent::CastTo(className);
}

const char* GetExtendedConfigurationTypeToken()
{
    return kExtendedConfigurationTypeToken;
}

void* TVXGameSettings::CastTo(const char* className)
{
    if (className == kExtendedConfigurationTypeToken)
    {
        return this;
    }
    if (className == kSettingsReaderTypeToken)
    {
        return this;
    }
    return CVXPersistent::CastTo(className);
}

const char* GetAlternateExtendedConfigurationTypeToken()
{
    return kAlternateExtendedConfigurationTypeToken;
}

void* TVXGameAdvSettings::CastTo(const char* className)
{
    if (className == kAlternateExtendedConfigurationTypeToken)
    {
        return this;
    }
    if (className == kExtendedConfigurationTypeToken)
    {
        return this;
    }
    if (className == kSettingsReaderTypeToken)
    {
        return this;
    }
    return CVXPersistent::CastTo(className);
}

void* SessionGameConfiguration::CastTo(const char* className)
{
    if (className == kDerivedExtendedConfigurationTypeToken)
    {
        return this;
    }
    if (className == kExtendedConfigurationTypeToken)
    {
        return this;
    }
    if (className == kSettingsReaderTypeToken)
    {
        return this;
    }
    return CVXPersistent::CastTo(className);
}

void* TVXGameMultiSettings::CastTo(const char* className)
{
    if (className == kMultiplayerSettingsClassToken)
    {
        return this;
    }
    if (className == kDerivedExtendedConfigurationTypeToken)
    {
        return this;
    }
    if (className == kExtendedConfigurationTypeToken)
    {
        return this;
    }
    if (className == kSettingsReaderTypeToken)
    {
        return this;
    }
    return CVXPersistent::CastTo(className);
}

TVXBasicGameSettings::TVXBasicGameSettings()
    : animateDecors(true),
      random(false),
      worldPopulation(kDefaultWorldPopulation),
      startingGold(kUseScenarioDefault),
      gameSpeed(kUseScenarioDefault),
      fogOfWar(true),
      exploration(true),
      season(1),
      difficulty(1),
      configurationValue(0),
      sizeX(kUnspecifiedMapSize),
      sizeY(kUnspecifiedMapSize)
{
    for (int playerSlot = 0; playerSlot < kInitialPlayerSlotCount; ++playerSlot)
    {
        players[playerSlot].ResetForPlayer(playerSlot);
    }
}

const char* LoadArchivedScenarioMetadata(
    const char* archiveName, ScenarioSettings* scenario, PlayerData* players, void* mapLoader)
{
    TranslationTable* translations = new TranslationTable;
    CBFHP* archive;
    CHPFS* directory;
    const char* error = MountCurrentGameArchive(archiveName, &archive, &directory, nullptr, nullptr, nullptr);
    if (error)
    {
        return error;
    }

    stl::string adventurePath = "CurrentGame/";
    adventurePath += stl::string("local/") + *g_localizationMountState.GetSelectedLanguage();
    adventurePath += "/adventure.loc.xml";
    translations->LoadResultTranslations(adventurePath.c_str());

    error = MapLoadParameters::ParseXmlFile("CurrentGame/game.xml");
    if (error)
    {
        UnmountCurrentGameArchive(&archive, &directory, nullptr);
        return error;
    }

    char mapPath[ScenarioPathCapacity];
    sprintf(mapPath, "CurrentGame/Maps/%s/map.xml", scenario->startMap.c_str());
    if (mapLoader && (error = MapLoadParameters::ParseXmlFile(mapPath)) != nullptr)
    {
        if (g_game && !g_game->mapNames.empty())
        {
            sprintf(mapPath, "CurrentGame/Maps/%s/", "map.xml", g_game->mapNames.begin()->first.c_str());
            error = MapLoadParameters::ParseXmlFile(mapPath);
        }
    }
    else
    {
        for (int playerIndex = 0; playerIndex < ScenarioPlayerCount; ++playerIndex)
        {
            char playerPath[ScenarioPathCapacity];
            sprintf(playerPath, "CurrentGame/player%d.xml", playerIndex);
            const char* fileError;
            FileHandle file(g_openFile(playerPath, PlayerXmlOpenFlags, &fileError));
            if (fileError)
            {
                players[playerIndex].InitializePlayerIdentity(playerIndex);
            }
            else
            {
                fileError = players[playerIndex].LoadXml(file.stream);
                if (fileError)
                {
                    error = fileError;
                    break;
                }
            }
            if (playerIndex == ScenarioPlayerCount - 1)
            {
                error = nullptr;
            }
        }
    }

    const char* unmountError = reinterpret_cast<const char*>(UnmountCurrentGameArchive(&archive, &directory, nullptr));
    if (!error)
    {
        error = unmountError;
    }
    if (error)
    {
        return error;
    }

    stl::string localizedArchivePath = archiveName;
    if (!translations->loadFailed)
    {
        localizedArchivePath = stl::string("local/") + localizedArchivePath + kDirectorySlashSuffix
            + *g_localizationMountState.GetSelectedLanguage();
        localizedArchivePath += "/adventure.loc.xml";
        translations->LoadResultTranslations(localizedArchivePath.c_str());
    }
    if (translations->loadFailed)
    {
        stl::string* texts[] = { &scenario->description, &scenario->author, &scenario->name };
        for (stl::string* text : texts)
        {
            *text = translations->TranslateNoteText(*text, "");
        }
    }

    delete translations;
    return error;
}

const char* LoadGameSettings(const char* filename, TVXBasicGameSettings** result)
{
    GameConfigurationXmlReader* settings = new GameConfigurationXmlReader;
    if (!settings)
    {
        return g_outOfMemoryError;
    }
    XmlParseContext* reader = new XmlParseContext(settings, g_memoryPointerPool, 0);
    if (!reader)
    {
        delete settings;
        return g_variantSelectionError;
    }
    const char* error = static_cast<const char*>(reader->ParseFile(filename, kSettingsXmlBufferCapacity));
    *result = nullptr;

    switch (settings->variant)
    {
    case SinglePlayerSettings:
    {
        TVXGameSettings* loaded;
        if (settings->basic.scenario.adventure)
        {
            TVXGameAdvSettings* adventure = new TVXGameAdvSettings;
            adventure->CopySessionOptionsFrom(&settings->adventure);
            loaded = adventure;
        }
        else
        {
            SessionGameConfiguration* singlePlayer = new SessionGameConfiguration;
            singlePlayer->CopySessionOptionsFrom(&settings->singlePlayer);
            loaded = singlePlayer;
        }
        loaded->CopyOptionsFrom(&settings->common);
        loaded->CopyCommonFrom(&settings->basic);
        *result = loaded;
        break;
    }
    case MultiplayerSettings:
        if (!settings->basic.scenario.singleOnly)
        {
            TVXGameMultiSettings* loaded = new TVXGameMultiSettings;
            loaded->CopyOptionsFrom(&settings->multiplayer);
            loaded->TVXGameSettings::CopyOptionsFrom(&settings->common);
            loaded->CopyCommonFrom(&settings->basic);
            *result = loaded;
        }
        break;

    case EditorSettings:
    {
        TVXEditSettings* loaded = new TVXEditSettings;
        loaded->CopyOptionsFrom(&settings->editor);
        loaded->CopyCommonFrom(&settings->basic);
        *result = loaded;
        break;
    }
    default:
        if (GetLogger()->reportInvalidThread)
        {
            LogFormatted(GetLogger(), "\r\n ");
            LogFormattedWithContinuationPrefix(GetLogger(), "Invalid settings type");
        }
        break;
    }

    delete reader;
    delete settings;
    if (error || !*result)
    {
        return error;
    }

    PlayerData archivedPlayers[kSettingsPlayerSlots];
    ScenarioSettings archivedScenario;
    error = LoadArchivedScenarioMetadata((*result)->text.c_str(), &archivedScenario, archivedPlayers, nullptr);
    if (error)
    {
        return error;
    }

    (*result)->scenario = archivedScenario;
    for (unsigned int index = 0; index < kSettingsPlayerSlots; ++index)
    {
        MergeArchivedPlayer((*result)->players[index], archivedPlayers[index]);
    }
    return error;
}

TVXEditSettings::TVXEditSettings()
{
}

TVXEditSettings* TVXEditSettings::CopyOptionsFrom(const TVXEditSettings* source)
{
    text = source->text;
    animateDecors = source->animateDecors;
    random = source->random;
    CopyRandomMapOptions(randomMap, source->randomMap);
    for (int player = 0; player < kEditorPlayerCount; ++player)
        players[player] = source->players[player];
    scenario = source->scenario;
    CopyTrailingCommonOptions(*this, *source);
    return this;
}

TVXGameSettings* TVXGameSettings::CopySessionOptionsFrom(const TVXGameSettings* source)
{
    text = source->text;
    animateDecors = source->animateDecors;
    random = source->random;
    randomMap.CopyOptionsFrom(&source->randomMap);
    for (int index = 0; index < kSessionPlayerCount; ++index)
    {
        players[index] = source->players[index];
    }
    scenario = source->scenario;
    CopyTrailingCommonOptions(*this, *source);
    CopySessionValues(*this, *source);
    return this;
}

TVXGameAdvSettings::TVXGameAdvSettings()
    : TVXGameSettings(DEFAULT_SYNC_SEED, DEFAULT_NORMAL_SEED)
{
}

TVXGameMultiSettings::TVXGameMultiSettings()
    : TVXGameSettings(DEFAULT_SYNC_SEED, DEFAULT_NORMAL_SEED)
{
    FillMemory(multiplayerOptions, 0, sizeof(multiplayerOptions));
}

TVXGameMultiSettings* TVXGameMultiSettings::CopyOptionsFrom(const TVXGameMultiSettings* source)
{
    text = source->text;
    animateDecors = source->animateDecors;
    random = source->random;
    randomMap.CopyOptionsFrom(&source->randomMap);
    for (int player = 0; player < kMultiplayerPlayerCount; ++player)
        players[player] = source->players[player];
    scenario = source->scenario;
    worldPopulation = source->worldPopulation;
    startingGold = source->startingGold;
    gameSpeed = source->gameSpeed;
    fogOfWar = source->fogOfWar;
    exploration = source->exploration;
    season = source->season;
    difficulty = source->difficulty;
    configurationValue = source->configurationValue;
    sizeX = source->sizeX;
    sizeY = source->sizeY;
    colorize = source->colorize;
    syncSeed = source->syncSeed;
    normalSeed = source->normalSeed;
    playDemo = source->playDemo;
    stl::copy(source->multiplayerOptions, source->multiplayerOptions + kMultiplayerOptionCount, multiplayerOptions);
    return this;
}

const char* GameConfigurationXmlReader::ParseTag(unsigned int unused, void* node)
{
    const XmlElement& element = *static_cast<XmlElement*>(node);
    if (stricmp(element.name, "game") == 0)
    {
        stl::string type;
        type.clear();
        for (XmlAttributeCursor cursor(element); !cursor.AtEnd(); cursor.FinishPass())
        {
            if (cursor.Take("name"))
            {
                if (UnescapeXmlText(cursor.TakenValue()).c_str() == kEmptyTextLiteral)
                {
                    basic.random = 1;
                    basic.text = "randommap.bfhp";
                }
                else
                {
                    basic.random = 0;
                    basic.text = UnescapeXmlText(cursor.TakenValue()).c_str();
                }
            }
            if (cursor.Take("type"))
            {
                type = UnescapeXmlText(cursor.TakenValue()).c_str();
            }
        }

        variant = kGameTypeUnknown;
        if (!type.empty())
        {
            if (IsText(type, "single"))
                variant = kGameTypeSingle;
            else if (IsText(type, "adventure"))
                variant = kGameTypeSingle;
            else if (IsText(type, "multi"))
                variant = kGameTypeMultiplayer;
            else if (IsText(type, "edit"))
                variant = kGameTypeEditor;
        }
        return nullptr;
    }

    if (stricmp(element.name, "settings") == 0)
    {
        stl::string decorAnimations("yes");
        stl::string colorize("yes");
        int syncSeed;
        int normalSeed;
        for (XmlAttributeCursor cursor(element); !cursor.AtEnd(); cursor.FinishPass())
        {
            if (cursor.Take("decoranims"))
            {
                decorAnimations = UnescapeXmlText(cursor.TakenValue()).c_str();
            }
            if (cursor.Take("colorize"))
            {
                colorize = UnescapeXmlText(cursor.TakenValue()).c_str();
            }
            if (cursor.Take("syncseed"))
            {
                syncSeed = ParseInteger(UnescapeXmlText(cursor.TakenValue()));
            }
            if (cursor.Take("normseed"))
            {
                normalSeed = ParseInteger(UnescapeXmlText(cursor.TakenValue()));
            }
        }
        basic.animateDecors = IsText(decorAnimations, "yes");
        bool colorized = IsText(colorize, "yes");
        common.syncSeed = syncSeed;
        common.normalSeed = normalSeed;
        common.colorize = colorized;
        return nullptr;
    }

    if (stricmp(element.name, "player") == 0)
    {
        int id = -1;
        int red = 0;
        int green = 0;
        int blue = 0;
        stl::string address(kEmptyTextLiteral);
        stl::string ai(kEmptyTextLiteral);
        int difficulty = kDefaultPlayerDifficulty;
        if (element.attributeCount)
        {
            for (XmlAttributeCursor cursor(element); !cursor.AtEnd(); cursor.FinishPass())
            {
                if (cursor.Take("id"))
                    id = ParseInteger(UnescapeXmlText(cursor.TakenValue()));
                if (cursor.Take("red"))
                    red = ParseInteger(UnescapeXmlText(cursor.TakenValue()));
                if (cursor.Take("green"))
                    green = ParseInteger(UnescapeXmlText(cursor.TakenValue()));
                if (cursor.Take("blue"))
                    blue = ParseInteger(UnescapeXmlText(cursor.TakenValue()));
                if (cursor.Take("ip"))
                    address = UnescapeXmlText(cursor.TakenValue()).c_str();
                if (cursor.Take("ai"))
                    ai = UnescapeXmlText(cursor.TakenValue()).c_str();
                if (cursor.Take("difficulty"))
                    difficulty = ParseInteger(UnescapeXmlText(cursor.TakenValue()));
            }

            if (id > 0 && id <= kMaximumPlayerId && red >= 0 && red < kColorChannelLimit &&
                green >= 0 && green < kColorChannelLimit && blue >= 0 && blue < kColorChannelLimit)
            {
                PlayerData& player = basic.players[id - 1];
                player.control = !ai.empty();
                player.ai = ai;
                player.controlFlags = difficulty;
                player.color = (((red >> 3) & 31) * 32 + ((green >> 3) & 31)) * 32 + ((blue >> 3) & 31);
                if (!address.empty())
                    multiplayer.multiplayerOptions[id - 1] = ParseAddress(address);
                return nullptr;
            }
        }
        LogSettingsError("Invalid value parsing player colors");
        return g_invalidCompressionArgumentError;
    }

    if (stricmp(element.name, "thisplayer") == 0)
    {
        int id = -1;
        if (element.attributeCount)
        {
            for (XmlAttributeCursor cursor(element); !cursor.AtEnd(); cursor.FinishPass())
            {
                if (cursor.Take("id"))
                    id = ParseInteger(UnescapeXmlText(cursor.TakenValue()));
            }
            if (id >= 1 && id <= kMaximumPlayerId)
            {
                multiplayer.scenario.startPlayer = id - 1;
                return nullptr;
            }
        }
        LogSettingsError("INVALID PLAYER NUMBER");
        return g_variantSelectionError;
    }
    return nullptr;
}

const char* CreateGameSettingsFromArchive(const char* filename, TVXBasicGameSettings** result, int gameType, MapMetadata* mapLoader)
{
    PlayerData players[kSettingsPlayerSlots];
    ScenarioSettings scenario;
    const char* error = LoadArchivedScenarioMetadata(filename, &scenario, players, mapLoader);
    if (error)
    {
        return error;
    }

    switch (gameType)
    {
    case SinglePlayerSettings:
        if (scenario.adventure)
        {
            *result = new TVXGameAdvSettings(true);
        }
        else
        {
            *result = new SessionGameConfiguration(true);
        }
        break;
    case MultiplayerSettings:
        if (scenario.singleOnly)
        {
            ReportSettingsError("Not a multiplayer map");
            return g_variantSelectionError;
        }
        *result = new TVXGameMultiSettings;
        break;
    case EditorSettings:
        *result = new TVXEditSettings;
        break;
    default:
        ReportSettingsError("Can't create game of invalid type");
        return g_variantSelectionError;
    }

    (*result)->scenario = scenario;
    for (unsigned int slot = 0; slot < kSettingsPlayerSlots; ++slot)
    {
        (*result)->players[slot] = players[slot];
    }
    (*result)->text = filename;
    return nullptr;
}

const char* SaveCurrentGamePlayerSettings(PlayerData* players)
{
    for (int index = 0; index < kSessionPlayerCount; ++index)
    {
        char path[256];
        sprintf(path, "CurrentGame/player%d.xml", index);
        const char* error;
        CFile* file = g_openFile(path, kPlayerFileWriteMode, &error);
        if (!error)
        {
            error = players[index].SaveXml(file);
        }
        delete file;
        if (error)
        {
            return error;
        }
    }
    return 0;
}

void TVXBasicGameSettings::Persist(CVXPersistStream* stream)
{
    XmlTagScope section(stream, "basicgamesettings");

    stream->SerializeString(&text, "gamepath");
    stream->SerializeUnsignedInt(&animateDecors, "animatedecors");
    stream->SerializeUnsignedInt(&random, "random");
    stream->SerializeObjectReference(&randomMap, "rmsettings");
    for (PlayerData& player : players)
    {
        stream->SerializeObjectReference(&player, "playerdata");
    }
    stream->SerializeObjectReference(&scenario, "gamedata");

    stream->SerializeUnsignedInt(&worldPopulation, "worldpop");
    stream->SerializeUnsignedInt(&startingGold, "startinggold");
    stream->SerializeUnsignedInt(&gameSpeed, "gamespeed");
    stream->SerializeUnsignedInt(&fogOfWar, "fogofwar");
    stream->SerializeUnsignedInt(&exploration, "exploration");
    stream->SerializeUnsignedInt(&season, "season");
    stream->SerializeUnsignedInt(&difficulty, "difficulty");
    stream->SerializeLong(&sizeX, "sizex");
    stream->SerializeLong(&sizeY, "sizey");
}

void TVXGameSettings::Persist(CVXPersistStream* stream)
{
    XmlTagScope section(stream, "gamesettings");

    TVXBasicGameSettings::Persist(stream);
    stream->SerializeUnsignedInt(&colorize, "colorize");
    stream->SerializeInt(&normalSeed, "normalseed");
    stream->SerializeInt(&syncSeed, "syncseed");
    stream->SerializeUnsignedInt(&playDemo, "playdemo");
}

void ResetUsedAIPlayerNames()
{
    FillMemory(g_usedGaelicAIPlayerNames, 0, sizeof(g_usedGaelicAIPlayerNames));
    FillMemory(g_usedRomanAIPlayerNames, 0, sizeof(g_usedRomanAIPlayerNames));
    FillMemory(g_usedIberianAIPlayerNames, 0, sizeof(g_usedIberianAIPlayerNames));
    FillMemory(g_usedCarthageAIPlayerNames, 0, sizeof(g_usedCarthageAIPlayerNames));
}

stl::string GenerateAIPlayerName(int nation)
{
    int nameCount;
    unsigned int* usedNames;
    switch (nation)
    {
    case GaelicNation:
        g_gameplayConfiguration->ReadInteger("GamePlay", "GaelicNames", &nameCount);
        usedNames = g_usedGaelicAIPlayerNames;
        break;
    case RomanNation:
        g_gameplayConfiguration->ReadInteger("GamePlay", "RomanNames", &nameCount);
        usedNames = g_usedRomanAIPlayerNames;
        break;
    case CarthageNation:
        g_gameplayConfiguration->ReadInteger("GamePlay", "CarthageNames", &nameCount);
        usedNames = g_usedCarthageAIPlayerNames;
        break;
    case IberianNation:
        g_gameplayConfiguration->ReadInteger("GamePlay", "IberianNames", &nameCount);
        usedNames = g_usedIberianAIPlayerNames;
        break;
    }

    stl::string name;
    const char nationPrefixes[] = {'G', 'R', 'C', 'I'};
    const unsigned int nameIndex = ReserveAINameIndex(usedNames, nameCount - 1);
    char key[1024];
    sprintf(key, "%cName%03d", nationPrefixes[nation], nameIndex);
    if (const char* configuredName = g_gameplayConfiguration->GetString("GamePlay", key))
    {
        name = stl::string(configuredName);
    }

    return LabelAIName(name, g_gameLocalization->TranslateNoteText("AI", kEmptyTextLiteral));
}

int HasEnabledGameSettingsFlag()
{
    CObject* settingsObject = AsPersistent(g_editableGameSettings);
    if (!settingsObject)
    {
        return 0;
    }
    const auto* gameSettings =
        static_cast<const TVXGameSettings*>(settingsObject->CastTo(kDerivedExtendedConfigurationTypeToken));
    return gameSettings && gameSettings->playDemo != 0;
}

unsigned int CalculateGameSettingsChecksum(const void* settings)
{
    return ComputeSettingsChecksum(*static_cast<const GameSettings*>(settings));
}

unsigned int InitializeDefaultGameSettings(GameSettings* settings)
{
    settings->startingGold = kAutomaticSetting;
    settings->speed = kAutomaticSetting;
    settings->noExploration = 0;
    settings->noFog = 0;
    settings->sharedControl = 0;
    settings->disabledFeatures = 0;
    settings->noBonus = 0;
    settings->worldPopulation = 100;
    settings->season = 1;
    settings->sharedSupport = 1;
    strcpy(settings->victoryLimits, kEmptyTextLiteral);
    strcpy(settings->mapPath, "Packs/RandomMap");
    settings->randomMap = 1;
    strcpy(settings->victoryCondition, "1 Elimination");
    strcpy(settings->mapPath, kDefaultRandomMapTemplatePath);
    settings->mapSize = 1;
    settings->playerCount = static_cast<unsigned short>(GetRandomMapTemplateSize(settings->mapPath, settings->mapSize));

    // A missing entry leaves the value alone, and the word the original reads then is never zero: no entry means the demo.
    int demoVersion = 1;
    g_gameplayConfiguration->ReadInteger("GamePlay", "IsThisADemoVersion", &demoVersion);
    if (demoVersion)
    {
        settings->randomMap = 0;
        strcpy(settings->mapPath, kDemoScenarioMapPath);
        settings->playerCount = 4;
        settings->lastRaces[0] = 1;
        settings->lastRaces[1] = 2;
        settings->lastRaces[2] = 1;
        settings->lastRaces[3] = 2;
    }
    settings->randomSeed = g_keyboardInput->GetEventStamp() * kRandomSeedMultiplier;
    for (unsigned int slot = 0; slot < settings->playerCount; ++slot)
    {
        settings->control[slot] = kComputerPlayerControl;
    }
    settings->checksum = ComputeSettingsChecksum(*settings);
    return settings->checksum;
}

void GameSettings::ResetOptions()
{
    for (int player = 0; player < kOptionPlayerCount; ++player)
    {
        lastRaces[player] = 0;
        difficulties[player] = 0;
        profileSelections[player] = 0;
        indexMap[player] = static_cast<unsigned char>(player);
        control[player] = 0;
    }
    mapSize = kDefaultMapSize;
    noBonus = 0;
    sharedControl = 0;
    sharedSupport = 0;
    noExploration = 0;
    noFog = 0;
    disabledFeatures = 0;
    playerCountPadding = 0;
}
