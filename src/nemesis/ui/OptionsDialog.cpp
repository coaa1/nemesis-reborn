#include "ui/OptionsDialog.h"

#include "app/GameSession.h"
#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/StandardContainers.h"
#include "base/StringUtilities.h"
#include "editor/ObjectProperties.h"
#include "game/GameOptions.h"
#include "game/MultiplayerGame.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptAI.h"
#include "platform/DisplayResolution.h"
#include "ui/BasicGame.h"
#include "ui/Button.h"
#include "ui/ComboBox.h"
#include "ui/Dialog.h"
#include "ui/GameFileDialog.h"
#include "ui/MapViewportWindow.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ScriptInterface.h"
#include "ui/ScrollControl.h"
#include "ui/SelectionController.h"
#include "ui/Window.h"
#include "world/MapResourceData.h"

namespace
{
enum OptionControlId
{
    resolutionControl = 0x1004,
    reverseSpeakersControl = 0x101b,
    objectAnimationsControl = 0x1007,
    waterAnimationControl = 0x1008,
    musicControl = 0x100b,
    soundEffectsControl = 0x1010,
    natureSoundsControl = 0x1011,
    speechControl = 0x1015,
    conversationsControl = 0x1016,
    gameSpeedControl = 0x101d,
    scrollSpeedControl = 0x101e,
    soundVolumeControl = 0x1013,
    musicVolumeControl = 0x100f,
    speechVolumeControl = 0x1018,
    cancelControl = 0x1002,
    acceptControl = 0x1003,
    inGameCancelControl = 0x1005,
    inGameAcceptControl = 0x1006
};

enum OptionNotification
{
    buttonNotification = 0x12345604,
    comboNotification = 0x1a000004,
    scrollNotification = 0x23432301,
    scrollTrackingNotification = 0x23432302,
    scrollFinishedNotification = 0x23432303
};

const unsigned int optionButtonIds[] =
{
    reverseSpeakersControl, objectAnimationsControl, waterAnimationControl, musicControl,
    soundEffectsControl, natureSoundsControl, speechControl, conversationsControl
};

const unsigned int optionScrollIds[] =
{
    gameSpeedControl, scrollSpeedControl, soundVolumeControl, musicVolumeControl, speechVolumeControl
};

int GameOptions::* const buttonOptions[] =
{
    &GameOptions::reverseSpeakers, &GameOptions::noObjectAnimations, &GameOptions::noWaterAnimation,
    &GameOptions::music, &GameOptions::soundFX, &GameOptions::natureSounds,
    &GameOptions::speech, &GameOptions::conversations
};

int GameOptions::* const scrollOptions[] =
{
    &GameOptions::gameSpeed, &GameOptions::scrollSpeed, &GameOptions::soundVolume,
    &GameOptions::musicVolume, &GameOptions::speechVolume
};

struct OptionControls
{
    CVXUIPlayerComboBox* resolution;
    CUIButton* buttons[8];
    CUIScroll* scrolls[5];

    explicit OptionControls(CVXUIOptions& dialog)
    {
        resolution = static_cast<CVXUIPlayerComboBox*>(
            dialog.FindChildOfClass(resolutionControl, g_itemSelectionComboClassName));
        for (unsigned int index = 0; index < 8; ++index)
            buttons[index] = static_cast<CUIButton*>(
                dialog.FindChildOfClass(optionButtonIds[index], g_cUIButtonClassName));
        for (unsigned int index = 0; index < 5; ++index)
            scrolls[index] = static_cast<CUIScroll*>(
                dialog.FindChildOfClass(optionScrollIds[index], g_cUIScrollClassName));
    }
};

enum OptionsControlId
{
    gameSpeedMinimumLabelId = 0x2001,
    gameSpeedMaximumLabelId = 0x2002,
    scrollSpeedMinimumLabelId = 0x3001,
    scrollSpeedMaximumLabelId = 0x3002,
    firstMenuOnlyControlId = 0x1005,
    secondMenuOnlyControlId = 0x1006,
    firstGameOnlyControlId = 0x1002,
    secondGameOnlyControlId = 0x1003,
    gameSpeedControlId = 0x101d,
    scrollSpeedControlId = 0x101e,
    dialogFrameId = 0x2000,
    firstPanelId = 0x4001,
    secondPanelId = 0x4002,
    adjacentTextControlId = 0x75ee,
    adjacentTextParentId = 0x75ef
};

enum OptionsWindowFlags
{
    controlVisibleFlag = 0x2,
    controlDisabledFlag = 0x200,
    optionsDialogFlag = 0x400
};

const int modeWithoutGameSuspension = 1;
const int defaultGameSpeed = 14;
const int defaultPercentage = 50;
const int unspecifiedResolution = -1;
const unsigned int unspecifiedGameSpeed = 0xffffffff;
const unsigned int positioningArgument = 0x1007f;
const short menuDialogVerticalOffset = 62;
const short firstPanelHeightReduction = 45;
const short remainingPanelHeightReduction = 125;

CWindow* FindOptionsControl(CUIDialog& dialog, unsigned int controlId)
{
    return static_cast<CWindow*>(dialog.FindChildOfClass(controlId, g_uiControlClassName));
}

void HideOptionsControl(CWindow* control)
{
    control->ModifyFlags(controlDisabledFlag, controlVisibleFlag, 1);
}

void HideOptionsSlider(CUIDialog& dialog, unsigned int sliderId, unsigned int minimumLabelId,
    unsigned int maximumLabelId)
{
    CWindow* slider = FindOptionsControl(dialog, sliderId);
    CWindow* minimumLabel = FindOptionsControl(dialog, minimumLabelId);
    CWindow* maximumLabel = FindOptionsControl(dialog, maximumLabelId);
    HideOptionsControl(slider);
    HideOptionsControl(minimumLabel);
    HideOptionsControl(maximumLabel);
}

void ReduceOptionsPanelHeight(CUIDialog& dialog, unsigned int panelId, short reduction)
{
    CWindow* panel = FindOptionsControl(dialog, panelId);
    Rect16 panelBounds;
    panel->GetBounds(&panelBounds);
    panelBounds.bottom -= reduction;
    panel->SetBounds(&panelBounds, 1, 0);
}

void OffsetOptionsBounds(Rect16& bounds, short deltaX, short deltaY)
{
    bounds.left += deltaX;
    bounds.right += deltaX;
    bounds.top += deltaY;
    bounds.bottom += deltaY;
}

Point16 GetDisplayCenter()
{
    unsigned short width;
    unsigned short height;
    unsigned short pixelFormat;
    g_keyboardInput->GetDisplayModeDimensionsAndPixelFormat(
        g_keyboardInput->GetCurrentDisplayMode(), &width, &height, &pixelFormat);
    Point16 center;
    center.x = static_cast<short>(width) / 2;
    center.y = static_cast<short>(height) / 2;
    return center;
}
}

