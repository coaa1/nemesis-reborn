#pragma once
#include "stl/algorithm.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Object.h"
#include "game/GameSettings.h"
#include "graphics/Bitmap.h"
#include "resource/XmlParser.h"
#include "ui/Menu.h"

class CBitmap;
class CUISList;
struct ListEntry;
class TVXBasicGameSettings;
class XmlTagHandler;

#pragma pack(push, 2)
class CVXUIAdventureMenu : public CVXUIMenu, virtual public CObject
{
public:
    virtual int HandleEvent(void* event);
    virtual int Initialize();
    virtual const char* LoadMenu();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXUIAdventureMenu();
    const char* PopulateAdventureList();
    const char* UpdateAdventureDescription();
    int OnAdventureOptionChanged();
    const char* AcceptSelectedAdventure();
};

// Collects menu text and tooltip links while parsing XML.
class MenuHelpLinksXmlReader : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    MenuHelpLinksXmlReader() : XmlTagHandler(), entries()
    {
    }

    stl::vector<stl::pair<stl::string, stl::string> > entries;
};

// An adventure list row owning its title, archive name, and optional loaded settings.
struct AdventureMenuListItem
{

    char* text;
    CBitmap* image;
    unsigned char flags;
    unsigned char stateExtension;
    char* archiveName;
    TVXBasicGameSettings* settings;
};
#pragma pack(pop)

void ReleaseAdventureListItemResources(CUISList* list, ListEntry* item);

extern const char* g_cVXUIAdventureMenuClassName;
extern CUISList* g_listPopulationTarget;
