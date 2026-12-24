// @exceptions: built with C++ exception handling, as the original was

#include "game/GameSettings.h"

#include "resource/Persistent.h"

namespace
{
const int kPlayerCount = 16;

void CopySessionOptions(TVXGameSettings& destination, const TVXGameSettings& source)
{
    destination.CopyCommonFrom(&source);
    destination.colorize = source.colorize;
    destination.syncSeed = source.syncSeed;
    destination.normalSeed = source.normalSeed;
    destination.playDemo = source.playDemo;
}
}

__forceinline TVXEditSettings::TVXEditSettings()
{
}

__forceinline TVXGameAdvSettings::TVXGameAdvSettings()
    : TVXGameSettings(DEFAULT_SYNC_SEED, DEFAULT_NORMAL_SEED)
{
}

void* AllocateGameSettingsReader()
{
    CVXPersistent* settings = new TVXBasicGameSettings(0);
    return settings;
}

void* CreateCompactGameConfiguration()
{
    CVXPersistent* settings = new TVXEditSettings(0u);
    return settings;
}

void* TVXEditSettings::Clone()
{
    TVXEditSettings* copy = new TVXEditSettings;
    copy->text = text;
    copy->animateDecors = animateDecors;
    copy->random = random;
    copy->randomMap.CopyOptionsFrom(&randomMap);
    for (int player = 0; player < kPlayerCount; ++player)
        copy->players[player] = players[player];
    copy->scenario = scenario;
    copy->worldPopulation = worldPopulation;
    copy->startingGold = startingGold;
    copy->gameSpeed = gameSpeed;
    copy->fogOfWar = fogOfWar;
    copy->exploration = exploration;
    copy->season = season;
    copy->difficulty = difficulty;
    copy->configurationValue = configurationValue;
    copy->sizeX = sizeX;
    copy->sizeY = sizeY;
    return copy;
}

void* CreateExtendedGameConfiguration()
{
    CVXPersistent* settings = new TVXGameSettings(0u);
    return settings;
}

void* TVXGameSettings::Clone()
{
    TVXGameSettings* copy = new TVXGameSettings;
    copy->text = text;
    copy->animateDecors = animateDecors;
    copy->random = random;
    copy->randomMap.CopyOptionsFrom(&randomMap);
    for (int player = 0; player < kPlayerCount; ++player)
        copy->players[player] = players[player];
    copy->scenario = scenario;
    copy->worldPopulation = worldPopulation;
    copy->startingGold = startingGold;
    copy->gameSpeed = gameSpeed;
    copy->fogOfWar = fogOfWar;
    copy->exploration = exploration;
    copy->season = season;
    copy->difficulty = difficulty;
    copy->configurationValue = configurationValue;
    copy->sizeX = sizeX;
    copy->sizeY = sizeY;
    copy->colorize = colorize;
    copy->syncSeed = syncSeed;
    copy->normalSeed = normalSeed;
    copy->playDemo = playDemo;
    return copy;
}

void* CreateDerivedExtendedGameConfiguration()
{
    CVXPersistent* settings = new SessionGameConfiguration(0u);
    return settings;
}

void* SessionGameConfiguration::Clone()
{
    SessionGameConfiguration* copy = new SessionGameConfiguration;
    CopySessionOptions(*copy, *this);
    return copy;
}

void* CreateAlternateExtendedGameConfiguration()
{
    CVXPersistent* settings = new TVXGameAdvSettings(0u);
    return settings;
}

void* TVXGameAdvSettings::Clone()
{
    TVXGameAdvSettings* copy = new TVXGameAdvSettings;
    CopySessionOptions(*copy, *this);
    return copy;
}

void* CreateMultiplayerGameSettings()
{
    CVXPersistent* settings = new TVXGameMultiSettings(0u);
    return settings;
}

TVXBasicGameSettings::TVXBasicGameSettings(unsigned int)
{
}
