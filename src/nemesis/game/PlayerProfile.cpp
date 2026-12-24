#include "game/PlayerProfile.h"

#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ConversationEditor.h"
#include "game/GameSettings.h"
#include "game/PlayerSetup.h"
#include "game/PlayerStatistics.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptQueries.h"
#include "platform/DirectoryEnumerator.h"
#include "resource/FileService.h"
#include "resource/HPFileSystem.h"
#include "resource/IniConfiguration.h"
#include "resource/NativeFile.h"
#include "ui/MultiplayerLobby.h"
#include "world/RandomMapGenerator.h"

#include "stl/algorithm.h"
#include "stl/list.h"
#include "stl/memory.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
const unsigned int kProfileChecksumSeed = 0x48564849u;
const unsigned int kChecksumStringMask = 0x75b00047u;
const unsigned int kChecksumStringIncrement = 0x0ea75617u;
const int kDefaultFavoriteRace = 2;
const unsigned char kDirectoryAttribute = 0x10;
const unsigned int kRaceCount = 5;
const unsigned int kPercentScale = 100;
const unsigned int kScoreDamageOffset = 1000;
const unsigned int kScoreDefenseOffset = 10000;

unsigned int MixProfileChecksum(unsigned int state, unsigned int value)
{
    unsigned int mixed = ((((value >> 8) & 0x00ffff00u) ^ (value & 0xffffff1fu)) >> 5) +
                         (value & 7u) + value * 8u;
    unsigned int sum = value + (mixed ^ (state * 2u));
    return sum + (sum >> 31);
}

void ClearProfileAggregates(PlayerProfileStatistics& statistics)
{
    statistics.valid = false;
    statistics.rankName = kEmptyTextLiteral;
    statistics.totalDuration = 0;
    statistics.totalScoreMultipliers = 0;
    statistics.totalGoldUsed = 0;
    statistics.totalFoodUsed = 0;
    statistics.totalUnitsKilled = 0;
    statistics.totalUnitsLost = 0;
    statistics.totalHealthSacrificed = 0;
    statistics.singlePlayerGames = 0;
    statistics.multiplayerGames = 0;
    statistics.favoriteRace = kDefaultFavoriteRace;
    statistics.checksum = kProfileChecksumSeed;
    statistics.maximumUnits = 0;
    statistics.highestLevel = 0;
}

void ClearHistoryRecord(PlayerGameStatistics& game)
{
    game.id = kEmptyTextLiteral;
    game.year = game.month = game.day = game.hour = game.minute = 0;
    game.duration = 0;
    game.mapSize = 0;
    game.multiplayer = false;
    game.result = 0;
    game.goldUsed = 0;
    game.foodUsed = 0;
    game.unitsProduced = 0;
    game.unitsKilled = 0;
    game.unitsLost = 0;
    game.maximumUnits = 0;
    game.highestLevel = 0;
    game.highestLevelUnit = kEmptyTextLiteral;
    game.healthSacrificed = 0;
    game.priests = 0;
    game.favoriteUnit = kEmptyTextLiteral;
    game.enemyCount = 0;
    game.allyCount = 0;
    game.race = 0;
    game.damageTaken = 0;
    game.damageInflicted = 0;
    game.playerId = 0;
    game.goldCaptured = 0;
    game.townHallGold = 0;
    game.outpostGold = 0;
    game.powerScore = 0;
    game.killHealths = 0;
    game.dieHealths = 0;
}

enum
{
    ProfileDirectoryNameLimit = 32,
    ProfileDirectoryPrefixLimit = 16,
    ProfileDirectoryCandidateBucketCount = 2,
    AlphabetLetterCount = 26,
    ProfilePlayerSlots = 8,
    ProfilePlayerCount = 8,
    DefaultProfileRace = 2,
    ComputerPlayerType = 1,
    DefaultPlayerNation = 4,
    DemoFirstNation = 1,
    DemoSecondNation = 2
};

enum
{
    kProfilePlayerSlots = 8,
    kProfileSectionBuckets = 1000,
    kProfileEntryBuckets = 100
};

const unsigned int kUnboundedIniString = static_cast<unsigned int>(-1);

void DecodeProfileDigits(const char* encoded, unsigned char (&values)[kProfilePlayerSlots])
{
    for (int index = 0; index < kProfilePlayerSlots; ++index)
        values[index] = static_cast<unsigned char>(encoded[index] - '0');
}

struct ProfileIniOwner
{
    ProfileIniOwner()
        : file(new IniFile(kProfileSectionBuckets, kProfileEntryBuckets, g_memoryPointerPool, 0))
    {
    }

    ~ProfileIniOwner()
    {
        delete file;
    }

    IniFile* file;
};

enum
{
    kUnavailableProfileRace = 5,
    kStoredProfileRaceFallback = 4
};

const char* WriteProfileNumber(IniConfiguration& ini, const char* key, unsigned int value)
{
    char number[128];
    FormatLong(static_cast<long>(value), number);
    return ini.SetString("Player", key, number);
}

