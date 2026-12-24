#pragma once



#pragma pack(push, 2)
#pragma pack(push, 1)
// Packed server advertisement containing hostname, player counts, and game rules.
class GameSpyServerInfo
{
public:
    GameSpyServerInfo* InitializeDefaults();

    char hostname[64];
    int maxPlayers;
    int numPlayers;
    bool hasRules;
    unsigned char reserved;
    int population;
    int gameType;
    int gold;
    int speed;
    int season;
    bool fog;
    bool explored;
    bool supply;
    bool control;
    bool randomMap;
    char map[65];
    int size;
    bool caves;
    bool tents;
    bool stone;
    bool ruins;
    bool outposts;
    bool villages;
    bool strongholds;
    bool wildlife;
};
#pragma pack(pop)

#pragma pack(push, 1)
// Provisional packed rule serialization layout; observed fields extend through offset 0xb7.
class GameSpyRules
{
public:
    void SerializeRules(char* output, int unused);

    void** virtualTable;
    void* queryContext;
    char hostname[64];
    int maxPlayers;
    int numPlayers;
    unsigned char reserved[2];   // GameSpyServerInfo hasRules/reserved; cleared with the server info by 006ebca0 (rep stosd), never used otherwise through this object
    int worldPopulation;
    int gameType;
    int gold;
    int speed;
    int season;
    unsigned char fog;
    unsigned char exploration;
    unsigned char supply;
    unsigned char sharedControl;
    unsigned char randomMap;
    char map[65];
    int mapSize;
    unsigned char caves;
    unsigned char tents;
    unsigned char stone;
    unsigned char ruins;
    unsigned char outposts;
    unsigned char villages;
    unsigned char strongholds;
    unsigned char wildlife;
};
#pragma pack(pop)
#pragma pack(pop)
