// The options menu: a "Windowed" box beside the resolution, and the resolution kept apart from the original game's setting.
#include "ui/OptionsDialog.h"

#include "base/Geometry.h"
#include "editor/ObjectProperties.h"
#include "game/GameOptions.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/PlayerProfile.h"
#include "platform/CRuntime.h"
#include "resource/IndexedHandlePool.h"
#include "resource/IniConfiguration.h"
#include "resource/TemplatePropertyReader.h"
#include "ui/Button.h"
#include "ui/ComboBox.h"
#include "ui/Dialog.h"
#include "ui/Menu.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ScrollControl.h"
#include "ui/Window.h"

#include "menus.h"

void applyDisplay(GameOptions* options, bool windowed);

namespace
{
const unsigned int ResolutionControl = 0x1004;
const unsigned int WindowedControl = 0x1030;
const unsigned int OkControl = 0x1002;              // in the main menu, and in a game
const unsigned int CancelControl = 0x1003;
const unsigned int InGameOkControl = 0x1005;
const unsigned int InGameCancelControl = 0x1006;

const unsigned int ButtonNotification = 0x12345604;
const unsigned int ComboNotification = 0x1a000004;
const unsigned int ScrollNotification = 0x23432301;
const unsigned int ScrollFinishedNotification = 0x23432303;

const unsigned int LoadingFlag = 0x1000;
const unsigned int VisibleFlag = 0x2;
const unsigned int SettingsSectionIndexSize = 0x20;
const unsigned int SettingsEntryIndexSize = 0x80;
const unsigned int DialogSectionIndexSize = 100;
const unsigned int DialogEntryIndexSize = 1000;

const unsigned int OptionButtons[] = {0x101b, 0x1007, 0x1008, 0x100b, 0x1010, 0x1011, 0x1015, 0x1016};
int GameOptions::* const ButtonOptions[] = {
    &GameOptions::reverseSpeakers, &GameOptions::noObjectAnimations, &GameOptions::noWaterAnimation, &GameOptions::music,
    &GameOptions::soundFX, &GameOptions::natureSounds, &GameOptions::speech, &GameOptions::conversations};
const unsigned int OptionScrolls[] = {0x101d, 0x101e, 0x1013, 0x100f, 0x1018};
int GameOptions::* const ScrollOptions[] = {
    &GameOptions::gameSpeed, &GameOptions::scrollSpeed, &GameOptions::soundVolume, &GameOptions::musicVolume,
    &GameOptions::speechVolume};

CUIButton* FindButton(CVXUIOptions* dialog, unsigned int id)
{
    return static_cast<CUIButton*>(dialog->FindChildOfClass(id, g_cUIButtonClassName));
}

CUIScroll* FindScroll(CVXUIOptions* dialog, unsigned int id)
{
    return static_cast<CUIScroll*>(dialog->FindChildOfClass(id, g_cUIScrollClassName));
}

CVXUIPlayerComboBox* FindResolution(CVXUIOptions* dialog)
{
    return static_cast<CVXUIPlayerComboBox*>(dialog->FindChildOfClass(ResolutionControl, g_itemSelectionComboClassName));
}

// Adds the "Windowed" box to the menu's layout.
void AddWindowedBox(IniConfiguration* layout)
{
    static const char Objects[] = "GameOptions Objects";
    unsigned int last = 0;                                      // later objects are drawn over earlier ones: add ours at the end
    for (unsigned int object = layout->FindSectionResultWord(Objects); object;
         object = ReadOptionalRecordLeadingWord(reinterpret_cast<const IniRecord*>(object)))
        last = object;
    IniEntry* after = reinterpret_cast<IniEntry*>(last);
    layout->InsertEntry(Objects, "WindowedText", "", 0, after);
    layout->InsertEntry(Objects, "WindowedCheck", "", 0, after);
    layout->SetString("WindowedCheck", "Template", "%TmplIni%,CheckButton");
    layout->SetString("WindowedCheck", "RectWH", "712,237,18,18");
    layout->SetString("WindowedCheck", "Id", "0x1030");
    layout->SetString("WindowedText", "Template", "%TmplIni%, StaticText");
    layout->SetString("WindowedText", "RectWH", "733,236,90,20");
    layout->SetString("WindowedText", "Text", "Windowed");
}

void SaveOptions(const GameOptions& options, IniConfiguration* settings)
{
    struct Saved { const char* key; int GameOptions::* option; };
    static const Saved Options[] = {
        {"ReverseSpeakers", &GameOptions::reverseSpeakers}, {"NoObjectAnimations", &GameOptions::noObjectAnimations},
        {"NoWaterAnimation", &GameOptions::noWaterAnimation}, {"Music", &GameOptions::music}, {"SoundFX", &GameOptions::soundFX},
        {"NatureSounds", &GameOptions::natureSounds}, {"Speech", &GameOptions::speech}, {"Conversations", &GameOptions::conversations},
        {"GameSpeed", &GameOptions::gameSpeed}, {"ScrollSpeed", &GameOptions::scrollSpeed}, {"SoundVolume", &GameOptions::soundVolume},
        {"MusicVolume", &GameOptions::musicVolume}, {"SpeechVolume", &GameOptions::speechVolume}};
    for (int i = 0; i < 13; ++i)
        settings->SetInteger("Options", Options[i].key, options.*Options[i].option);
}
}