const char* WriteProfileDigits(IniConfiguration& ini, const char* key, const unsigned char* values)
{
    char encoded[kProfilePlayerSlots + 1];
    for (unsigned int index = 0; index < kProfilePlayerSlots; ++index)
        encoded[index] = static_cast<char>(values[index] + '0');
    encoded[kProfilePlayerSlots] = '\0';
    return ini.SetString("Player", key, encoded);
}

const char* WriteProfilePlayer(IniConfiguration& ini, const char* section, const PlayerSetupEntry& player)
{
    if (const char* error = ini.SetString(section, "plrname", player.name.c_str()))
        return error;
    if (const char* error = ini.SetInteger(section, "plrteam", player.team))
        return error;
    if (const char* error = ini.SetInteger(section, "plrcolor", player.color))
        return error;
    if (const char* error = ini.SetInteger(section, "plrbonus", player.bonus))
        return error;
    if (const char* error = ini.SetInteger(section, "plrnation", player.nation))
        return error;
    return ini.SetInteger(section, "plrtype", player.type);
}

const unsigned int kSectionBuckets = 1000;
const unsigned int kEntryBuckets = 100;

// Keeps the parsed file alive for the scope of one update.
struct IniFileOwner
{
    IniFile* file;

    IniFileOwner() : file(new IniFile(kSectionBuckets, kEntryBuckets, g_memoryPointerPool, 0))
    {
    }

    ~IniFileOwner()
    {
        delete file;
    }
};

// Writes the section name of the game with this id, or of the next free slot if it was never recorded.
void FindGameSection(IniConfiguration& games, const stl::string& id, unsigned int gameCount, char* section)
{
    unsigned int index = 0;
    do
    {
        sprintf(section, "game%u", index);
        if (games.FindSection(section) && strcmp(games.GetString(section, "id"), id.c_str()) == 0)
            break;
        ++index;
    } while (index < gameCount);

    if (index == gameCount)
        sprintf(section, "game%u", index);
}

enum
{
    ProfileHistorySectionIndexSize = 1000,
    ProfileHistoryEntryIndexSize = 100,
    UnsignedIntegerRadix = 10
};

const char kProfilesFile[] = "profiles/profiles.ini";
const char kDefaultProfileEntry[] = "default";

enum
{
    kIndexSizeExponent = 10,
    kMaxDirectoryNameLength = 32,
    kDirectoryPrefixLength = 16,
    kLetterCount = 26
};

int FindProfileIndex(const ProfileManager& manager, const char* name)
{
    int index = 0;
    for (PlayerProfile* profile : manager.profiles)
    {
        if (profile && profile->name == name)
            return index;
        ++index;
    }
    return -1;
}
}

GameHistoryEntry::GameHistoryEntry()
{
    summaryText = kEmptyTextLiteral;
    stl::fill(scalarStatistics, scalarStatistics + 48, 0);
    summaryDetail = kEmptyTextLiteral;
    stl::fill(detailStatistics, detailStatistics + 2, 0u);
    summaryLabel = kEmptyTextLiteral;
    stl::fill(labelStatistics, labelStatistics + 12, 0u);
}

