#pragma once

class GameSpyQueryResponder;
class GameSpyServerBrowser;
struct UdpOperationContext;

GameSpyServerBrowser* AcquireGameSpyService();
void OnGameSpyServiceEvent(UdpOperationContext* unused, int event, GameSpyServerBrowser* service);
int PollGameSpyService(void* action);
GameSpyQueryResponder* CreateGameSpyQueryResponder();
void BuildGameSpyBasicResponse(char* destination, int unused, void* responder);
void BuildGameSpyInfoResponse(char* destination, int unused, void* responder);
void BuildGameSpyRulesResponse(char* destination, int value, void* responder);
void BuildEmptyGameSpyPlayerResponse(char* destination, int unused, void* responder);
int PollGameSpyQueryService(void* event);