// Fills a dialog from its .ini file. The dialog's section has the file's name unless another is given.
const char* InterfaceDialog::LoadFromFile(const char* path, const char* name, const char* paramsName, unsigned int flags)
{
    ModifyFlags(0, LoadingFlag, 1);
    if (!path || !*path)
        return g_invalidCompressionArgumentError;
    char ownName[40], ownParamsName[48];
    if (!name) {
        const char* fileName = path;
        for (const char* p = path; *p; ++p)
            if (*p == '/')
                fileName = p + 1;
        int n = 0;
        for (; fileName[n] && fileName[n] != '.' && n < 39; ++n)
            ownName[n] = fileName[n];
        ownName[n] = 0;
        name = ownName;
    }
    if (!paramsName) {
        int n = 0;
        for (; name[n] && n < 32; ++n)
            ownParamsName[n] = name[n];
        for (const char* p = " Params"; (ownParamsName[n++] = *p++) != 0;) {}
        paramsName = ownParamsName;
    }
    IniFile loader(DialogSectionIndexSize, DialogEntryIndexSize, g_memoryPointerPool, 0);
    const char* error = loader.LoadFromFile(path);
    if (!error) {
        if (!_stricmp(name, "gameoptions"))
            AddWindowedBox(loader.GetConfiguration());
        TemplatePropertyReader properties(&loader, paramsName, name);
        error = LoadFromProperties(&properties, flags);
        properties.ReleaseResources();
    }
    return error;
}

// Shows the options in the controls. The dialog has just been put in the middle of the screen; the main menu's is smaller.
void CVXUIOptions::UpdateControls()
{
    if (menus::open) {
        short dx = short((menus::WIDTH - display::screen.width) / 2), dy = short((menus::HEIGHT - display::screen.height) / 2);
        Rect16 moved;
        moved.left = short(bounds[0] + dx);
        moved.top = short(bounds[1] + dy);
        moved.right = short(bounds[2] + dx);
        moved.bottom = short(bounds[3] + dy);
        CUIDialog::SetBounds(&moved, 1, 1);
    }
    FindResolution(this)->SetSelectedIndex(initialOptions.resolutionIndex, 1);
    for (int i = 0; i < 8; ++i)
        FindButton(this, OptionButtons[i])->SetValue(initialOptions.*ButtonOptions[i] != 0, 1);
    if (CUIButton* box = FindButton(this, WindowedControl))
        box->SetValue(display::windowed, 1);
    for (int i = 0; i < 5; ++i) {
        CUIScroll* scroll = FindScroll(this, OptionScrolls[i]);
        scroll->SetRange(1, 100, 10, 1, 0);
        scroll->SetValue(initialOptions.*ScrollOptions[i], 1);
    }
}

// Takes the options from the controls.
void CVXUIOptions::ApplyControlSettings(int updateCombo)
{
    if (updateCombo)
        initialOptions.resolutionIndex = FindResolution(this)->GetSelectedIndex();
    for (int i = 0; i < 8; ++i)
        initialOptions.*ButtonOptions[i] = FindButton(this, OptionButtons[i])->value == 1;
    for (int i = 0; i < 5; ++i)
        initialOptions.*ScrollOptions[i] = FindScroll(this, OptionScrolls[i])->value;
    ApplySoundOptions(&initialOptions);
}

int CVXUIOptions::HandleEvent(void* event)
{
    WindowEvent* notification = static_cast<WindowEvent*>(event);
    const unsigned int code = notification->notificationCode;
    unsigned int id = code == ButtonNotification || code == ComboNotification ? notification->source->GetId() : 0;
    if (code == ButtonNotification && (id == OkControl || id == InGameOkControl || id == CancelControl || id == InGameCancelControl)) {
        bool ok = id == OkControl || id == InGameOkControl;
        CUIButton* box = FindButton(this, WindowedControl);
        bool windowed = box ? box->value == 1 : display::windowed;
        if (ok)
            ModifyFlags(0, VisibleFlag, 0);
        ApplyControlSettings(0);
        if (ok && windowed != display::windowed)
            applyDisplay(&initialOptions, windowed);
        else
            ApplyOptions(ok ? &initialOptions : &g_options);         // the options shown, or back to those in force
        Close(0);
        return 0;
    }
    if (code == ButtonNotification || code == ComboNotification || (code >= ScrollNotification && code <= ScrollFinishedNotification))
        ApplyControlSettings(code == ComboNotification && id == ResolutionControl);
    return InterfaceDialog::HandleEvent(event);
}

// Saves the options. The resolution there is a place in the original's list of four, and it fails on any other number: that one is
// left as it was, and ours is in Display.ini.
void GameOptions::Save()
{
    if (IniFile* menuSettings = g_menuFrame ? g_menuFrame->settings : 0) {          // the menu keeps the file open
        SaveOptions(*this, menuSettings->GetConfiguration());
        return;
    }
    IniFile settings(SettingsSectionIndexSize, SettingsEntryIndexSize, g_memoryPointerPool, 0);
    settings.LoadFromFile("Settings.ini");
    SaveOptions(*this, settings.GetConfiguration());
    settings.GetConfiguration()->SaveToFile("Settings.ini");
}