const char* PlayerProfileStatistics::ReadGameHistory(IniConfiguration* games)
{
    ClearProfileAggregates(*this);
    PlayerGameStatistics game;
    ClearHistoryRecord(game);
    unsigned int raceGames[kRaceCount] = {};
    unsigned int singleWins = 0;
    unsigned int multiWins = 0;
    char gameKey[100];
    int gameIndex = 0;
    for (; ; ++gameIndex)
    {
        sprintf(gameKey, "game%d", gameIndex);
        if (!games->FindSection(gameKey))
            break;
        const char* error = game.ReadIni(gameKey, games);
        if (error)
            return error;

        if (game.multiplayer)
        {
            if (!game.result)
                ++multiWins;
            ++multiplayerGames;
        }
        else
        {
            if (!game.result)
                ++singleWins;
            ++singlePlayerGames;
        }
        checksum = MixProfileChecksum(checksum, multiplayerGames);
        unsigned int state = MixProfileChecksum(checksum, singlePlayerGames);
        totalDuration += static_cast<unsigned int>(game.duration);
        state = MixProfileChecksum(state, game.duration);
        unsigned int numerator = ((static_cast<unsigned int>(game.killHealths) >> 1) +
                                  game.damageInflicted + kScoreDamageOffset) * kPercentScale;
        unsigned int denominator = (static_cast<unsigned int>(game.dieHealths) >> 1) +
                                   game.damageTaken + kScoreDefenseOffset;
        int points = static_cast<int>(numerator / denominator);
        checksum = state;
        totalScoreMultipliers += points;
        if (game.race < kRaceCount)
            ++raceGames[game.race];
        else if (game.race == kRaceCount)
            game.id.erase(0, 1);
        for (unsigned int count : raceGames)
            state = MixProfileChecksum(state, count);
        totalGoldUsed += static_cast<unsigned int>(game.goldUsed);
        state = MixProfileChecksum(state, game.goldUsed);
        totalFoodUsed += static_cast<unsigned int>(game.foodUsed);
        state = MixProfileChecksum(state, game.foodUsed);
        totalUnitsKilled += static_cast<unsigned int>(game.unitsKilled);
        state = MixProfileChecksum(state, game.unitsKilled);
        totalUnitsLost += static_cast<unsigned int>(game.unitsLost);
        state = MixProfileChecksum(state, game.unitsLost);
        totalHealthSacrificed += static_cast<unsigned int>(game.healthSacrificed);
        state = MixProfileChecksum(state, game.healthSacrificed);
        checksum = MixProfileChecksum(state, game.maximumUnits);
        state = MixProfileChecksum(checksum, game.result);
        checksum = MixProfileChecksum(state, game.allyCount);
        checksum = MixProfileChecksum(checksum, game.year);
        checksum = MixProfileChecksum(checksum, game.month);
        checksum = MixProfileChecksum(checksum, game.day);
        checksum = MixProfileChecksum(checksum, game.hour);
        state = MixProfileChecksum(checksum, game.minute);
        state = MixProfileChecksum(state, game.enemyCount);
        checksum = MixProfileChecksum(state, game.highestLevel);
        AdvanceChecksum(game.highestLevelUnit);
        state = MixProfileChecksum(checksum, game.mapSize);
        state = MixProfileChecksum(state, game.priests);
        checksum = MixProfileChecksum(state, game.unitsProduced);
        AdvanceChecksum(game.favoriteUnit);
        AdvanceChecksum(game.id);
        if (static_cast<unsigned int>(game.highestLevel) > highestLevel)
        {
            highestLevel = game.highestLevel;
            secondaryLabel = game.highestLevelUnit;
        }
        if (game.maximumUnits > maximumUnits)
            maximumUnits = game.maximumUnits;
    }

    int& rankCount = gameIndex;
    char rankKey[256];
    char rankText[256];
    if (!g_gameplayConfiguration->ReadInteger("Ranks", "RanksCount", &rankCount) && rankCount > 0)
    {
        int rank = 0;
        for (; rank < rankCount; ++rank)
        {
            int requiredPoints;
            sprintf(rankKey, "RankPoints%d", rank);
            if (g_gameplayConfiguration->ReadInteger("Ranks", rankKey, &requiredPoints))
                break;
            unsigned int count = singlePlayerGames + multiplayerGames;
            if (count < 1)
                count = 1;
            if (totalScoreMultipliers / static_cast<__int64>(count) < requiredPoints)
                break;
        }
        sprintf(rankKey, "RankName%d", rank - 1);
        if (!g_gameplayConfiguration->ReadString("Ranks", rankKey, rankText, sizeof(rankText)))
        {
            rankName = g_gameLocalization->TranslateNoteText(rankText, kEmptyTextLiteral);
        }
    }
    singlePlayerWinPercent = singlePlayerGames ? singleWins * kPercentScale / singlePlayerGames : kPercentScale;
    multiplayerWinPercent = multiplayerGames ? multiWins * kPercentScale / multiplayerGames : kPercentScale;
    unsigned int raceTotal = 0;
    for (unsigned int count : raceGames)
        raceTotal += count;
    if (raceTotal)
    {
        favoriteRace = 0;
        for (unsigned int race = 1; race < kRaceCount; ++race)
        {
            if (raceGames[race] > raceGames[favoriteRace])
                favoriteRace = race;
        }
        favoriteRacePercent = raceGames[favoriteRace] * kPercentScale / raceTotal;
    }
    else
    {
        favoriteRace = -1;
        favoriteRacePercent = kPercentScale;
    }
    valid = true;
    return nullptr;
}

__declspec(noinline) void PlayerProfileStatistics::AdvanceChecksum(stl::string text)
{
    unsigned int next = ((checksum << 1) ^ kChecksumStringMask) + kChecksumStringIncrement;
    checksum = next + (next >> 31);
}

void PlayerProfileStatistics::Reset()
{
    ClearProfileAggregates(*this);
}

PlayerProfile::PlayerProfile()
    : directory((settingsChecksum.ResetOptions(), stl::allocator<char>()))
{
    name = "----";
    race = DefaultProfileRace;
    color = 0;
    savedGameCount = 0;
    favoriteValue = 0;
    savedHash = statistics.checksum;
    favorite = "";
    InitializeDefaultGameSettings(&settingsChecksum);
    players.resize(ProfilePlayerSlots, PlayerSetupEntry());
    players[1].type = ComputerPlayerType;
    players[1].color = 1;
    players[1].ready = 1;
    players[1].team = 0;
    players[1].bonus = 0;
    players[1].nation = DefaultPlayerNation;
    int demo;
    g_gameplayConfiguration->ReadInteger("GamePlay", "IsThisADemoVersion", &demo);
    if (demo)
    {
        players[0].nation = DemoFirstNation;
        players[1].nation = DemoSecondNation;
        players[2].nation = DemoFirstNation;
        players[3].nation = DemoSecondNation;
    }
}

