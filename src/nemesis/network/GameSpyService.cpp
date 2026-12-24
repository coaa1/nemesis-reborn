#include "network/GameSpyService.h"

#include "game/ScriptEnvironment.h"
#include "network/GameSpyServerInfo.h"
#include "network/NetAddr.h"
#include "network/UdpOperation.h"
#include "ui/GameSpyServerList.h"
#include "ui/MultiplayerLobby.h"

#include "stl/algorithm.h"

namespace
{
#pragma pack(push, 1)
struct ReleasedMemoryEntry
{
    unsigned int handle;
    void* cachedData;
    unsigned char references;
    unsigned char reserved;
    int (__cdecl *callback)(int operation, ReleasedMemoryEntry* entry, unsigned int argument);
};
#pragma pack(pop)

constexpr int kDirectoryStartupArgument = 8000;
constexpr int kDirectoryStartupLimit = 10;
constexpr int kDefaultPopulation = 2;
constexpr int kDefaultMapSize = 2;
constexpr int kDefaultGameType = 1;
constexpr int kDefaultSeason = 1;
constexpr unsigned int kVersionComponentMask = 255;

GameSpyServerInfo MakeDefaultServerInfo()
{
    GameSpyServerInfo info = {};
    info.population = kDefaultPopulation;
    info.size = kDefaultMapSize;
    info.gameType = kDefaultGameType;
    info.season = kDefaultSeason;
    info.fog = info.explored = info.supply = info.control = info.randomMap = true;
    info.caves = info.tents = info.stone = info.ruins = true;
    info.outposts = info.villages = info.strongholds = info.wildlife = true;
    return info;
}

const int kQueryOptionCount = 8;
}

void ReleaseGameSpyService()
{
    if (--g_gameSpyServiceReferenceCount == 0)
    {
        delete g_gameSpyService;
        g_gameSpyService = nullptr;
    }
}

void GameSpyServerBrowser::StartServerListUpdate()
{
    if (initialized)
    {
        return;
    }

    ServerListClear(directory);
    UdpOperationContext* operation = directory;
    initialized = true;
    StartUdpOperation(operation, 0, kDirectoryStartupArgument, kDirectoryStartupArgument, kDirectoryStartupLimit);
}

bool GameSpyServerBrowser::IsInitialized()
{
    return initialized;
}

int GameSpyServerBrowser::GetServerCount()
{
    return ServerListCount(directory);
}

bool GameSpyServerBrowser::GetCompatibleServer(int index, GameSpyServerInfo* server, CTCPAddr** connection)
{
    GameSpyServerInfo info = MakeDefaultServerInfo();
    char version[16];
    const unsigned int gameVersion = g_buildNumber;
    sprintf(version, "%d.%02d.%02d",
        (gameVersion >> 16) & kVersionComponentMask,
        (gameVersion >> 8) & kVersionComponentMask,
        gameVersion & kVersionComponentMask);

    GameSpyDirectoryServer* directoryServer = static_cast<GameSpyDirectoryServer*>(ServerListGetServer(directory, index));
    if (!directoryServer)
    {
        return false;
    }

    if (strcmp(ServerGetStringValue(directoryServer, "gamever", kEmptyTextLiteral), version) != 0)
    {
        return false;
    }

    strcpy(info.hostname, ServerGetStringValue(directoryServer, "hostname", info.hostname));
    info.maxPlayers = ServerGetIntValue(directoryServer, "maxplayers", info.maxPlayers);
    info.numPlayers = ServerGetIntValue(directoryServer, "numplayers", info.numPlayers);
    info.hasRules = ServerGetIntValue(directoryServer, "rules", 0) != 0;

    if (info.hasRules)
    {
        info.population = ServerGetIntValue(directoryServer, "wpop", info.population);
        info.gameType = ServerGetIntValue(directoryServer, "gtype", info.gameType);
        info.gold = ServerGetIntValue(directoryServer, "gold", info.gold);
        info.speed = ServerGetIntValue(directoryServer, "speed", info.speed);
        info.season = ServerGetIntValue(directoryServer, "season", info.season);
        info.fog = ServerGetIntValue(directoryServer, "fog", info.fog) != 0;
        info.explored = ServerGetIntValue(directoryServer, "expl", info.explored) != 0;
        info.supply = ServerGetIntValue(directoryServer, "supp", info.supply) != 0;
        info.control = ServerGetIntValue(directoryServer, "ctrl", info.control) != 0;
        info.randomMap = ServerGetIntValue(directoryServer, "rmap", info.randomMap) != 0;
        strcpy(info.map, ServerGetStringValue(directoryServer, "map", info.map));
        info.size = ServerGetIntValue(directoryServer, "size", info.size);
        info.caves = ServerGetIntValue(directoryServer, "caves", info.caves) != 0;
        info.tents = ServerGetIntValue(directoryServer, "tents", info.tents) != 0;
        info.stone = ServerGetIntValue(directoryServer, "stone", info.stone) != 0;
        info.ruins = ServerGetIntValue(directoryServer, "ruins", info.ruins) != 0;
        info.outposts = ServerGetIntValue(directoryServer, "outp", info.outposts) != 0;
        info.villages = ServerGetIntValue(directoryServer, "vill", info.villages) != 0;
        info.strongholds = ServerGetIntValue(directoryServer, "strong", info.strongholds) != 0;
        info.wildlife = ServerGetIntValue(directoryServer, "wild", info.wildlife) != 0;
    }

    stl::copy(info.hostname, info.hostname + sizeof(unsigned int), server->hostname);
    *connection = new CTCPAddr(directoryServer->address, directoryServer->port);
    return true;
}

void GameSpyQueryResponder::CopyReferencedWordToStoredSlot(const unsigned int* source)
{
    memcpy(serverInfo.hostname, source, sizeof(*source));
}

void GameSpyQueryResponder::CopyByteToBoundedOptionSlot(int index, const unsigned char* source)
{
    if (index >= 0 && index < kQueryOptionCount)
    {
        options[index] = *source;
    }
}
