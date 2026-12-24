#pragma once
#include "stl/list.h"
#include "base/Geometry.h"
#include "game/CommandRegistry.h"
#include "game/ObjectSelection.h"
#include "game/PlayerState.h"
#include "game/ScriptClass.h"
#include "game/UserCommand.h"
#include "resource/PersistStream.h"
#include "ui/CommandInterface.h"
#include "ui/Dialog.h"
#include "ui/InterfaceCommand.h"
#include "ui/InterfaceWindow.h"
#include "world/MapObject.h"

class CVXCmdUI;
class CVXCmdUser;
class CVXInterfaceWnd;
class CVXMapObj;
class CVXPersistStream;
class CVXScriptObj;
class CVXUIEmptySelectionMenu;
class CommandDefinition;
class InterfaceDialog;
class ObjectSelection;
class OneTimeCommandRegistry;
class PlayerSelection;
class PlayerState;
class Point32;
class Rect16;
class ScriptClassDefinition;
class ScriptStack;
class UserInput;

#pragma pack(push, 2)
// Provides a common overridable callback and lifetime interface for application subsystems.
class ApplicationCallback
{
public:
    virtual ~ApplicationCallback() {}
    virtual int HandleEvent(void* event);
};

// Polymorphic input controller owning selection state, current action, placement preview, and interface controls.
class UserInput : public ApplicationCallback
{
public:
    virtual ~UserInput();
    virtual int HandleEvent(void* event);
    virtual void HandleMapInputMessage(unsigned int message, unsigned int packedPoint, unsigned int argument);
    virtual void HandleZoomMapInputMessage(unsigned int message, Point32* position, unsigned short* targetId);
    UserInput();
    void InitializeInterface();
    void InitializeForPlayer(PlayerState* player);
    void Persist(CVXPersistStream* stream);
    void SetCatapultPlacementPreviewEnabled(int enabled);
    bool HasPlacementPreview();
    void UpdateCatapultPlacementPreview();
    int IsCatapultBuildActionActive();
    void SetInputEnabled(int enabled, int secondaryEnabled);
    unsigned int IsSecondaryInputEnabled();
    void ClearZoomMapSelectionSlots();
    void CommitPendingSelection();
    void ClearSelection(int immediate);
    void UpdateSelection(int immediate);
    void CommitPendingSelectionAndSendCommand(unsigned char number);
    bool SelectShortcutGroup(unsigned int groupIndex, int preserveSelection);
    CVXScriptObj* PickSelectableScriptObject(const Point32* screenPoint);
    void BuildSimilarUnitSelection();
    void SelectLocalPlayerUnit(int direction);
    void AddToSelection(CVXScriptObj* object, int updateArgument);
    void RemoveFromSelection(CVXScriptObj* object, int updateArgument);
    void ClearSelection(unsigned int updateArgument);
    ScriptClassDefinition* GetSelectionDisplayClass();
    unsigned int ReadSelectionCaptionEventToken();
    ObjectSelection* GetSelection();
    int IsObjectSelected(const unsigned short* objectId);
    void SynchronizeSelectionCommands();
    void RebuildPlayerSelection();
    void RebuildAvailableActions();
    void RemoveObjectFromSelection(CVXMapObj* object);
    void UpdateCommandHint(unsigned int x, unsigned int y, CVXScriptObj* target, unsigned int flags);
    void UpdateCommandTargetAndHint(unsigned int argument);
    void UpdateCommandModifiers();
    void IssueCommandAtCursor();
    void IssueDefaultCommandAt(Point32* position, unsigned short* targetId);
    void IssuePendingCommandAt(Point32* position, unsigned short* targetId);
    void ResetRegisteredCommandFromArgument(const CommandDefinition* command);
    bool CanIssueUICommand(const CommandDefinition* command);
    void SetPendingCommand(CVXCmdUser* command);
    void CreateInterfaceBars(Rect16 interfaceBounds, Rect16 commandBounds, const char* interfaceData, const char* commandData);
    void DestroyInterfaceWindows();
    void ScheduleInterfaceBarsShow();
    void ScheduleInterfaceBarsHide();
    void UpdateInterfaceBars();
    void HandleKeyEvent(int message, unsigned int keyData, unsigned int payload);
    void SubmitNextTickControllerEvent();
    void SubmitCurrentTickControllerEvent();
    unsigned int AreInterfaceBarsVisible()
    {
        return interfaceBarsVisible;
    }
    CVXCmdUI*& GetSelectedActionCommand()
    {
        return currentAction;
    }
    Point32& GetMapCursorPosition()
    {
        return placementPosition;
    }
    CVXCmdUI* GetSelectedActionCommand() const
    {
        return currentAction;
    }
    const Point32& GetMapCursorPosition() const
    {
        return placementPosition;
    }
    unsigned int IsInputEnabled()
    {
        return inputEnabled;
    }
    CVXScriptObj* GetFirstSelectedObject()
    {
        return currentSelection.GetFirstObject();
    }
    int CanControlSelection()
    {
        return currentSelection.CanControl();
    }
    int GetSelectionCount()
    {
        return currentSelection.GetObjectCount();
    }

