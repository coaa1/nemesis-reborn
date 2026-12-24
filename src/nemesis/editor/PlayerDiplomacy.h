#pragma once
#include "base/TextParsing.h"
#include "platform/CRuntime.h"
#include "ui/PropertyDialog.h"

class CBrowser;
class CUIAdvBrowseable;
struct IniColor;
class PlayerDiplomacyBrowseable;
class UpdatingPropertyDialog;

#pragma pack(push, 2)
class PlayerDiplomacyBrowseable : public CUIAdvBrowseable
{
public:
    virtual ~PlayerDiplomacyBrowseable();
    virtual void CreatePropertyDialog();
    PlayerDiplomacyBrowseable(const char* label, int index, CUIAdvBrowseable* category)
        : CUIAdvBrowseable(label, "EditorIni/AdvDiplomacy.ini", nullptr, 1),
          playerIndex(index), parent(category)
    {
        char sectionName[64];
        sprintf(sectionName, "Player %d", index);
        ReplaceStoredText(sectionName);
    }

    int playerIndex;
    CUIAdvBrowseable* parent;
};

class PlayerDiplomacyDialog : public UpdatingPropertyDialog
{
public:
    virtual int HandleEvent(void* event);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual int Initialize();
    virtual void HandlePropertyNotification(const char* notification);
    virtual void Refresh();
    virtual int ApplyChanges();
    void RefreshRelationsForPlayer(int playerIndex);
    PlayerDiplomacyDialog(int context, PlayerDiplomacyBrowseable* owner, int index)
        : UpdatingPropertyDialog(context, reinterpret_cast<int>(owner), 500),
          selectedPlayer(index), selectedColor(-1)
    {
    }

    int selectedPlayer;
    int selectedColor;
};
#pragma pack(pop)

void PopulatePlayerDiplomacyBrowser(CBrowser* container);

extern IniColor g_playerColors[13];