PlayerProfile::~PlayerProfile()
{
}

void PlayerProfile::GetPlayers(stl::vector<PlayerSetupEntry>* destination)
{
    *destination = players;
}

void PlayerProfile::SetPlayers(const stl::vector<PlayerSetupEntry>* source)
{
    players = *source;
}

// Compiler gap: not proven equal to the original (different: 20 of 180 trials agree. First difference: call #3: original calls 005cc490, rebuilt calls 004135b0). The game runs the original machine code for this function.
const char* PlayerProfile::Load(const char* profileDirectory)
{
    ProfileIniOwner iniOwner;
    IniFile& ini = *iniOwner.file;
    IniConfiguration& config = *ini.GetConfiguration();
    directory = profileDirectory;
    stl::string path(profileDirectory);
    path += g_playerIniPathSuffix;
    const char* error = ini.LoadFromFile(path.c_str());
    if (error)
        return error;

    const char* playerName = config.GetString("Player", "name");
    if (!playerName)
        return g_variantSelectionError;
    name = playerName;
    error = config.ReadInteger("Player", "color", &color);
    if (error)
        return error;
    error = config.ReadInteger("Player", "race", &race);
    if (error)
        return error;

    int value;
    error = config.ReadInteger("Player", "games", &value);
    if (error)
        return error;
    savedGameCount = value;
    error = config.ReadInteger("Player", "hash", &value);
    if (error)
        return error;
    savedHash = value;

    const char* favoriteName = config.GetString("Player", "fav");
    if (!favoriteName)
        return g_variantSelectionError;
    favorite = favoriteName;
    error = config.ReadInteger("Player", "fval", &value);
    if (error)
        return error;
    favoriteValue = value;
    InitializeDefaultGameSettings(&settingsChecksum);
    error = config.ReadInteger("Player", "nobonus", &settingsChecksum.noBonus);
    if (error)
        return error;
    error = config.ReadInteger("Player", "nofogofwar", &settingsChecksum.noFog);
    if (error)
        return error;
    error = config.ReadInteger("Player", "noexploration", &settingsChecksum.noExploration);
    if (error)
        return error;
    error = config.ReadInteger("Player", "sharedcontrol", &settingsChecksum.sharedControl);
    if (error)
        return error;
    error = config.ReadInteger("Player", "sharedsupport", &settingsChecksum.sharedSupport);
    if (error)
        return error;
    error = config.ReadInteger("Player", "randommap", &settingsChecksum.randomMap);
    if (error)
        return error;
    error = config.ReadString("Player", "mapname", settingsChecksum.mapPath, kUnboundedIniString);
    if (error)
        return error;
    error = config.ReadInteger("Player", "randommapflags", &value);
    if (error)
        return error;
    settingsChecksum.disabledFeatures = value;
    error = config.ReadInteger("Player", "mapsize", &settingsChecksum.mapSize);
    if (error)
        return error;
    error = config.ReadInteger("Player", "startinggold", &settingsChecksum.startingGold);
    if (error)
        return error;
    error = config.ReadInteger("Player", "worldpop", &settingsChecksum.worldPopulation);
    if (error)
        return error;
    error = config.ReadInteger("Player", "maxplayers", &value);
    if (error)
        return error;
    settingsChecksum.playerCount = static_cast<unsigned short>(value);
    settingsChecksum.playerCountPadding = static_cast<unsigned short>(static_cast<unsigned int>(value) >> 16);
    error = config.ReadString("Player", "victorycond", settingsChecksum.victoryCondition, kUnboundedIniString);
    if (error)
        return error;
    error = config.ReadString("Player", "victorytreshold", settingsChecksum.victoryLimits, kUnboundedIniString);
    if (error)
        return error;
    error = config.ReadInteger("Player", "gamespeed", &settingsChecksum.speed);
    if (error)
        return error;
    error = config.ReadInteger("Player", "season", &settingsChecksum.season);
    if (error)
        return error;

    char encoded[256];
    error = config.ReadString("Player", "control", encoded, kUnboundedIniString);
    if (error)
        return error;
    DecodeProfileDigits(encoded, settingsChecksum.control);
    if (settingsChecksum.randomMap)
    {
        error = config.ReadInteger("Player", "lastrace", &race);
        if (error)
            return error;
    }
    else
    {
        error = config.ReadString("Player", "lastrace", encoded, kUnboundedIniString);
        if (error)
            return error;
        DecodeProfileDigits(encoded, settingsChecksum.lastRaces);
    }

    if (config.ReadString("Player", "indexmap", encoded, kUnboundedIniString))
        strcpy(encoded, g_defaultPlayerIndexMapText);
    DecodeProfileDigits(encoded, settingsChecksum.indexMap);
    error = config.ReadString("Player", "difficulties", encoded, kUnboundedIniString);
    if (error)
        return error;
    DecodeProfileDigits(encoded, settingsChecksum.difficulties);
    error = config.ReadString("Player", "profile", encoded, kUnboundedIniString);
    if (error)
        return error;
    DecodeProfileDigits(encoded, settingsChecksum.profileSelections);

    int setupCount;
    error = config.ReadInteger("Players", "Count", &setupCount);
    if (error)
        return error;
    players.resize(kProfilePlayerSlots, PlayerSetupEntry());

    char section[128];
    char setupName[256];
    for (int index = 0; index < setupCount; ++index)
    {
        sprintf(section, "Player %d", index);
        error = config.ReadString(section, "plrname", setupName, kUnboundedIniString);
        if (error)
            return error;
        error = config.ReadInteger(section, "plrteam", &players[index].team);
        if (error)
            return error;
        error = config.ReadInteger(section, "plrcolor", &players[index].color);
        if (error)
            return error;
        error = config.ReadInteger(section, "plrbonus", &players[index].bonus);
        if (error)
            return error;
        error = config.ReadInteger(section, "plrnation", &players[index].nation);
        if (error)
            return error;
        error = config.ReadInteger(section, "plrtype", &players[index].type);
        if (error)
            return error;
        players[index].name = setupName;
    }

    error = statistics.ReadGameHistory(&config);
    if (error)
        return error;
    if (savedHash != statistics.checksum ||
        savedGameCount != statistics.multiplayerGames + statistics.singlePlayerGames)
        return g_variantSelectionError;
    return nullptr;
}

