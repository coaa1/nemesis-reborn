#pragma once
#include "base/Object.h"
#include "game/GameOptions.h"
#include "ui/Dialog.h"

class CVXUIOptions;
class GameOptions;

#pragma pack(push, 2)
class CVXUIOptions : public InterfaceDialog, virtual public CObject
{
public:
    virtual ~CVXUIOptions();
    virtual int HandleEvent(void* event);
    virtual int Initialize();
    virtual void LoadLayout();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXUIOptions(int mode);
    void UpdateControls();
    void ApplyControlSettings(int updateCombo);

    GameOptions initialOptions;
    int mode;
};
#pragma pack(pop)

int ShowOptionsDialog(unsigned int mode);

extern const char* g_cUIScrollClassName;
extern const char* g_cVXUIOptionsClassName;
extern int g_notesWindowBlocksControllerEvents;
extern GameOptions g_options;
extern CVXUIOptions* g_optionsDialog;
