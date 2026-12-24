#pragma once
#include "platform/CRuntime.h"
#include "ui/List.h"
#include "ui/PropertyDialog.h"

class CBrowser;
class CUIAdvBrowseable;
class CUISList;

#pragma pack(push, 2)
class PlayerPropertiesDialog : public UpdatingPropertyDialog
{
public:
    virtual int HandleEvent(void* event);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual int Initialize();
    virtual void HandlePropertyNotification(const char* notification);
    virtual void Refresh();
    virtual int ApplyChanges();
    PlayerPropertiesDialog(unsigned int parentWindow, unsigned int browseableToken, unsigned int playerId);
    void PopulateAIProfiles(CUISList* list);
    void UpdateControlAvailability();

    int playerId;
    int colorIndex;
    int startX;
    int startY;
    unsigned int playerColor;
    unsigned char reserved[4];   // allocated by the original, never read or written
    char aiProfileLabels[256][128];
};

class PlayerPropertiesEntry : public CUIAdvBrowseable
{
public:
    virtual ~PlayerPropertiesEntry();
    virtual void CreatePropertyDialog();
    PlayerPropertiesEntry(const char* displayName, int playerIndex)
        : CUIAdvBrowseable(displayName, "EditorIni/AdvPlayer.ini", nullptr, 1), playerIndex(playerIndex)
    {
        char objectName[64];
        sprintf(objectName, "Player %d", playerIndex);
        ReplaceStoredText(objectName);
    }

    int playerIndex;
};
#pragma pack(pop)

void AddPlayersEditorMenu(CBrowser* browser);
