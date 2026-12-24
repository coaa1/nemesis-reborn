#pragma once
#include "stl/list.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Object.h"
#include "game/CommandRegistry.h"
#include "ui/InterfaceWindow.h"
#include "ui/Window.h"

class CWindow;
class CommandDefinition;

#pragma pack(push, 2)
class CVXCmdInterface : public CVXInterfaceWnd, virtual public CObject
{
public:
    virtual ~CVXCmdInterface();
    virtual int HandleEvent(void* event);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual int Initialize();
    virtual void SetControlsDisabled(int disabled);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXCmdInterface(CWindow* parentWindow, stl::list<unsigned int>* availableCommands, const char* optionalFile);
    void ResetCommandSlots(unsigned int slotCount);
    void RebuildCommandControls();
    void ActivateCommandSlot(int index);
    void ActivateCommandByHotkey(int key);

    unsigned int commandControlCount;
    stl::vector<CWindow*> commandControls;
    stl::vector<CommandDefinition*> commandDefinitions;
    int commandControlState;
    stl::list<unsigned int>* availableCommandIds;
};

class CVXUIEmptySelectionMenu : public CVXInterfaceWnd, virtual public CObject
{
public:
    virtual int HandleEvent(void* event);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual int Initialize();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXUIEmptySelectionMenu(CWindow* parent, const char* filename);
};
#pragma pack(pop)

bool CheckUICommandAvailability(const CommandDefinition* command, stl::string* failureText);
bool CheckUICommandConditions(CommandDefinition* commandDefinition, stl::string* failureText);
bool ReadGameplayHelpText(const char* key, stl::string* output);

extern const char* const kCVXCmdInterfaceClassName;
extern const char* g_cVXUIEmptySelectionMenuClassName;
