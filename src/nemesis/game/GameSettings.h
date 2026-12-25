#pragma once
#include "stl/string.h"
#include "game/PlayerState.h"
#include "resource/File.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/XmlParser.h"
#include "world/RandomMapSettings.h"

class CFile;
class CVXPersistStream;
class GameSettings;
class MapMetadata;
class PlayerData;
class PlayerState;
class RandomMapSettings;
class ScenarioSettings;
class SessionGameConfiguration;
class TVXBasicGameSettings;
class TVXEditSettings;
class TVXGameAdvSettings;
class TVXGameMultiSettings;
class TVXGameSettings;

#pragma pack(push, 2)
// Polymorphic scenario metadata and settings; minimum observed size including base storage.
class ScenarioSettings : public XmlTagHandler, virtual public CVXPersistent
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    ScenarioSettings& operator=(const ScenarioSettings& source);
    ScenarioSettings();
    const char* SaveXml(const char* filename);
    virtual void Persist(CVXPersistStream* stream);

    unsigned int adventure;
    stl::string name;
    stl::string author;
    stl::string description;
    stl::string lastEditedMap;
    stl::string startMap;
    stl::string victoryCondition;
    stl::string victoryThreshold;
    unsigned int singleOnly;
    int userInterface;
    int startPlayer;
    unsigned int season;
};

// Game configuration containing rules, player options, checksum, victory limits, and map path.
class GameSettings
{
public:
    void ResetOptions();
    GameSettings()
    {
    }

    unsigned int checksum;
    int noBonus;
    int noFog;
    int noExploration;
    int sharedControl;
    int sharedSupport;
    int randomMap;
    unsigned char indexMap[8];
    unsigned char lastRaces[8];
    unsigned char control[8];
    unsigned int disabledFeatures;
    unsigned int randomSeed;
    int mapSize;
    int startingGold;
    int worldPopulation;
    unsigned short playerCount;
    unsigned short playerCountPadding;
    unsigned char difficulties[8];
    unsigned char profileSelections[8];
    int speed;
    char victoryCondition[32];
    char victoryLimits[16];
    char mapPath[92];
    int season;
};

// Provisional polymorphic player configuration with XML loading, saving, and player synchronization.
class PlayerData : public XmlTagHandler, virtual public CVXPersistent
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    PlayerData& operator=(const PlayerData& source);
    PlayerData();
    void ResetForPlayer(int playerSlot);
    void InitializePlayerIdentity(int playerSlot);
    void ReadFromPlayer(const PlayerState* player);
    void ApplyToPlayer(PlayerState* player);
    const char* SaveXml(CFile* stream);
    const char* LoadXml(CFile* stream);
    virtual void Persist(CVXPersistStream* stream);
    unsigned int& GetActive() { return enemyFlags; }
    __declspec(property(get=GetActive)) unsigned int active;

    unsigned int race;
    unsigned int control;
    unsigned int enemyFlags;
    stl::string ai;
    unsigned int controlFlags;
    unsigned int configurationValue;
    unsigned int configurationLimit;
    unsigned int configurationMode;
    stl::string name;
    unsigned int color;
    unsigned int configurationFlags;
    unsigned int relations[16];
    unsigned int playerIndex;
};

