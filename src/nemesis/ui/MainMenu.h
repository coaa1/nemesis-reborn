#pragma once
#include "base/Object.h"
#include "ui/AdventureMenu.h"
#include "ui/LoadGameDialog.h"
#include "ui/Menu.h"

class LoadGameDialog;
class MenuHelpLinksXmlReader;

#pragma pack(push, 2)
class CVXUIMainMenu : public CVXUIMenu, virtual public CObject
{
public:
    virtual ~CVXUIMainMenu();
    virtual int HandleEvent(void* event);
    virtual int Initialize();
    virtual const char* LoadMenu();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXUIMainMenu();
    void ShowNextTip();

    LoadGameDialog* loadGameDialog;
    MenuHelpLinksXmlReader* tips;
    int LastTip;
    bool allTipsShown;
    unsigned char alignment;   // alignment byte of the original's 2-byte packing
};
#pragma pack(pop)

extern const char* g_cVXUIMainMenuClassName;
extern char g_singleplayerMap[];
extern char* g_comparisonReferenceStringEnd;