// Compiler gap: not proven equal to the original (different: 245 of 254 trials agree. First difference: call #4: original calls 005cc490, rebuilt calls 004135b0). The game runs the original machine code for this function.
const char* PlayerProfile::Save(const char* directory)
{
    IniFile* parser = new IniFile(kProfileSectionBuckets, kProfileEntryBuckets, g_memoryPointerPool, 0);
    IniConfiguration& ini = *parser->GetConfiguration();
    if (directory)
        this->directory = directory;

    stl::string path = this->directory;
    path += g_playerIniPathSuffix;
    parser->LoadFromFile(path.c_str());

    
    const GameSettings& settings = settingsChecksum;
    if (const char* error = ini.SetString("Player", "name", name.c_str()))
        { delete parser; return error; }
    if (const char* error = WriteProfileNumber(ini, "color", color))
        { delete parser; return error; }
    if (const char* error = WriteProfileNumber(ini, "race", race))
        { delete parser; return error; }
    if (const char* error = WriteProfileNumber(ini, "games", savedGameCount))
        { delete parser; return error; }
    if (const char* error = WriteProfileNumber(ini, "hash", savedHash))
        { delete parser; return error; }
    if (const char* error = ini.SetString("Player", "fav", favorite.c_str()))
        { delete parser; return error; }
    if (const char* error = WriteProfileNumber(ini, "fval", favoriteValue))
        { delete parser; return error; }
    if (const char* error = ini.SetInteger("Player", "nobonus", settings.noBonus))
        { delete parser; return error; }
    if (const char* error = ini.SetInteger("Player", "nofogofwar", settings.noFog))
        { delete parser; return error; }
    if (const char* error = ini.SetInteger("Player", "noexploration", settings.noExploration))
        { delete parser; return error; }
    if (const char* error = ini.SetInteger("Player", "sharedcontrol", settings.sharedControl))
        { delete parser; return error; }
    if (const char* error = ini.SetInteger("Player", "sharedsupport", settings.sharedSupport))
        { delete parser; return error; }
    if (const char* error = ini.SetInteger("Player", "randommap", settings.randomMap))
        { delete parser; return error; }
    if (const char* error = ini.SetString("Player", "mapname", settings.mapPath))
        { delete parser; return error; }
    if (const char* error = ini.SetInteger("Player", "randommapflags", settings.disabledFeatures))
        { delete parser; return error; }
    if (const char* error = ini.SetInteger("Player", "mapsize", settings.mapSize))
        { delete parser; return error; }
    if (const char* error = ini.SetInteger("Player", "startinggold", settings.startingGold))
        { delete parser; return error; }
    if (const char* error = ini.SetInteger("Player", "worldpop", settings.worldPopulation))
        { delete parser; return error; }
    if (const char* error = ini.SetInteger("Player", "maxplayers", settings.playerCount))
        { delete parser; return error; }
    if (const char* error = ini.SetString("Player", "victorycond", settings.victoryCondition))
        { delete parser; return error; }
    if (const char* error = ini.SetString("Player", "victorytreshold", settings.victoryLimits))
        { delete parser; return error; }
    if (const char* error = ini.SetInteger("Player", "gamespeed", settings.speed))
        { delete parser; return error; }
    if (const char* error = ini.SetInteger("Player", "season", settings.season))
        { delete parser; return error; }
    if (const char* error = WriteProfileDigits(ini, "control", settings.control))
        { delete parser; return error; }

    if (settings.randomMap)
    {
        if (const char* error = ini.SetInteger("Player", "lastrace", race))
            { delete parser; return error; }
    }
    else
    {
        char encoded[kProfilePlayerSlots + 1];
        for (unsigned int index = 0; index < kProfilePlayerSlots; ++index)
        {
            unsigned char race = settings.lastRaces[index];
            if (race == kUnavailableProfileRace)
                race = kStoredProfileRaceFallback;
            encoded[index] = static_cast<char>(race + '0');
        }
        encoded[kProfilePlayerSlots] = '\0';
        if (const char* error = ini.SetString("Player", "lastrace", encoded))
            { delete parser; return error; }
    }

    if (const char* error = WriteProfileDigits(ini, "difficulties", settings.difficulties))
        { delete parser; return error; }
    if (const char* error = WriteProfileDigits(ini, "profile", settings.profileSelections))
        { delete parser; return error; }
    if (const char* error = WriteProfileDigits(ini, "indexmap", settings.indexMap))
        { delete parser; return error; }


    ini.SetInteger("Players", "Count", players.size());
    char section[128];
    for (unsigned int index = 0; index < players.size() && index < kProfilePlayerSlots; ++index)
    {
        sprintf(section, "Player %d", index);
        if (const char* error = WriteProfilePlayer(ini, section, players[index]))
        {
            delete parser;
            return error;
        }
    }

    char filename[4096];
    CopyString(filename, path.c_str());
    SetFileAttributesA(filename, FILE_ATTRIBUTE_NORMAL);
    const char* error = ini.SaveToFile(filename);
    delete parser;
    return error;
}

