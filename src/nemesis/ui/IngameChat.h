#pragma once
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Geometry.h"
#include "ui/Dialog.h"

class ChatDialogState;
class IngameChatWindow;
class InterfaceDialog;
class Rect16;

#pragma pack(push, 2)
class IngameChatWindow : public InterfaceDialog
{
public:
    virtual ~IngameChatWindow();
    virtual int HandleEvent(void* event);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    IngameChatWindow(int includeMapPosition);
    void SendMessage();
    void Close();
};

// Saved chat recipient selections, dialog bounds, validity flag, and root bounds.
class ChatDialogState
{
public:
    void SaveFromDialog(InterfaceDialog* dialog);

    unsigned int recipientMode;
    unsigned int recipientIndex;
    Rect16 windowBounds;
    int hasSavedState;
    Rect16 rootBounds;
};
#pragma pack(pop)

int InitializeChatHistory();
void DestroyChatHistory();
void InitializeChatDialogState();
void ChatDialogStateExitNoOp();
unsigned int ReleaseChatResources();

extern unsigned char g_chatHistoryDestructionFlags;
extern ChatDialogState g_chatDialogState;
extern unsigned int g_savedChatPlayerComboIndex;
extern Rect16 g_savedChatDialogBounds;
extern int g_hasSavedChatDialogState;
extern short g_savedChatParentLeft;
extern short g_savedChatParentTop;
extern short g_savedChatParentRight;
extern short g_savedChatParentBottom;
extern stl::vector<stl::string> g_chatHistory;
extern stl::string* g_chatHistoryEntriesEnd;
extern stl::string* g_chatHistoryStorageEnd;
extern IngameChatWindow* g_ingameChatWindow;
extern int g_chatHistoryIndex;
extern int g_chatIncludeMapPosition;