const char* CVXUIOptions::GetClassName()
{
    return g_cVXUIOptionsClassName;
}

void* CVXUIOptions::CastTo(const char* className)
{
    if (className == g_cVXUIOptionsClassName)
        return this;
    return CUIDialog::CastTo(className);
}

// Compiler gap: not proven equal to the original (different: 203 of 269 trials agree. First difference: call #26: the local passed by address starts with 0x420007 in the original, 0x40007 in the rebuilt). The game runs the original machine code for this function.
CVXUIOptions::CVXUIOptions(int mode)
    : InterfaceDialog(g_uiRootWindow),
      initialOptions{0, 0, 0, 1, 1, 1, 1, 1, defaultGameSpeed, defaultPercentage,
          defaultPercentage, defaultPercentage, defaultPercentage, unspecifiedResolution},
      mode(mode)
{
    if (mode != modeWithoutGameSuspension && g_game && !IsMultiplayerSession())
    {
        g_game->OnPlayerJoined(0);
        g_game->VisitDirtyRegionMask();
        ++g_gameSuspensionCount;
    }

    g_notesWindowBlocksControllerEvents = 1;
    static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(this);
    InterfaceDialog::LoadFromFile("menuini/gameoptions.ini", nullptr, nullptr, kSharedDialogArgumentBlock);
    ModifyFlags(optionsDialogFlag, 0, 1);
    CVXUIOptions::Initialize();

    CWindow* frame = static_cast<CWindow*>(FindChildOfClass(dialogFrameId, g_cWindowClassName));
    Rect16 frameBounds;
    frame->GetBounds(&frameBounds);
    Point16 displayCenter = GetDisplayCenter();
    short offsetX = displayCenter.x - (frameBounds.left + frameBounds.right) / 2;
    short offsetY = displayCenter.y - (frameBounds.top + frameBounds.bottom) / 2;

    Rect16 dialogBounds;
    CWindow::GetBounds(&dialogBounds);
    OffsetOptionsBounds(dialogBounds, offsetX, offsetY);
    if (!g_game)
        OffsetOptionsBounds(dialogBounds, 0, menuDialogVerticalOffset);
    CUIDialog::SetBounds(&dialogBounds, 1, 1);
    PositionNamedControlsBesideDialogText(this, positioningArgument, adjacentTextControlId, adjacentTextParentId);

    RefreshOptionsFromRuntime();
    initialOptions = g_options;
    UpdateControls();

    if (g_game)
    {
        CWindow* gameSpeedScroll = static_cast<CWindow*>(FindChildOfClass(gameSpeedControlId, g_cUIScrollClassName));
        if (g_editableGameSettings->gameSpeed != unspecifiedGameSpeed)
            gameSpeedScroll->ModifyFlags(controlDisabledFlag, 0, 1);

        CWindow* firstMenuOnlyControl = FindOptionsControl(*this, firstMenuOnlyControlId);
        CWindow* secondMenuOnlyControl = FindOptionsControl(*this, secondMenuOnlyControlId);
        delete firstMenuOnlyControl;
        delete secondMenuOnlyControl;
        return;
    }

    HideOptionsSlider(*this, gameSpeedControlId, gameSpeedMinimumLabelId, gameSpeedMaximumLabelId);
    HideOptionsSlider(*this, scrollSpeedControlId, scrollSpeedMinimumLabelId, scrollSpeedMaximumLabelId);
    ReduceOptionsPanelHeight(*this, firstPanelId, firstPanelHeightReduction);

    CWindow* firstGameOnlyControl = FindOptionsControl(*this, firstGameOnlyControlId);
    CWindow* secondGameOnlyControl = FindOptionsControl(*this, secondGameOnlyControlId);
    HideOptionsControl(firstGameOnlyControl);
    HideOptionsControl(secondGameOnlyControl);
    ReduceOptionsPanelHeight(*this, secondPanelId, remainingPanelHeightReduction);
    ReduceOptionsPanelHeight(*this, dialogFrameId, remainingPanelHeightReduction);
    InterfaceDialog::Initialize();
}

