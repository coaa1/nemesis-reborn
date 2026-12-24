#pragma once
#include "stl/map.h"
#include "stl/string.h"
#include "editor/MinimapLabelEditor.h"
#include "game/Transportation.h"
#include "graphics/Bitmap.h"
#include "graphics/Image.h"
#include "ui/Button.h"
#include "ui/PropertyDialog.h"

class CBitmap;
class CBitmapImage;
class CUIAdvBrowseable;
class CUIImgButton;
class CUISList;
class GameMapsPropertyDialog;
class MinimapLabelEditor;
class Point16;
class UpdatingPropertyDialog;

#pragma pack(push, 2)
class GameMapsPropertyDialog : public UpdatingPropertyDialog
{
public:
    virtual ~GameMapsPropertyDialog();
    virtual int HandleEvent(void* event);
    virtual void HandlePropertyNotification(const char* notification);
    virtual void Refresh();
    virtual void ReloadMaps();
    GameMapsPropertyDialog(unsigned int idPrefix, unsigned int context, CUIAdvBrowseable* owner);
    void Destroy();
    const char* RefreshMapList();
    void SelectMap(unsigned int index);
    GameMapsPropertyDialog(unsigned int idPrefix, int context, int owner)
        : GameMapsPropertyDialog(idPrefix, static_cast<unsigned int>(context),
            reinterpret_cast<CUIAdvBrowseable*>(owner))
    {
    }
    static stl::string* GetInnMapFolder(stl::string* result, stl::string prefix)
    {
        return new (result) stl::string(::GetInnMapFolder(prefix));
    }

    unsigned int controlIdPrefix;
    stl::map<stl::string, stl::string> mapNames;
    CBitmap* mapMarkerImage;
};

class AdventurePropertiesEntry : public CUIAdvBrowseable
{
public:
    virtual ~AdventurePropertiesEntry();
    virtual void CreatePropertyDialog();
    AdventurePropertiesEntry();
};

class GamePropertiesDialog : public UpdatingPropertyDialog
{
public:
    virtual ~GamePropertiesDialog();
    virtual int HandleEvent(void* event);
    virtual int Initialize();
    virtual void HandlePropertyNotification(const char* notification);
    virtual void Refresh();
    virtual int ApplyChanges();
    GamePropertiesDialog(unsigned int context, CUIAdvBrowseable* owner)
        : UpdatingPropertyDialog(context, owner, 500)
    {
        const unsigned int labelControlIdBase = 0x02000000;
        labelEditor = new MinimapLabelEditor(labelControlIdBase, this);
    }

    MinimapLabelEditor* labelEditor;
};

class AdventureSettingsDialog : public GameMapsPropertyDialog
{
public:
    virtual ~AdventureSettingsDialog();
    virtual int HandleEvent(void* event);
    virtual int Initialize();
    virtual void HandlePropertyNotification(const char* notification);
    virtual void Refresh();
    virtual int ApplyChanges();
    virtual void ReloadMaps();
    AdventureSettingsDialog(unsigned int context, CUIAdvBrowseable* owner)
        : GameMapsPropertyDialog(2, context, owner), globalMapImage(nullptr), globalMapButton(nullptr)
    {
    }

    CBitmapImage* globalMapImage;
    CUIImgButton* globalMapButton;
};
#pragma pack(pop)

void DrawMapListItem(CUISList* list, int index, void* renderer, void* bounds);
void MeasureMapListItem(CUISList* list, int index, Point16* size);

extern unsigned int g_savedPropertyBrowserPath;