// Provisional polymorphic settings base owning random-map, player, and scenario settings.
class TVXBasicGameSettings : virtual public CVXPersistent
{
public:
    virtual void* Clone();
    TVXBasicGameSettings* CopyCommonFrom(const TVXBasicGameSettings* source);
    TVXBasicGameSettings(unsigned int unused);
    virtual void* CastTo(const char* className);
    TVXBasicGameSettings();
    virtual void Persist(CVXPersistStream* stream);
    unsigned int GetGroupReductionMode() const { return difficulty; }
    void SetGroupReductionMode(unsigned int value) { difficulty = value; }
    __declspec(property(get=GetGroupReductionMode, put=SetGroupReductionMode)) unsigned int groupReductionMode;
    PlayerData* GetDiplomacyParticipants() { return players; }
    __declspec(property(get=GetDiplomacyParticipants)) PlayerData* diplomacyParticipants;
    unsigned int& GetGaikaExplorationRestricted()
    {
        return exploration;
    }
    void SetGaikaExplorationRestricted(unsigned int value)
    {
        exploration = value;
    }
    __declspec(property(get=GetGaikaExplorationRestricted, put=SetGaikaExplorationRestricted)) unsigned int gaikaExplorationRestricted;
    unsigned int& GetUseGaikaRevealFlag()
    {
        return fogOfWar;
    }
    void SetUseGaikaRevealFlag(unsigned int value)
    {
        fogOfWar = value;
    }
    __declspec(property(get=GetUseGaikaRevealFlag, put=SetUseGaikaRevealFlag)) unsigned int useGaikaRevealFlag;
    bool IsLoadingSavedGame() const
    {
        return configurationValue != 0;
    }

    stl::string text;
    unsigned int animateDecors;
    unsigned int random;
    RandomMapSettings randomMap;
    PlayerData players[16];
    ScenarioSettings scenario;
    unsigned int worldPopulation;
    unsigned int startingGold;
    unsigned int gameSpeed;
    unsigned int fogOfWar;
    unsigned int exploration;
    unsigned int season;
    unsigned int difficulty;
    unsigned int configurationValue;
    int sizeX;
    int sizeY;
};

// Provides a cloneable compact configuration containing the common game settings.
class TVXEditSettings : public TVXBasicGameSettings
{
public:
    virtual void* Clone();
    virtual void* CastTo(const char* className);
    TVXEditSettings();
    TVXEditSettings* CopyOptionsFrom(const TVXEditSettings* source);
    explicit TVXEditSettings(unsigned int loading) : TVXBasicGameSettings(loading)
    {
    }
};

// Extends common game configuration with four additional scalar settings.
class TVXGameSettings : public TVXBasicGameSettings
{
public:
    virtual void* Clone();
    TVXGameSettings* CopyOptionsFrom(const TVXGameSettings* source);
    virtual void* CastTo(const char* className);
    TVXGameSettings* CopySessionOptionsFrom(const TVXGameSettings* source);
    virtual void Persist(CVXPersistStream* stream);
    TVXGameSettings()
        : colorize(0), syncSeed(111), normalSeed(22), playDemo(0)
    {
    }
    enum DefaultSeed
    {
        DEFAULT_SYNC_SEED = 111,
        DEFAULT_NORMAL_SEED = 22
    };

    TVXGameSettings(int initialSyncSeed, int initialNormalSeed)
        : colorize(0), syncSeed(initialSyncSeed), normalSeed(initialNormalSeed), playDemo(0)
    {
    }
    explicit TVXGameSettings(unsigned int loading) : TVXBasicGameSettings(loading)
    {
    }

    unsigned int colorize;
    int syncSeed;
    int normalSeed;
    unsigned int playDemo;
};

// Provides the extended configuration variant used when running and persisting game sessions.
class SessionGameConfiguration : public TVXGameSettings
{
public:
    virtual void* Clone();
    virtual void* CastTo(const char* className);
    explicit SessionGameConfiguration(bool forLoading) : TVXGameSettings()
    {
    }
    SessionGameConfiguration()
        : TVXGameSettings(DEFAULT_SYNC_SEED, DEFAULT_NORMAL_SEED)
    {
    }
    explicit SessionGameConfiguration(unsigned int loading) : TVXGameSettings(loading)
    {
    }
};

// Provisional settings derivative adding four words copied during archive settings operations.
class TVXGameAdvSettings : public TVXGameSettings
{
public:
    virtual void* Clone();
    virtual void* CastTo(const char* className);
    TVXGameAdvSettings();
    explicit TVXGameAdvSettings(unsigned int loading) : TVXGameSettings(loading)
    {
    }
    explicit TVXGameAdvSettings(bool forLoading) : TVXGameSettings()
    {
    }
};

