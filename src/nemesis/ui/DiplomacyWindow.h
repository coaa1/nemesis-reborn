#pragma once
#include "ui/Dialog.h"

class DiplomacyWindow;

#pragma pack(push, 2)
class DiplomacyWindow : public InterfaceDialog
{
public:
    virtual ~DiplomacyWindow();
    virtual int HandleEvent(void* event);
    DiplomacyWindow();
    void UpdateIncomingDiplomacyButtons();
    void InitializePlayerRows();
    void ApplyDiplomacyChanges();

    int playerIds[7];
    int playerCount;
};
#pragma pack(pop)

void OpenDiplomacyWindow();
void RefreshDiplomacyWindow();

extern DiplomacyWindow* g_diplomacyWindow;