void PlayerProfile::RecordGame(const PlayerGameStatistics* source)
{
    PlayerGameStatistics record = *source;
    IniFileOwner ini;
    stl::string filename = directory;
    filename += g_playerIniPathSuffix;
    ini.file->LoadFromFile(filename.c_str());

    IniConfiguration& games = *ini.file->GetConfiguration();
    char section[100];
    FindGameSection(games, source->id, savedGameCount, section);

    LoadFavoriteMapCounts(&games);
    for (const auto& spent : source->goldSpentByClass)
    {
        const auto total = favoriteMapCounts.find(spent.first);
        if (total == favoriteMapCounts.end())
            favoriteMapCounts[spent.first] = spent.second;
        else
            total->second += spent.second;
    }
    SelectHighestScoringFavoriteMapName();
    SaveFavoriteMapSection(&games);

    record.WriteIni(section, &games);
    games.SaveToFile(filename.c_str());

    statistics.ReadGameHistory(&games);
    savedGameCount = statistics.multiplayerGames + statistics.singlePlayerGames;
    savedHash = statistics.checksum;
}

unsigned int* PlayerProfile::GetFavorite(stl::string* destination, unsigned int* value)
{
    if (destination != &favorite)
        *destination = favorite;
    *value = favoriteValue;
    return value;
}

void PlayerProfile::SelectHighestScoringFavoriteMapName()
{
    ScriptClassDefinition* bestMap = nullptr;
    unsigned int bestScore = 0;
    for (const auto& entry : favoriteMapCounts)
    {
        if (entry.second > bestScore)
        {
            bestMap = entry.first;
            bestScore = entry.second;
        }
    }
    if (!bestMap)
        return;
    favorite = bestMap->mapName;
    favoriteValue = bestScore;
}

int PlayerProfile::LoadFavoriteMapCounts(IniConfiguration* config)
{
    favoriteMapCounts.clear();
    IniSectionKey* section = config->FindSection("favmap");
    if (section)
    {
        for (IniEntry* entry = section->lastEntry; entry; entry = entry->previous)
        {
            stl::string name = entry->text;
            auto found = g_objectClassRegistry->classes.find(name);
            if (found == g_objectClassRegistry->classes.end() || !found->second)
                continue;

            char* text = entry->text + strlen(entry->text) + 1;
            char* end = text;
            unsigned int value = strtoul(text, &end, UnsignedIntegerRadix);
            if (*end == '\0' && text != end)
                favoriteMapCounts[found->second] = value;
        }
    }
    SelectHighestScoringFavoriteMapName();
    return 0;
}

const void* PlayerProfile::SaveFavoriteMapSection(IniConfiguration* archive)
{
    const void* sectionStatus = this;
    archive->RemoveSection("favmap");
    for (const auto& entry : favoriteMapCounts)
    {
        if (!entry.first)
            continue;

        char count[100];
        sprintf(count, "%u", entry.second);
        stl::string name = entry.first->className;
        sectionStatus = archive->SetString("favmap", name.c_str(), count);
        if (sectionStatus)
            return sectionStatus;
    }
    return sectionStatus;
}

