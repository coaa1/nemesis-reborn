#pragma once
#include "stl/string.h"



#pragma pack(push, 2)
// Player setup record containing name, type, color, nation, team, and bonus.
struct PlayerSetupEntry
{
    PlayerSetupEntry();

    stl::string name;
    int type;
    int color;
    int ready;
    int nation;
    int team;
    int bonus;
};

// Settings record containing gameplay options, player slots, and map selection.
struct MultiplayerGameSettings
{

    unsigned int buildNumber;
    int noBonus;
    int noFog;
    int noExploration;
    int sharedControl;
    int sharedSupport;
    int randomMap;
    signed char playerIds[8];
    signed char playerRaces[8];
    unsigned char playerSlotTypes[8];
    unsigned int randomMapFlags;
    unsigned int randomSeed;
    unsigned int mapType;
    int startingGold;
    unsigned int populationLimit;
    unsigned short playerCount;
    unsigned char humanPlayerCount;
    unsigned char playerCountPaddingHigh;
    unsigned char difficulties[8];
    unsigned char profileSelections[8];
    int gameSpeed;
    char victoryCondition[32];
    char victoryLimit[16];
    char mapPath[92];
    int season;
};

// Player setup as the player-list vectors copy it: the name and six setup values (laid out as PlayerSetupEntry).
class PlayerSetupRecord
{
public:
    PlayerSetupRecord(const PlayerSetupRecord& source);
    PlayerSetupRecord* Assign(const PlayerSetupRecord* source);

    stl::string text;
    unsigned int scalarValues[6];
};
#pragma pack(pop)