class TVXGameMultiSettings : public TVXGameSettings
{
public:
    virtual void* Clone();
    virtual void* CastTo(const char* className);
    TVXGameMultiSettings();
    TVXGameMultiSettings* CopyOptionsFrom(const TVXGameMultiSettings* source);
    explicit TVXGameMultiSettings(unsigned int loading) : TVXGameSettings(loading)
    {
    }

    unsigned int multiplayerOptions[8];
};

// Reads game settings XML and constructs the selected configuration variant.
class GameConfigurationXmlReader : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    GameConfigurationXmlReader() : variant(3) {}

    unsigned int variant;
    TVXBasicGameSettings basic;
    TVXEditSettings editor;
    TVXGameSettings common;
    SessionGameConfiguration singlePlayer;
    TVXGameAdvSettings adventure;
    TVXGameMultiSettings multiplayer;
};
#pragma pack(pop)

void* AllocateGameSettingsReader();
void* CreateCompactGameConfiguration();
void* CreateExtendedGameConfiguration();
void* CreateDerivedExtendedGameConfiguration();
void* CreateAlternateExtendedGameConfiguration();
void* CreateMultiplayerGameSettings();
int ReturnNegativeTwoSentinel();
int CompareIntegersDescending(const int* first, const int* second);
const char* GetSettingsReaderTypeToken();
const char* GetCompactConfigurationTypeToken();
const char* GetExtendedConfigurationTypeToken();
const char* GetAlternateExtendedConfigurationTypeToken();
const char* LoadArchivedScenarioMetadata(const char* archiveName, ScenarioSettings* scenario, PlayerData* players, void* mapLoader);
const char* LoadGameSettings(const char* filename, TVXBasicGameSettings** result);
const char* CreateGameSettingsFromArchive(const char* filename, TVXBasicGameSettings** result, int gameType, MapMetadata* mapLoader);
const char* SaveCurrentGamePlayerSettings(PlayerData* players);
void ResetUsedAIPlayerNames();
stl::string GenerateAIPlayerName(int nation);
int HasEnabledGameSettingsFlag();
unsigned int CalculateGameSettingsChecksum(const void* settings);
unsigned int InitializeDefaultGameSettings(GameSettings* settings);

extern const int kSettingsReaderEmbeddedPersistentBaseOffsets[2];
extern const int kCompactConfigurationTailBaseOffsets[2];
extern const int kExtendedConfigurationTailBaseOffsets[2];
extern const int kDerivedConfigurationTailBaseOffsets[2];
extern const int kAlternateExtendedConfigurationEmbeddedBaseOffsets[2];
extern const int kMultiplayerSettingsSharedBaseOffsets[2];
extern const int kCompactSettingsSecondaryVirtualBaseOffsets[2];
extern const int kExtendedSettingsSecondaryVirtualBaseOffsets[2];
extern const char kGameTag[5];
extern const char g_playerDataXmlTag[11];
extern const char g_controlTextDisabled[9];
extern const char g_controlTextRescue[7];
extern const char g_controlTextBoth[5];
extern const char g_controlTextComputer[9];
extern const char g_controlTextHuman[6];
extern const char g_raceTextIberian[8];
extern const char g_raceTextCarthage[9];
extern const char g_raceTextMutable[8];
extern const char g_raceTextRandom[7];
extern const char g_raceTextRoman[6];
extern const char g_raceTextGaul[5];
extern const char* const kSettingsReaderTypeToken;
extern const char* const kCompactConfigurationTypeToken;
extern const char* const kExtendedConfigurationTypeToken;
extern const char* const kAlternateExtendedConfigurationTypeToken;
extern const char* const kDerivedExtendedConfigurationTypeToken;
extern const char* const kMultiplayerSettingsClassToken;
extern unsigned int g_usedGaelicAIPlayerNames[256];
extern const char kDemoScenarioMapPath[15];
extern const char kDefaultRandomMapTemplatePath[32];
extern unsigned int g_usedCarthageAIPlayerNames[256];
extern unsigned int g_usedIberianAIPlayerNames[256];
extern unsigned int g_usedRomanAIPlayerNames[256];