GameSettings PlayerProfile::ExportProfileGameSettings()
{
    GameSettings settings;
    const GameSettings& stored = settingsChecksum;
    settings.noBonus = stored.noBonus;
    settings.noFog = stored.noFog;
    settings.noExploration = stored.noExploration;
    settings.sharedControl = stored.sharedControl;
    settings.sharedSupport = stored.sharedSupport;
    settings.randomMap = stored.randomMap;
    settings.disabledFeatures = stored.disabledFeatures;
    settings.mapSize = stored.mapSize;
    settings.startingGold = stored.startingGold;
    settings.worldPopulation = stored.worldPopulation;
    settings.playerCount = stored.playerCount;
    settings.speed = stored.speed;
    settings.season = stored.season;
    stl::copy(stored.control, stored.control + ProfilePlayerCount, settings.control);
    stl::copy(stored.lastRaces, stored.lastRaces + ProfilePlayerCount, settings.lastRaces);
    stl::copy(stored.difficulties, stored.difficulties + ProfilePlayerCount, settings.difficulties);
    stl::copy(stored.profileSelections, stored.profileSelections + ProfilePlayerCount, settings.profileSelections);
    strcpy(settings.mapPath, stored.mapPath);
    strcpy(settings.victoryCondition, stored.victoryCondition);
    for (unsigned int index = 0;; ++index)
    {
        settings.victoryLimits[index] = stored.victoryLimits[index];
        if (!stored.victoryLimits[index])
            break;
    }
    settings.checksum = CalculateGameSettingsChecksum(&settings);
    return settings;
}

void PlayerProfile::StoreGameSettings(const GameSettings* source)
{
    settingsChecksum = *source;
}

const char* LoadDefaultProfile(PlayerProfile** output)
{
    *output = nullptr;
    IniFile* file = new IniFile(kIndexSizeExponent, kIndexSizeExponent, g_memoryPointerPool, false);
    const char* error = file->LoadFromFile(kProfilesFile);
    if (!error)
    {
        const char* directory = file->GetConfiguration()->GetString(kEmptyTextLiteral, kDefaultProfileEntry);
        if (!directory)
        {
            error = g_variantSelectionError;
        }
        else
        {
            *output = new PlayerProfile;
            error = (*output)->Load(directory);
        }
    }
    delete file;
    return error;
}

const char* SaveDefaultProfileSelection(PlayerProfile* profile)
{
    if (!profile)
        return g_variantSelectionError;

    IniFile* file = new IniFile(kIndexSizeExponent, kIndexSizeExponent, g_memoryPointerPool, false);
    file->LoadFromFile(kProfilesFile);
    IniConfiguration* configuration = file->GetConfiguration();
    const char* error =
        configuration->SetString(kEmptyTextLiteral, kDefaultProfileEntry, profile->directory.c_str());
    if (!error)
        error = configuration->SaveToFile(kProfilesFile);
    delete file;
    return error;
}

const char* LoadOrCreateDefaultProfile(PlayerProfile** output, const char* name)
{
    if (!LoadDefaultProfile(output))
        return nullptr;
    char* directory = const_cast<char*>("profiles");
    unsigned short prefixLength = 0xffff;
    unsigned short entryIndex = 0;
    CFileService* service = MatchFileServicePrefix(&directory, &prefixLength, &entryIndex);
    service->CreateDirectoryEntry(kEmptyTextLiteral, directory);
    ProfileManager* profiles = new ProfileManager;
    profiles->LoadProfiles();
    *output = profiles->DetachProfile(0);
    if (*output)
    {
        delete profiles;
        return nullptr;
    }
    const char* error = profiles->CreateProfile(name);
    if (error)
    {
        delete profiles;
        return error;
    }
    *output = profiles->DetachProfile(0);
    const char* selectionError = *output ? nullptr : g_variantSelectionError;
    delete profiles;
    return selectionError;
}

const char* LoadOrCreateProfile(PlayerProfile** result, const char* name)
{
    *result = nullptr;
    g_createDirectory(kEmptyTextLiteral, "profiles");
    ProfileManager* volatile manager = new ProfileManager;
    manager->LoadProfiles();

    if (FindProfileIndex(*manager, name) < 0)
    {
        const char* error = manager->CreateProfile(name);
        if (error)
        {
            if (manager)
                delete manager;
            return error;
        }
    }

    *result = manager->DetachProfile(FindProfileIndex(*manager, name));
    const char* error = *result ? nullptr : g_variantSelectionError;
    if (manager)
        delete manager;
    return error;
}

int ProfileManager::FindProfile(const char* name)
{
    int index = 0;
    for (PlayerProfile* profile : profiles)
    {
        if (profile && profile->name == name)
            return index;
        ++index;
    }
    return -1;
}

const char* ProfileManager::LoadProfiles()
{
    bool hadError = false;
    stl::string path(kProfileDirectory);
    DialogFileSearch search;
    const char* status = g_findFirst(&search, kProfileDirectory);
    if (!status)
    {
        do
        {
            if ((search.attributes & kDirectoryAttribute) &&
                _stricmp(search.filename, kDirectoryAndExtensionDot) && _stricmp(search.filename, kParentDirectory))
            {
                path += kDirectorySlashSuffix;
                path += search.filename;
                PlayerProfile* profile = new PlayerProfile;
                if (profile->Load(path.c_str()))
                {
                    delete profile;
                    profile = nullptr;
                    hadError = true;
                }
                path = kProfileDirectory;
                if (profile)
                    profiles.push_back(profile);
            }
            status = g_findNext(&search);
        } while (!status);
    }
    g_findClose(&search);
    return hadError ? g_variantSelectionError : nullptr;
}