    int selectionRefreshPending;
    int actionRefreshState;
    int zoomMapInputActive;
    int previewHidden;
    int mapInputActive;
    unsigned char reserved[4];   // allocated by the original, never read or written
    Point32 projectedCursorPosition;
    Point32 placementPosition;
    Point32 projectedDragStart;
    Point32 mapDragStart;
    CVXScriptObj* commandTarget;
    int interfaceShowDelay;
    int interfaceHideDelay;
    int interfaceBarsVisible;
    unsigned int inputEnabled;
    int secondaryInputEnabled;
    int draggingSelection;
    InterfaceDialog* gameMenu;
    OneTimeCommandRegistry oneTimeCommands;
    CVXMapObj* placementPreview;
    ObjectSelection pendingSelection;
    ObjectSelection pendingSelectionAdditions;
    PlayerSelection sentSelection;
    ObjectSelection currentSelection;
    CVXCmdUser* pendingCommand;
    CVXCmdUI* currentAction;
    stl::list<unsigned int> availableActions;
    ScriptClassDefinition* selectedClass;
    CVXInterfaceWnd* interfaceBar;
    CVXInterfaceWnd* commandBar;
    CVXUIEmptySelectionMenu* emptySelectionMenu;
};

// A self-targeted input controller notification with matching dispatch timestamps.
struct ControllerEvent
{

    unsigned short sourceKind;
    UserInput* source;
    unsigned short targetKind;
    UserInput* target;
    unsigned int notificationCode;
    unsigned int firstArgument;
    unsigned int secondArgument;
    unsigned int firstStamp;
    unsigned int secondStamp;
    unsigned int sequence;
};
#pragma pack(pop)

void InvokeKeyboardInputRefresh();
int Script_ViewSlot(ScriptStack& stack);
int Script_GetMouseXY(ScriptStack& stack);

extern int g_lastSelectionRefreshArgument;
extern const char kGaulEmptySelectionMenuFile[30];
extern const char kCarthaginianEmptySelectionMenuFile[34];
extern const char kIberianEmptySelectionMenuFile[32];
extern const char kRomanEmptySelectionMenuFile[30];
extern const char kGaulInfoBarFile[33];
extern const char kGaulCommandBarFile[26];
extern const char kGaulCommandBarImageDirectory[16];
extern const char kIberianInfoBarFile[35];
extern const char kIberianCommandBarFile[32];
extern const char kIberianCommandBarImageDirectory[22];
extern const char kCarthaginianInfoBarFile[37];
extern const char kCarthaginianCommandBarFile[34];
extern const char kCarthaginianCommandBarImageDirectory[24];
extern const char kRomanInfoBarFile[33];
extern const char kRomanCommandBarFile[30];
extern const char kRomanCommandBarImageDirectory[20];
extern const char g_catapultBuildActionName[14];
extern int g_lastSelectionRefreshSelection;
