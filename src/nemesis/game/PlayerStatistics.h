#pragma once
#include "stl/map.h"
#include "stl/string.h"
#include "game/GameSettings.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "resource/IniConfiguration.h"
#include "resource/PersistStream.h"
#include "world/MapObject.h"

class CVXMapObj;
class CVXPersistStream;
class IniConfiguration;
class PlayerGameStatistics;
class ScriptClassDefinition;
class TVXBasicGameSettings;

#pragma pack(push, 2)
// Packed player statistics record with identifier, date, counters, strings, and class gold map.
class PlayerGameStatistics
{
public:
    PlayerGameStatistics* GetActivePlayerStatistics(int playerIndex);
    PlayerGameStatistics* GetPlayerStatistics(int playerIndex);
    void Initialize(unsigned char multiplayer, unsigned int race);
    const char* WriteIni(const char* section, IniConfiguration* writer);
    const char* ReadIni(const char* section, IniConfiguration* reader);
    void Serialize(CVXPersistStream* archive);
    void AddClassGoldSpent(ScriptClassDefinition* objectClass, unsigned int amount);
    void SubtractItemCost(ScriptClassDefinition* objectClass, int amount);
    unsigned int GetScoreMultiplier();
    unsigned int GetOverallScore();
    unsigned int GetPowerScoreBonus();
    int GetPowerScore();
    __forceinline PlayerGameStatistics()
    {
        id = kEmptyTextLiteral;
        year = month = day = hour = minute = 0;
        duration = 0;
        mapSize = 0;
        multiplayer = 0;
        result = 0;
        goldUsed = 0;
        foodUsed = 0;
        unitsProduced = 0;
        unitsKilled = 0;
        unitsLost = 0;
        maximumUnits = 0;
        highestLevel = 0;
        highestLevelUnit = kEmptyTextLiteral;
        healthSacrificed = 0;
        priests = 0;
        favoriteUnit = kEmptyTextLiteral;
        enemyCount = 0;
        allyCount = 0;
        race = 0;
        damageTaken = 0;
        damageInflicted = 0;
        playerId = 0;
        goldCaptured = 0;
        townHallGold = 0;
        outpostGold = 0;
        powerScore = 0;
        killHealths = 0;
        dieHealths = 0;
    }

    stl::string id;
    unsigned short year;
    unsigned short month;
    unsigned short day;
    unsigned short hour;
    unsigned short minute;
    int duration;
    int mapSize;
    unsigned char multiplayer;
    unsigned char result;
    int goldUsed;
    int foodUsed;
    int unitsProduced;
    int unitsKilled;
    int unitsLost;
    int maximumUnits;
    int highestLevel;
    stl::string highestLevelUnit;
    int healthSacrificed;
    int priests;
    stl::string favoriteUnit;
    int enemyCount;
    int allyCount;
    unsigned int race;
    int damageTaken;
    int damageInflicted;
    int playerId;
    unsigned int goldCaptured;
    int townHallGold;
    int outpostGold;
    int powerScore;
    int killHealths;
    int dieHealths;
    stl::map<ScriptClassDefinition*, int> goldSpentByClass;
};

// Provisional statistics storage containing a fallback record and sixteen player records; minimum observed size.
class GameStatistics
{
public:
    void InitializePlayers(TVXBasicGameSettings* configuration);
    PlayerGameStatistics* GetActivePlayerStatistics(int playerIndex)
    {
        return fallbackStatistics.GetActivePlayerStatistics(playerIndex);
    }
    operator PlayerGameStatistics&()
    {
        return fallbackStatistics;
    }
    operator const PlayerGameStatistics&() const
    {
        return fallbackStatistics;
    }
    PlayerGameStatistics* GetPlayerStatistics(int playerIndex)
    {
        return fallbackStatistics.GetPlayerStatistics(playerIndex);
    }

    PlayerGameStatistics fallbackStatistics;
    PlayerGameStatistics players[16];
};

// Player-filtered resource, unit-value, and settlement-point accumulation context.
class PlayerScoreTotals
{
public:
    void AccumulateWorld();
    bool AccumulateUnit(CVXMapObj* object);

    unsigned int scanMask;
    unsigned int primaryResources;
    unsigned int secondaryResources;
    unsigned int worldUnitValue;
    unsigned int settlementUnitValue;
    unsigned int settlementPoints;
    unsigned int ownerMask;
};

// Object mask and accumulated cargo amounts for zero and nonzero cargo types, followed by unit strength.
struct UnitAndWagonTotals
{

    unsigned int objectMask;
    unsigned int firstCargoAmount;
    unsigned int otherCargoAmount;
    unsigned int unitStrength;
};
#pragma pack(pop)

unsigned int GetTeamMilitaryScore(int playerIndex);
unsigned int GetTeamPowerScore(int playerIndex);
unsigned int GetTeamAchievementsScore(int playerIndex);
unsigned int GetTeamOverallScore(int playerIndex);