CVXUIOptions::~CVXUIOptions()
{
    if (g_game && !IsMultiplayerSession())
    {
        if (--g_gameSuspensionCount == 0)
            g_game->OnPlayerLeft(0);
        else
            g_game->Resume();
    }

    g_options.Save();
    g_notesWindowBlocksControllerEvents = 0;
    if (mode >= 2 && mode <= 3 && g_userInput)
        SubmitControllerStateEventUnlessSuppressed();
    if (g_mapViewport)
        static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(g_mapViewport);
}

int CVXUIOptions::Initialize()
{
    char text[64];
    LoadAvailableResolutions();
    int initializationResult = InterfaceDialog::Initialize();
    CUIComboBox* resolution = static_cast<CUIComboBox*>(
        FindChildOfClass(resolutionControl, g_itemSelectionComboClassName));
    resolution->listControl->destroyItemCallback = ReleaseAllocatedValue;
    unsigned int index = 0;
    if (g_displayResolutionsEnd - g_displayResolutionsBegin != 0)
    {
        do
        {
            sprintf(text, "%d x %d",
                g_displayResolutionsBegin[index].width, g_displayResolutionsBegin[index].height);
            char* itemText = AllocateStringCopy(text);
            resolution->listControl->InsertItem(itemText, nullptr, 0, 0, -1, 1);
            ++index;
        } while (index < static_cast<unsigned int>(g_displayResolutionsEnd - g_displayResolutionsBegin));
    }
    UpdateControls();
    return initializationResult;
}

void CVXUIOptions::LoadLayout()
{
    InterfaceDialog::LoadFromFile("menuini/gameoptions.ini", nullptr, nullptr,
        reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
}

int CVXUIOptions::HandleEvent(void* event)
{
    WindowEvent& notification = *static_cast<WindowEvent*>(event);
    switch (notification.notificationCode)
    {
    case buttonNotification:
        switch (notification.source->GetId())
        {
        case cancelControl:
        case inGameCancelControl:
            ModifyFlags(0, 2, 0);
            ApplyControlSettings(0);
            ApplyOptions(&initialOptions);
            Close(0);
            return 0;
        case acceptControl:
        case inGameAcceptControl:
            ApplyControlSettings(0);
            ApplyOptions(&g_options);
            Close(0);
            return 0;
        }
        ApplyControlSettings(0);
        break;
    case comboNotification:
        ApplyControlSettings(notification.source->GetId() == resolutionControl);
        break;
    case scrollNotification:
    case scrollTrackingNotification:
    case scrollFinishedNotification:
        ApplyControlSettings(0);
        break;
    }
    return InterfaceDialog::HandleEvent(event);
}

int ShowOptionsDialog(unsigned int mode)
{
    g_optionsDialog = new CVXUIOptions(mode);
    return 0;
}

void CVXUIOptions::UpdateControls()
{
    OptionControls controls(*this);
    controls.resolution->SetSelectedIndex(initialOptions.resolutionIndex, 1);
    for (unsigned int index = 0; index < 8; ++index)
        controls.buttons[index]->SetValue(initialOptions.*buttonOptions[index] != 0, 1);
    for (unsigned int index = 0; index < 5; ++index)
    {
        controls.scrolls[index]->SetRange(1, 100, 10, 1, 0);
        controls.scrolls[index]->SetValue(initialOptions.*scrollOptions[index], 1);
    }
}

void CVXUIOptions::ApplyControlSettings(int updateCombo)
{
    OptionControls controls(*this);
    if (updateCombo)
        initialOptions.resolutionIndex = controls.resolution->GetSelectedIndex();
    for (unsigned int index = 0; index < 8; ++index)
        initialOptions.*buttonOptions[index] = controls.buttons[index]->value == 1;
    for (unsigned int index = 0; index < 5; ++index)
        initialOptions.*scrollOptions[index] = controls.scrolls[index]->value;
    ApplySoundOptions(&initialOptions);
}