const char* ProfileManager::CreateProfile(const char* name)
{
    stl::list<stl::string> names;
    for (PlayerProfile* profile : profiles)
    {
        stl::string fullName(profile->directory.begin(), profile->directory.end());
        const char* basename = strrchr(fullName.c_str(), '/');
        stl::string baseName(basename ? basename + 1 : fullName.c_str());
        names.push_back(baseName);
    }

    stl::string directory;
    GenerateUniqueProfileDirectoryName(&names, name, &directory);
    const char* error = g_createDirectory("profiles", directory.c_str());
    if (error && error != g_errorAlreadyExists)
        return error;

    PlayerProfile* profile = new PlayerProfile;
    profile->name = name;
    directory.insert(0, "profiles/");
    error = profile->Save(directory.c_str());
    if (error)
    {
        delete profile;
        return error;
    }

    profile->Load(directory.c_str());
    profiles.push_back(profile);
    return nullptr;
}

int ProfileManager::DeleteProfile(int index)
{
    auto entry = profiles.begin();
    for (int position = 0; position < index; ++position)
    {
        if (entry == profiles.end())
            return index;
        ++entry;
    }
    if (entry == profiles.end())
        return index;

    PlayerProfile* volatile profile = *entry;
    const char* suffix = strrchr(profile->directory.c_str(), '/');
    int status = index;
    if (suffix)
        status = reinterpret_cast<int>(DeleteDirectoryRecursively("profiles", suffix));

    profiles.erase(entry);
    delete profile;
    return status;
}

int ProfileManager::RenameProfile(int index, const char* name)
{
    auto entry = profiles.begin();
    for (int position = 0; position < index && entry != profiles.end(); ++position)
        ++entry;

    PlayerProfile* profile = entry == profiles.end() ? nullptr : *entry;
    profile->name = name;
    profile->Save(nullptr);
    return 0;
}

PlayerProfile* ProfileManager::GetProfile(int index)
{
    auto entry = profiles.begin();
    for (int position = 0; position < index && entry != profiles.end(); ++position)
        ++entry;

    return entry == profiles.end() ? nullptr : *entry;
}

PlayerProfile* ProfileManager::DetachProfile(int index)
{
    auto entry = profiles.begin();
    for (int position = 0; position < index; ++position)
    {
        if (entry == profiles.end())
            return nullptr;
        ++entry;
    }
    if (entry == profiles.end())
        return nullptr;

    PlayerProfile* profile = *entry;
    profiles.erase(entry);
    return profile;
}

void __stdcall GenerateUniqueProfileDirectoryName(
    stl::list<stl::string>* names, const char* requested, stl::string* result)
{
    stl::list<stl::string> candidates[ProfileDirectoryCandidateBucketCount];
    bool valid = true;
    for (const char* character = requested; *character; ++character)
    {
        if (!isalnum(static_cast<signed char>(*character)) && *character != ' ')
        {
            valid = false;
            break;
        }
    }

    if (valid)
    {
        result->assign(requested);
        if (result->size() > ProfileDirectoryNameLimit)
            result->erase(ProfileDirectoryNameLimit);
        if (stl::find(names->begin(), names->end(), *result) == names->end())
            return;

        if (result->size() > ProfileDirectoryPrefixLimit)
            result->erase(ProfileDirectoryPrefixLimit);

        for (const stl::string& existingName : *names)
        {
            stl::string name(existingName);
            if (_strnicmp(result->c_str(), name.c_str(), result->size()) == 0)
                candidates[0].push_back(name);
        }
    }
    else
    {
        result->assign(kFallbackNameAndArchiveTag);
        candidates[0] = *names;
    }

    unsigned int position = result->size();
    unsigned int active = 0;
    while (!candidates[active].empty() && position < ProfileDirectoryNameLimit)
    {
        unsigned int frequencies[AlphabetLetterCount] = {};
        for (const stl::string& existingName : candidates[active])
        {
            stl::string name(existingName);
            if (name.size() <= position)
                continue;
            signed char letter = static_cast<signed char>(toupper(static_cast<signed char>(name[position])));
            if (letter >= 'A' && letter <= 'Z')
                ++frequencies[letter - 'A'];
        }

        unsigned int leastFrequent = 0;
        for (unsigned int letter = 1; letter < AlphabetLetterCount; ++letter)
        {
            if (frequencies[letter] < frequencies[leastFrequent])
                leastFrequent = letter;
        }
        char chosen = static_cast<char>('A' + leastFrequent);
        result->append(1, chosen);
        if (frequencies[leastFrequent] == 0)
            break;

        active = 1 - active;
        candidates[active].clear();
        for (const stl::string& existingName : candidates[1 - active])
        {
            stl::string name(existingName);
            if (name.size() > position &&
                static_cast<unsigned char>(toupper(static_cast<signed char>(name[position]))) == chosen)
            {
                candidates[active].push_back(name);
            }
        }
        ++position;
    }
}

stl::string* PlayerProfile::GetGameFileDirectory()
{
    return &directory;
}
