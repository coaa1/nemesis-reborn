#include "ui/GameSpyServerList.h"

#include "base/StringUtilities.h"
#include "editor/BuildingImportDialog.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptEnvironment.h"
#include "network/GameSpyServerInfo.h"
#include "network/NetAddr.h"
#include "ui/Dialog.h"
#include "ui/List.h"
#include "ui/MainMenu.h"
#include "ui/Menu.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ProfileMenu.h"
#include "ui/TextControl.h"

namespace
{
enum
{
    serverListControlId = 0x1006,
    serverDetailsControlId = 0x9000,
    backButtonId = 0x9007,
    selectionChangedNotification = 1,
    commandNotification = 0x12345604
};
}

CUIGameSpyServerList* CreateGameSpyServerList()
{
    return new CUIGameSpyServerList;
}

const char* CUIGameSpyServerList::GetClassName()
{
    return kGameSpyServerListClassNamePointer;
}

void* CUIGameSpyServerList::CastTo(const char* className)
{
    if (className == kGameSpyServerListClassNamePointer)
        return this;
    return CVXUIMenu::CastTo(className);
}

const char* CUIGameSpyServerList::LoadMenu()
{
    return InterfaceDialog::LoadFromFile("menuini/gs_browse.ini", nullptr, nullptr,
        reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
}

int CUIGameSpyServerList::Initialize()
{
    int initializationStatus = InterfaceDialog::Initialize();
    CUISList* serverList = static_cast<CUISList*>(FindChildOfClass(serverListControlId, g_cUISListClassName));
    if (!g_serverListInitializationSeen)
        g_serverListInitializationSeen = 1;

    serverList->RemoveItems(0, serverList->itemCount, 1);
    serverList->InsertItem(AllocateStringCopy("Searching for games..."), nullptr, -1, 0, -1, 1);
    gameSpyService->StartServerListUpdate();
    RefreshServerList();
    serverList->RemoveItems(0, serverList->itemCount, 1);
    return initializationStatus;
}

void CUIGameSpyServerList::RefreshServerList()
{
    if (!gameSpyService->IsInitialized())
        return;

    CUISList* serverList = static_cast<CUISList*>(FindChildOfClass(serverListControlId, g_cUISListClassName));
    serverList->RemoveItems(0, serverList->itemCount, 1);
    int serverCount = gameSpyService->GetServerCount();

    for (int serverIndex = 0; serverIndex < serverCount; ++serverIndex)
    {
        GameSpyServerInfo server;
        server.InitializeDefaults();
        CTCPAddr* connection = nullptr;
        if (!gameSpyService->GetCompatibleServer(serverIndex, &server, &connection))
            continue;

        char text[512];
        sprintf(text, "%s  %d/%d", server.hostname, server.numPlayers, server.maxPlayers);
        serverList->InsertItem(AllocateStringCopy(text), nullptr, serverIndex, 0, -1, 1);
        delete connection;
    }
}

void CUIGameSpyServerList::ShowServerDetails(int selection)
{
    CUITextW* details = static_cast<CUITextW*>(FindChildOfClass(serverDetailsControlId, g_cUITextWClassName));
    details->SetText(kEmptyTextLiteral, 1);

    GameSpyServerInfo server;
    server.InitializeDefaults();
    CTCPAddr* connection = nullptr;
    if (!gameSpyService->GetCompatibleServer(selection, &server, &connection))
        return;

    delete connection;
    char text[1024];
    sprintf(text, "Exploration: %s", server.explored ? "Yes" : "No");
    sprintf(text + strlen(text), "Fog of war: %s", server.fog ? "Yes" : "No");
    sprintf(text + strlen(text), "Shared control: %s", server.control ? "Yes" : "No");
    sprintf(text + strlen(text), "Shared support: %s", server.supply ? "Yes" : "No");
    details->SetText(text, 1);
}

int CUIGameSpyServerList::HandleEvent(void* event)
{
    WindowEvent* notification = static_cast<WindowEvent*>(event);
    if (notification->notificationCode == selectionChangedNotification)
    {
        CUISList* serverList = static_cast<CUISList*>(FindChildOfClass(serverListControlId, g_cUISListClassName));
        if (serverList->lastSelectedIndex < serverList->itemCount)
            ShowServerDetails(serverList->items[serverList->lastSelectedIndex].dataString);
    }

    if (notification->notificationCode == commandNotification && notification->firstParameter == backButtonId)
        g_menuFrame->RequestMenuChange(new CVXUIMainMenu);

    return InterfaceDialog::HandleEvent(event);
}
