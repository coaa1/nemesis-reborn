#include "app/GameSpyIntegration.h"

#include "network/GameSpyServerInfo.h"
#include "network/GameSpyService.h"
#include "network/UdpOperation.h"
#include "ui/GameSpyServerList.h"
#include "ui/MultiplayerLobby.h"
#include "ui/SelectionController.h"

namespace
{
constexpr unsigned int kGameSpyPollInterval = 10;
constexpr int kBrowserSocketCount = 10;
constexpr unsigned int kBrowserCreationArgument = 1;
constexpr int kGameSpyPort = 8000;
constexpr int kBrowserStatusChanged = 1;

void RescheduleGameSpyPoll(GameSpyPollEvent& event)
{
    event.nextDispatchTime = g_keyboardInput->GetEventStamp() + kGameSpyPollInterval;
    g_keyboardInput->eventSink->CopyAndEnqueueTaggedRecord(&event);
}

constexpr int kServerListIdle = 0;
}

GameSpyServerBrowser* AcquireGameSpyService()
{
    ++g_gameSpyServiceReferenceCount;
    if (g_gameSpyService)
    {
        return g_gameSpyService;
    }

    GameSpyServerBrowser* service = new GameSpyServerBrowser(kBrowserSocketCount, kBrowserCreationArgument);
    g_gameSpyService = service;
    return service;
}

void OnGameSpyServiceEvent(UdpOperationContext* unused, int event, GameSpyServerBrowser* service)
{
    if (event == kBrowserStatusChanged && ServerListState(service->directory) == kServerListIdle)
        service->initialized = false;
}

int PollGameSpyService(void* action)
{
    GameSpyPollEvent& event = *static_cast<GameSpyPollEvent*>(action);
    RescheduleGameSpyPoll(event);
    GameSpyServerBrowser* service = static_cast<GameSpyServerBrowser*>(event.service);
    if (service->initialized)
    {
        ServerListThink(service->directory);
    }
    return 0;
}

GameSpyQueryResponder* CreateGameSpyQueryResponder()
{
    return new GameSpyQueryResponder;
}

void BuildGameSpyBasicResponse(char* destination, int unused, void* responder)
{
    char version[16];
    *destination = '\0';
    const unsigned int versionNumber = g_buildNumber;
    sprintf(version, "%d.%02d.%02d",
        (versionNumber >> 16) & 0xff, (versionNumber >> 8) & 0xff, versionNumber & 0xff);
    sprintf(destination, "\\gamename\\celtickings\\gamever\\%s\\location\\3", version);
}

void BuildGameSpyInfoResponse(char* destination, int unused, void* context)
{
    const GameSpyQueryResponder* responder = static_cast<const GameSpyQueryResponder*>(context);
    *destination = '\0';
    sprintf(destination,
        "\\hostname\\%s\\hostport\\%d\\gamemode\\openplaying\\numplayers\\%d\\maxplayers\\%d",
        responder->serverInfo.hostname, kGameSpyPort, responder->serverInfo.numPlayers,
        responder->serverInfo.maxPlayers);
}

void BuildGameSpyRulesResponse(char* destination, int value, void* context)
{
    GameSpyRules* responder = static_cast<GameSpyRules*>(context);
    *destination = '\0';
    responder->SerializeRules(destination, value);
}

void BuildEmptyGameSpyPlayerResponse(char* destination, int unused, void* responder)
{
    *destination = '\0';
}

int PollGameSpyQueryService(void* action)
{
    GameSpyPollEvent& event = *static_cast<GameSpyPollEvent*>(action);
    RescheduleGameSpyPoll(event);
    GameSpyQueryResponder* responder = static_cast<GameSpyQueryResponder*>(event.service);
    qr_process_queries(responder->queryContext);
    return 0;
}
