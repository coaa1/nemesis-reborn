#pragma once
#include "network/GameShell.h"
#include "ui/Dialog.h"
#include "ui/Window.h"

class CNGameShell;
class CWindow;
class InterfaceDialog;

#pragma pack(push, 2)
class MultiplayerChatDialog : public InterfaceDialog
{
public:
    virtual ~MultiplayerChatDialog();
    virtual int HandleEvent(void* event);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual int Initialize();
    void AppendChatMessage(const char* message, unsigned char force);
    MultiplayerChatDialog(CWindow* parent, CNGameShell* shell) : InterfaceDialog(parent), networkShell(shell)
    {
    }

    CNGameShell* networkShell;
};
#pragma pack(pop)
