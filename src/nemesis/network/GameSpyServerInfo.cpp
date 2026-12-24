#include "network/GameSpyServerInfo.h"

#include "platform/CRuntime.h"

#include "stl/algorithm.h"

namespace
{
const int DefaultPopulation = 2;
const int DefaultGameType = 1;
const int DefaultGold = 0;
const int DefaultSpeed = 0;
const int DefaultSeason = 1;
const int DefaultMapSize = 2;
const int EnabledRule = 1;

void AppendRule(char*& output, int value, int defaultValue, const char* format)
{
    if (value == defaultValue)
    {
        return;
    }

    sprintf(output, format, value);
    output += strlen(output);
}
}

GameSpyServerInfo* GameSpyServerInfo::InitializeDefaults()
{
    stl::fill(hostname, hostname + sizeof(hostname), '\0');
    maxPlayers = 0;
    numPlayers = 0;
    hasRules = false;
    reserved = 0;
    population = DefaultPopulation;
    gameType = DefaultGameType;
    gold = DefaultGold;
    speed = DefaultSpeed;
    season = DefaultSeason;
    fog = true;
    explored = true;
    supply = true;
    control = true;
    randomMap = true;
    stl::fill(map, map + sizeof(map), '\0');
    size = DefaultMapSize;
    caves = true;
    tents = true;
    stone = true;
    ruins = true;
    outposts = true;
    villages = true;
    strongholds = true;
    wildlife = true;
    return this;
}

void GameSpyRules::SerializeRules(char* output, int unused)
{
    sprintf(output, "\\rules\\1");
    char* end = output + strlen(output);

    AppendRule(end, worldPopulation, DefaultPopulation, "\\wpop\\%d");
    AppendRule(end, gameType, DefaultGameType, "\\gtype\\%d");
    AppendRule(end, gold, DefaultGold, "\\gold\\%d");
    AppendRule(end, speed, DefaultSpeed, "\\speed\\%d");
    AppendRule(end, season, DefaultSeason, "\\season\\%d");
    AppendRule(end, fog, EnabledRule, "\\fog\\%d");
    AppendRule(end, exploration, EnabledRule, "\\expl\\%d");
    AppendRule(end, supply, EnabledRule, "\\supp\\%d");
    AppendRule(end, sharedControl, EnabledRule, "\\ctrl\\%d");
    AppendRule(end, randomMap, EnabledRule, "\\rmap\\%d");

    sprintf(end, "\\map\\%d", map);
    end += strlen(end);

    AppendRule(end, mapSize, DefaultMapSize, "\\size\\%d");
    AppendRule(end, caves, EnabledRule, "\\caves\\%d");
    AppendRule(end, tents, EnabledRule, "\\tents\\%d");
    AppendRule(end, stone, EnabledRule, "\\stone\\%d");
    AppendRule(end, ruins, EnabledRule, "\\ruins\\%d");
    AppendRule(end, outposts, EnabledRule, "\\outp\\%d");
    AppendRule(end, villages, EnabledRule, "\\vill\\%d");
    AppendRule(end, strongholds, EnabledRule, "\\strong\\%d");

    if (wildlife != EnabledRule)
    {
        sprintf(end, "\\wild\\%d", wildlife);
    }
}
