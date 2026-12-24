#pragma once
#include "app/GameSpyIntegration.h"
#include "base/Object.h"
#include "network/GameSpyService.h"
#include "ui/Menu.h"

class CUIGameSpyServerList;
class CVXUIMenu;
class GameSpyServerBrowser;

#pragma pack(push, 2)
class CUIGameSpyServerList : public CVXUIMenu, virtual public CObject
{
public:
    virtual ~CUIGameSpyServerList();
    virtual int HandleEvent(void* event);
    virtual int Initialize();
    virtual const char* LoadMenu();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    void RefreshServerList();
    void ShowServerDetails(int selection);
    CUIGameSpyServerList() : CVXUIMenu(), gameSpyService(AcquireGameSpyService())
    {
        CreateGameSpyQueryResponder();
    }

    GameSpyServerBrowser* gameSpyService;
    unsigned char reserved[4];   // allocated by the original, never read or written
};
#pragma pack(pop)

CUIGameSpyServerList* CreateGameSpyServerList();

extern const char* const kGameSpyServerListClassNamePointer;
extern unsigned int g_gameSpyServiceReferenceCount;
extern GameSpyServerBrowser* g_gameSpyService;
extern unsigned char g_serverListInitializationSeen;
