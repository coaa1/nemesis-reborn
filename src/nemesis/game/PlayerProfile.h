#pragma once
#include "stl/list.h"
#include "stl/map.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "game/GameSettings.h"
#include "game/PlayerSetup.h"
#include "game/PlayerStatistics.h"
#include "game/ScriptClass.h"
#include "resource/IniConfiguration.h"

class CPtrPool;
class GameHistoryEntry;
class GameSettings;
class IniConfiguration;
class PlayerGameStatistics;
class PlayerProfile;
class PlayerProfileStatistics;
struct PlayerSetupEntry;
class ScriptClassDefinition;

#pragma pack(push, 2)
// A saved game's summary, scalar statistics, and counts.
class GameHistoryEntry
{
public:
    GameHistoryEntry();
    ~GameHistoryEntry()
    {
    }

    stl::string summaryText;
    unsigned char scalarStatistics[48];
    stl::string summaryDetail;
    unsigned int detailStatistics[2];
    stl::string summaryLabel;
    unsigned int labelStatistics[12];
    stl::map<unsigned int, unsigned int> summaryCounts;
};

// Packed aggregate game-history statistics with strings, sixty-four-bit totals, and checksum.
class PlayerProfileStatistics
{
public:
    const char* ReadGameHistory(IniConfiguration* games);
    void AdvanceChecksum(stl::string text);
    void Reset();
    PlayerProfileStatistics()
    {
        Reset();
    }

    unsigned char valid;
    stl::string rankName;
    unsigned int singlePlayerGames;
    unsigned int singlePlayerWinPercent;
    unsigned int multiplayerGames;
    unsigned int multiplayerWinPercent;
    unsigned __int64 totalDuration;
    __int64 totalScoreMultipliers;
    int favoriteRace;
    unsigned int favoriteRacePercent;
    unsigned __int64 totalGoldUsed;
    unsigned __int64 totalFoodUsed;
    unsigned __int64 totalUnitsKilled;
    unsigned __int64 totalUnitsLost;
    unsigned __int64 totalHealthSacrificed;
    stl::string secondaryLabel;
    unsigned int highestLevel;
    int maximumUnits;
    unsigned int checksum;
};

// Profile owning aggregate statistics, strings, a tree, and a game-settings vector.
class PlayerProfile
{
public:
    PlayerProfile();
    ~PlayerProfile();
    void GetPlayers(stl::vector<PlayerSetupEntry>* destination);
    void SetPlayers(const stl::vector<PlayerSetupEntry>* source);
    const char* Load(const char* directory);
    const char* Save(const char* directory);
    void RecordGame(const PlayerGameStatistics* source);
    unsigned int* GetFavorite(stl::string* destination, unsigned int* value);
    void SelectHighestScoringFavoriteMapName();
    int LoadFavoriteMapCounts(IniConfiguration* config);
    const void* SaveFavoriteMapSection(IniConfiguration* archive);
    GameSettings ExportProfileGameSettings();
    void StoreGameSettings(const GameSettings* source);
    stl::string* GetGameFileDirectory();
    void StoreGameSettings(const void* source)
    {
        StoreGameSettings(static_cast<const GameSettings*>(source));
    }

    stl::string name;
    int race;
    int color;
    PlayerProfileStatistics statistics;
    unsigned int savedHash;
    unsigned int savedGameCount;
    GameSettings settingsChecksum;
    stl::string directory;
    stl::map<ScriptClassDefinition*, unsigned int> favoriteMapCounts;
    stl::string favorite;
    unsigned int favoriteValue;
    stl::vector<PlayerSetupEntry> players;
};

// Owning profile collection backed by a circular doubly linked pointer list.
class ProfileManager
{
public:
    int FindProfile(const char* name);
    const char* LoadProfiles();
    const char* CreateProfile(const char* name);
    int DeleteProfile(int index);
    int RenameProfile(int index, const char* name);
    PlayerProfile* GetProfile(int index);
    PlayerProfile* DetachProfile(int index);
    ProfileManager() {}
    ~ProfileManager()
    {
        for (PlayerProfile* profile : profiles)
            delete profile;
    }

    stl::list<PlayerProfile*> profiles;
};

// An aggregate summary and sixteen saved game histories.
struct GameHistoryArchive
{
    ~GameHistoryArchive();

    GameHistoryEntry summary;
    GameHistoryEntry entries[16];
};
#pragma pack(pop)

const char* LoadDefaultProfile(PlayerProfile** output);
const char* SaveDefaultProfileSelection(PlayerProfile* profile);
const char* LoadOrCreateDefaultProfile(PlayerProfile** output, const char* name);
const char* LoadOrCreateProfile(PlayerProfile** result, const char* name);
void __stdcall GenerateUniqueProfileDirectoryName(stl::list<stl::string>* names, const char* requested, stl::string* result);

extern const char kFallbackNameAndArchiveTag[2];
extern const char g_defaultPlayerIndexMapText[9];
extern const char g_playerIniPathSuffix[12];
extern const char kProfileDirectory[9];
extern CPtrPool* g_memoryPointerPool;
