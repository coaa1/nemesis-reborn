#include "ui/ProfileMenu.h"

#include "app/GameSession.h"
#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/StringUtilities.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ObjectProperties.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/PlayerProfile.h"
#include "game/ScriptEnvironment.h"
#include "graphics/VXImage.h"
#include "ui/Dialog.h"
#include "ui/Frame.h"
#include "ui/List.h"
#include "ui/MainMenu.h"
#include "ui/Menu.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ScriptInterface.h"
#include "ui/TextControl.h"
#include "ui/Window.h"

#include "stl/string.h"

namespace
{
enum ProfileStatisticRow
{
    RankRow,
    SinglePlayerGamesRow,
    MultiplayerGamesRow,
    GameTimeRow,
    LunchRow,
    FavoriteNationRow,
    FavoriteUnitRow,
    ResourcesSpentRow,
    DinnerRow,
    UnitsEliminatedRow,
    UnitsLostRow,
    RitualHealthSpentRow,
    MostExperiencedUnitRow,
    MaximumUnitCountRow,
    ProfileStatisticRowCount
};

enum ProfileRace
{
    UnknownProfileRace = -1,
    GaulProfileRace,
    RomanProfileRace,
    CarthaginianProfileRace,
    IberianProfileRace,
    RandomProfileRace
};

const unsigned int ProfileListControlId = 0x1015;
const unsigned int AllListItems = static_cast<unsigned int>(-1);
const __int64 MillisecondsPerHour = 3600000;

const char* GetProfileRaceKey(int race)
{
    switch (race)
    {
    case GaulProfileRace: return "Gaul";
    case RomanProfileRace: return "Roman";
    case CarthaginianProfileRace: return "Carthaginian";
    case IberianProfileRace: return "Iberian";
    case RandomProfileRace: return "random";
    case UnknownProfileRace: return "unknown";
    default: return nullptr;
    }
}

const unsigned int StatisticValueCapacity = 512;

enum ProfileControlId
{
    renameProfileButton = 0x1002,
    deleteProfileButton = 0x1003,
    selectProfileButton = 0x1004,
    profileTitle = 0x1011,
    profileList = 0x1015,
    profileStatisticsList = 0x1017,
    profileEditorFrame = 0x1100,
    profileNameEditor = 0x1101,
    profileMenuBack = 0x2010,
    optionalMenuButton = 0xca10
};

const unsigned int visibleControlFlag = 2;
const unsigned int profileButtonFlag = 0x200;
const unsigned int profileNameCapacity = 256;
const int profileNameInset = 4;
const unsigned int pointerPressed = 0x111;
const unsigned int dialogPointerPressed = 0x8111;

Point16 ProfileItemCenter(const Rect16& bounds)
{
    Point16 center;
    center.x = static_cast<short>((static_cast<int>(bounds.left) + bounds.right) / 2);
    center.y = static_cast<short>((static_cast<int>(bounds.top) + bounds.bottom) / 2);
    return center;
}

void ShiftProfileEditorBounds(Rect16& bounds, int distance)
{
    bounds.left = static_cast<short>(bounds.left + distance);
    bounds.right = static_cast<short>(bounds.right + distance);
}

void TrimProfileName(char* text)
{
    char* first = text;
    while (*first == ' ')
        ++first;
    unsigned int length = strlen(first);
    memmove(text, first, length + 1);
    while (length && text[length - 1] == ' ')
        text[--length] = '\0';
}

enum
{
    profileDetailsId = 0x1011,
    profileListId = 0x1015,
    profileNameEditorId = 0x1101,
    createProfileId = 0x1001,
    renameProfileId = 0x1002,
    deleteProfileId = 0x1003,
    selectProfileId = 0x1004
};

enum ProfileNotification
{
    profileNameCommitNotification = 0x02babde7,
    profileNameAlternateCommitNotification = 0x02babde4,
    profileNameCancelNotification = 0x02babde5,
    profileSelectionChangedNotification = 0x0e,
    profileCommandNotification = 0x12345604,
    profileActivationNotification = 0x10
};

void ActivateSelectedProfile(CVXUIProfile& menu)
{
    menu.CommitProfileNameEdit();
    if (menu.selectedProfileIndex < 0)
        return;

    g_currentProfile = menu.profileManager->DetachProfile(menu.selectedProfileIndex);
    g_menuFrame->RequestMenuChange(new CVXUIMainMenu());
}

constexpr unsigned int ProfileKeyMessage = 0x8201;
}

const char* CVXUIProfile::GetClassName()
{
    return g_cVXUIProfileClassName;
}

void* CVXUIProfile::CastTo(const char* className)
{
    if (className == g_cVXUIProfileClassName)
    {
        return this;
    }
    return CVXUIMenu::CastTo(className);
}

void InitializeProfileStatisticLabelKeys()
{
    new (&g_profileStatisticLabelKeys[RankRow]) stl::string(g_profileRankLabelText);
    new (&g_profileStatisticLabelKeys[SinglePlayerGamesRow]) stl::string(g_profileSinglePlayerGamesLabelText);
    new (&g_profileStatisticLabelKeys[MultiplayerGamesRow]) stl::string(g_profileMultiplayerGamesLabelText);
    new (&g_profileStatisticLabelKeys[GameTimeRow]) stl::string("Game time");
    new (&g_profileStatisticLabelKeys[LunchRow]) stl::string("OUT FOR LUNCH");
    new (&g_profileStatisticLabelKeys[FavoriteNationRow]) stl::string("Favorite nation");
    new (&g_profileStatisticLabelKeys[FavoriteUnitRow]) stl::string("Favorite unit");
    new (&g_profileStatisticLabelKeys[ResourcesSpentRow]) stl::string("Resources spent");
    new (&g_profileStatisticLabelKeys[DinnerRow]) stl::string("OUT FOR DINNER");
    new (&g_profileStatisticLabelKeys[UnitsEliminatedRow]) stl::string("Units eliminated");
    new (&g_profileStatisticLabelKeys[UnitsLostRow]) stl::string("Units lost");
    new (&g_profileStatisticLabelKeys[RitualHealthSpentRow]) stl::string("Health spent for rituals");
    new (&g_profileStatisticLabelKeys[MostExperiencedUnitRow]) stl::string("Most experienced unit");
    new (&g_profileStatisticLabelKeys[MaximumUnitCountRow]) stl::string("Maximum number of units");
    atexit(DestroyProfileStatisticLabelKeys);
}

void DestroyProfileStatisticLabelKeys()
{
    for (unsigned int remaining = ProfileStatisticRowCount; remaining != 0; --remaining)
    {
        g_profileStatisticLabelKeys[remaining - 1].~string();
    }
}

void InitializeProfileStatisticLabels()
{
    for (unsigned int index = 0; index < ProfileStatisticRowCount; ++index)
    {
        new (&g_profileStatisticLabels[index]) stl::string();
    }
    atexit(DestroyProfileStatisticLabels);
}

void DestroyProfileStatisticLabels()
{
    for (unsigned int remaining = ProfileStatisticRowCount; remaining != 0; --remaining)
    {
        g_profileStatisticLabels[remaining - 1].~string();
    }
}

void LocalizeProfileStatisticLabels()
{
    for (int row = 0; row < ProfileStatisticRowCount; ++row)
    {
        stl::string& label = g_profileStatisticLabels[row];
        label = g_gameLocalization->TranslateNoteText(g_profileStatisticLabelKeys[row], g_profileStatisticTranslationSuffix);

        const unsigned int bufferSize = label.size() + StatisticValueCapacity;
        if (g_profileStatisticRowBuffers[row])
        {
            delete[] g_profileStatisticRowBuffers[row];
            g_profileStatisticRowBuffers[row] = nullptr;
        }
        g_profileStatisticRowBuffers[row] = new char[bufferSize];
    }
}

void FreeProfileStatisticRowBuffers()
{
    for (unsigned int index = 0; index < ProfileStatisticRowCount; ++index)
    {
        if (g_profileStatisticRowBuffers[index])
        {
            delete[] g_profileStatisticRowBuffers[index];
            g_profileStatisticRowBuffers[index] = nullptr;
        }
    }
}

void CVXUIProfile::PopulateProfileList()
{
    CUISList* list = static_cast<CUISList*>(FindChildOfClass(ProfileListControlId, g_cUISListClassName));
    if (!list)
    {
        return;
    }
    list->RemoveItems(0, AllListItems, 1);
    for (PlayerProfile* profile : profileManager->profiles)
    {
        char* name = AllocateStringCopy(profile->name.c_str());
        list->InsertItem(name, nullptr, 0, 0, list->itemCount, 1);
    }
    RefreshSelectedProfile();
}

// Compiler gap: not proven equal to the original (different: 10 of 80 trials agree. First difference: original: return ; rebuilt: still running (a loop the original does not have, such as clearing a buffer it l). The game runs the original machine code for this function.
void PopulateProfileStatistics(CUISList* list, CUITextW* titleControl, PlayerProfile* profile)
{
    if (!list)
    {
        return;
    }
    list->RemoveItems(0, AllListItems, 1);
    if (!profile)
    {
        if (titleControl)
        {
            titleControl->SetText(kEmptyTextLiteral, 1);
        }
        return;
    }
    if (titleControl)
    {
        titleControl->SetText(profile->name.c_str(), 1);
    }

    stl::string favoriteUnit(kEmptyTextLiteral);
    unsigned int favoriteCount = 0;
    profile->GetFavorite(&favoriteUnit, &favoriteCount);

    stl::string raceName;
    const PlayerProfileStatistics& statistics = profile->statistics;
    const char* raceKey = GetProfileRaceKey(statistics.favoriteRace);
    if (raceKey)
    {
        raceName = g_gameLocalization->TranslateNoteText(raceKey, "race");
    }

    unsigned int matchCount = statistics.singlePlayerGames + statistics.multiplayerGames;
    if (matchCount < 1)
    {
        matchCount = 1;
    }
    const __int64 rating = statistics.totalScoreMultipliers / static_cast<__int64>(matchCount);
    {
        stl::string militaryRating = g_gameLocalization->TranslateNoteText("military rating", kEmptyTextLiteral);
        const char* ratingLabel = GetTranslatedStringData(militaryRating);
        const char* rankName = GetTranslatedStringData(statistics.rankName);
        const char* caption = GetTranslatedStringData(g_profileStatisticLabels[RankRow]);
        sprintf(g_profileStatisticRowBuffers[RankRow], "%s: %.50s (%s %I64d)", caption, rankName,
            ratingLabel, rating);
    }
    list->InsertItem(g_profileStatisticRowBuffers[RankRow], 0, 0, 0, AllListItems, 1);

    if (statistics.singlePlayerGames)
    {
        stl::string won = g_gameLocalization->TranslateNoteText("won", kEmptyTextLiteral);
        sprintf(g_profileStatisticRowBuffers[SinglePlayerGamesRow], "%s: %u (%d%% %s)",
            g_profileStatisticLabels[SinglePlayerGamesRow].c_str(), statistics.singlePlayerGames,
            statistics.singlePlayerWinPercent, won.c_str());
    }
    else
    {
        sprintf(g_profileStatisticRowBuffers[SinglePlayerGamesRow], "%s: %u",
            g_profileStatisticLabels[SinglePlayerGamesRow].c_str(), 0);
    }
    list->InsertItem(g_profileStatisticRowBuffers[SinglePlayerGamesRow], 0, 0, 0, AllListItems, 1);
    if (statistics.multiplayerGames)
    {
        stl::string won = g_gameLocalization->TranslateNoteText("won", kEmptyTextLiteral);
        sprintf(g_profileStatisticRowBuffers[MultiplayerGamesRow], "%s: %u (%d%% %s)",
            g_profileStatisticLabels[MultiplayerGamesRow].c_str(), statistics.multiplayerGames,
            statistics.multiplayerWinPercent, won.c_str());
    }
    else
    {
        sprintf(g_profileStatisticRowBuffers[MultiplayerGamesRow], "%s: %u",
            g_profileStatisticLabels[MultiplayerGamesRow].c_str(), 0);
    }
    list->InsertItem(g_profileStatisticRowBuffers[MultiplayerGamesRow], 0, 0, 0, AllListItems, 1);

    {
        stl::string hours = g_gameLocalization->TranslateNoteText("hours", g_profileStatisticTranslationSuffix);
        const __int64 elapsedHours = static_cast<__int64>(statistics.totalDuration) / MillisecondsPerHour;
        sprintf(g_profileStatisticRowBuffers[GameTimeRow], "%s: %I64d %s",
            g_profileStatisticLabels[GameTimeRow].c_str(), elapsedHours, hours.c_str());
    }
    list->InsertItem(g_profileStatisticRowBuffers[GameTimeRow], 0, 0, 0, AllListItems, 1);

    if (statistics.favoriteRace != UnknownProfileRace)
    {
        sprintf(g_profileStatisticRowBuffers[FavoriteNationRow], "%s: %.50s (%d%%)",
            g_profileStatisticLabels[FavoriteNationRow].c_str(), raceName.c_str(), statistics.favoriteRacePercent);
    }
    else
    {
        sprintf(g_profileStatisticRowBuffers[FavoriteNationRow], "%s: %.50s",
            g_profileStatisticLabels[FavoriteNationRow].c_str(), raceName.c_str());
    }
    list->InsertItem(g_profileStatisticRowBuffers[FavoriteNationRow], 0, 0, 0, AllListItems, 1);

    if (!favoriteUnit.empty())
    {
        stl::string translatedUnit = g_gameLocalization->TranslateNoteText(favoriteUnit, kEmptyTextLiteral);
        sprintf(g_profileStatisticRowBuffers[FavoriteUnitRow], "%s: %.50s",
            g_profileStatisticLabels[FavoriteUnitRow].c_str(), translatedUnit.c_str());
    }
    else
    {
        stl::string unknownUnit = g_gameLocalization->TranslateNoteText("unknown", "favorite unit");
        sprintf(g_profileStatisticRowBuffers[FavoriteUnitRow], "%s: %.50s",
            g_profileStatisticLabels[FavoriteUnitRow].c_str(), unknownUnit.c_str());
    }
    list->InsertItem(g_profileStatisticRowBuffers[FavoriteUnitRow], 0, 0, 0, AllListItems, 1);

    {
        stl::string food = g_gameLocalization->TranslateNoteText("food", "short form");
        stl::string gold = g_gameLocalization->TranslateNoteText("gold", kEmptyTextLiteral);
        const char* goldLabel = GetTranslatedStringData(gold);
        const char* caption = GetTranslatedStringData(g_profileStatisticLabels[ResourcesSpentRow]);
        sprintf(g_profileStatisticRowBuffers[ResourcesSpentRow], "%s: %I64d %s, %I64d %s",
            caption, statistics.totalGoldUsed, goldLabel, statistics.totalFoodUsed, food.c_str());
    }
    list->InsertItem(g_profileStatisticRowBuffers[ResourcesSpentRow], 0, 0, 0, AllListItems, 1);

    sprintf(g_profileStatisticRowBuffers[UnitsEliminatedRow], "%s: %I64d",
        g_profileStatisticLabels[UnitsEliminatedRow].c_str(), statistics.totalUnitsKilled);
    list->InsertItem(g_profileStatisticRowBuffers[UnitsEliminatedRow], 0, 0, 0, AllListItems, 1);
    sprintf(g_profileStatisticRowBuffers[UnitsLostRow], "%s: %I64d",
        g_profileStatisticLabels[UnitsLostRow].c_str(), statistics.totalUnitsLost);
    list->InsertItem(g_profileStatisticRowBuffers[UnitsLostRow], 0, 0, 0, AllListItems, 1);
    sprintf(g_profileStatisticRowBuffers[RitualHealthSpentRow], "%s: %I64d",
        g_profileStatisticLabels[RitualHealthSpentRow].c_str(), statistics.totalHealthSacrificed);
    list->InsertItem(g_profileStatisticRowBuffers[RitualHealthSpentRow], 0, 0, 0, AllListItems, 1);

    if (!statistics.secondaryLabel.empty())
    {
        stl::string level = g_gameLocalization->TranslateNoteText("Level", "maxlevel");
        const char* levelLabel = GetTranslatedStringData(level);
        stl::string unit = g_gameLocalization->TranslateNoteText(statistics.secondaryLabel, kEmptyTextLiteral);
        const char* unitLabel = GetTranslatedStringData(unit);
        const char* caption = GetTranslatedStringData(g_profileStatisticLabels[MostExperiencedUnitRow]);
        sprintf(g_profileStatisticRowBuffers[MostExperiencedUnitRow], "%s: %.50s (%s %lu)",
            caption, unitLabel, levelLabel, statistics.highestLevel);
    }
    else
    {
        stl::string unknownUnit = g_gameLocalization->TranslateNoteText("Unknown", "maxunits");
        sprintf(g_profileStatisticRowBuffers[MostExperiencedUnitRow], "%s: %s",
            g_profileStatisticLabels[MostExperiencedUnitRow].c_str(), unknownUnit.c_str());
    }
    list->InsertItem(g_profileStatisticRowBuffers[MostExperiencedUnitRow], 0, 0, 0, AllListItems, 1);

    sprintf(g_profileStatisticRowBuffers[MaximumUnitCountRow], "%s: %d",
        g_profileStatisticLabels[MaximumUnitCountRow].c_str(), statistics.maximumUnits);
    list->InsertItem(g_profileStatisticRowBuffers[MaximumUnitCountRow], 0, 0, 0, AllListItems, 1);
}

void CVXUIProfile::RefreshSelectedProfile()
{
    auto* list = static_cast<CUISList*>(FindChildOfClass(profileList, g_cUISListClassName));
    if (!list)
        return;

    selectedProfileIndex = list->FindFirstSelectedItem();
    auto* statisticsList = static_cast<CUISList*>(FindChildOfClass(profileStatisticsList, g_cUISListClassName));
    auto* title = static_cast<CUITextW*>(FindChildOfClass(profileTitle, g_cUITextWClassName));
    PlayerProfile* profile = selectedProfileIndex < 0 ? nullptr : profileManager->GetProfile(selectedProfileIndex);
    PopulateProfileStatistics(statisticsList, title, profile);
    auto* back = static_cast<CVXUIMenuBack*>(FindChildOfClass(profileMenuBack, g_cvxUIMenuBackClassName));
    back->LayoutFlankingControls();
    if (selectedProfileIndex >= 0)
        return;

    auto* button = static_cast<CWindow*>(FindChildOfClass(renameProfileButton, g_cUIButtonClassName));
    if (button)
        button->ModifyFlags(0, profileButtonFlag, 1);
    button = static_cast<CWindow*>(FindChildOfClass(deleteProfileButton, g_cUIButtonClassName));
    if (button)
    {
        if (list->itemCount <= 1)
            button->ModifyFlags(profileButtonFlag, 0, 1);
        else
            button->ModifyFlags(0, profileButtonFlag, 1);
    }
    button = static_cast<CWindow*>(FindChildOfClass(selectProfileButton, g_cUIButtonClassName));
    if (button)
        button->ModifyFlags(0, profileButtonFlag, 1);
}

const char* CVXUIProfile::LoadMenu()
{
    profileManager->LoadProfiles();
    const char* error = InterfaceDialog::LoadFromFile("menuini/profile.ini", nullptr, nullptr,
        reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
    if (error)
        return error;

    CUITextW* details = static_cast<CUITextW*>(FindChildOfClass(profileDetailsId, g_cUITextWClassName));
    details->SetText(kEmptyTextLiteral, 1);
    PopulateProfileList();

    CUISList* list = static_cast<CUISList*>(FindChildOfClass(profileListId, g_cUISListClassName));
    int selectedIndex = profileManager->FindProfile(g_currentProfile->name.c_str());
    list->SelectOnlyItem(selectedIndex == -1 ? 0 : selectedIndex, 1, 1);
    RefreshSelectedProfile();
    return nullptr;
}

CVXUIProfile::CVXUIProfile()
    : CVXUIMenu(), profileManager(new ProfileManager), previousFocusWindow(nullptr), selectedProfileIndex(-1)
{
}

CVXUIProfile::~CVXUIProfile()
{
    static_cast<CDesktop*>(g_uiRootWindow)->SetMouseCapture(nullptr);
    if (profileManager)
    {
        delete profileManager;
        profileManager = nullptr;
    }
    static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(previousFocusWindow);
    SaveDefaultProfileSelection(g_currentProfile);
}

void CVXUIProfile::BeginProfileNameEdit()
{
    auto* list = static_cast<CUISList*>(FindChildOfClass(profileList, g_cUISListClassName));
    unsigned int selected = list->FindFirstSelectedItem();
    Rect16 itemBounds;
    list->GetItemBounds(selected, &itemBounds);
    auto* editor = static_cast<CUITextW*>(FindChildOfClass(profileNameEditor, g_cUITextWClassName));
    editor->characterFilter = const_cast<unsigned short*>(kProfileTextControlWordSequence);
    Rect16 controlBounds;
    editor->GetBounds(&controlBounds);
    Point16 targetCenter = ProfileItemCenter(itemBounds);
    controlBounds.CenterOnPoint16(&targetCenter);
    int horizontalShift = itemBounds.left - controlBounds.left + profileNameInset;
    ShiftProfileEditorBounds(controlBounds, horizontalShift);
    editor->SetBounds(&controlBounds, 1, 0);
    editor->ModifyFlags(visibleControlFlag, 0, 1);
    selected = list->FindFirstSelectedItem();
    editor->SetText(list->items[selected].text, 1);
    editor->SelectAll();
    static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(editor);

    auto* frame = static_cast<CWindow*>(FindChildOfClass(profileEditorFrame, g_cuiFrameClassName));
    frame->GetBounds(&controlBounds);
    targetCenter = ProfileItemCenter(itemBounds);
    Point16 frameCenter;
    controlBounds.GetCenter(&frameCenter);
    controlBounds.Translate(static_cast<short>(targetCenter.x - frameCenter.x),
        static_cast<short>(targetCenter.y - frameCenter.y));
    ShiftProfileEditorBounds(controlBounds, horizontalShift);
    frame->SetBounds(&controlBounds, 1, 0);
    frame->ModifyFlags(visibleControlFlag, 0, 1);
    selected = list->FindFirstSelectedItem();
    strcpy(list->items[selected].text, kEmptyTextLiteral);
    auto* button = static_cast<CWindow*>(FindChildOfClass(deleteProfileButton, g_cUIButtonClassName));
    button->ModifyFlags(profileButtonFlag, 0, 1);
}

bool CVXUIProfile::EndProfileNameEdit(char* buffer)
{
    auto* editor = static_cast<CUITextW*>(FindChildOfClass(profileNameEditor, g_cUITextWClassName));
    if (!editor->HasFlags(visibleControlFlag))
        return false;
    if (buffer)
    {
        editor->CopyText(buffer, profileNameCapacity);
        TrimProfileName(buffer);
    }
    editor->ModifyFlags(0, visibleControlFlag, 1);
    auto* frame = static_cast<CWindow*>(FindChildOfClass(profileEditorFrame, g_cuiFrameClassName));
    frame->ModifyFlags(0, visibleControlFlag, 1);
    auto* button = static_cast<CWindow*>(FindChildOfClass(deleteProfileButton, g_cUIButtonClassName));
    button->ModifyFlags(0, profileButtonFlag, 1);
    auto* list = static_cast<CWindow*>(FindChildOfClass(profileList, g_cUISListClassName));
    static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(list);
    return true;
}

bool CVXUIProfile::CommitProfileNameEdit()
{
    char name[profileNameCapacity];
    if (!EndProfileNameEdit(name))
        return false;
    unsigned int index = profileManager->profiles.size() - 1;
    if (name[0])
    {
        if (static_cast<unsigned int>(selectedProfileIndex) < profileManager->profiles.size())
        {
            index = selectedProfileIndex;
            profileManager->RenameProfile(selectedProfileIndex, name);
        }
        else
        {
            ++index;
            profileManager->CreateProfile(name);
        }
    }
    PopulateProfileList();
    auto* list = static_cast<CUISList*>(FindChildOfClass(profileList, g_cUISListClassName));
    list->SetItemSelected(index, 1, 1, 1);
    RefreshSelectedProfile();
    return true;
}

int CVXUIProfile::HandleEvent(void* event)
{
    WindowEvent* notification = static_cast<WindowEvent*>(event);
    if ((notification->notificationCode == profileNameCommitNotification &&
         notification->source->GetId() == profileNameEditorId) ||
        (notification->notificationCode == profileNameAlternateCommitNotification &&
         notification->source->GetId() == profileNameEditorId))
    {
        CommitProfileNameEdit();
        return 0;
    }

    if (notification->notificationCode == profileNameCancelNotification &&
        notification->source->GetId() == profileNameEditorId)
    {
        EndProfileNameEdit(nullptr);
        PopulateProfileList();
        RefreshSelectedProfile();
        return 0;
    }

    if (notification->notificationCode == profileSelectionChangedNotification &&
        notification->source->GetId() == profileListId)
    {
        CommitProfileNameEdit();
        RefreshSelectedProfile();
        return 0;
    }

    if (notification->notificationCode == profileCommandNotification)
    {
        switch (notification->source->GetId())
        {
        case createProfileId:
        {
            CommitProfileNameEdit();
            CUISList* list = static_cast<CUISList*>(FindChildOfClass(profileListId, g_cUISListClassName));
            unsigned int insertionIndex = list->itemCount;
            char* name = AllocateStringCopy(kEmptyTextLiteral);
            list->InsertItem(name, nullptr, 0, 0, insertionIndex, 1);
            list->SelectOnlyItem(list->itemCount - 1, 0, 1);
            list->EnsureItemVisible(list->FindFirstSelectedItem(), 0, 1);
            RefreshSelectedProfile();
            BeginProfileNameEdit();
            return 0;
        }

        case renameProfileId:
            CommitProfileNameEdit();
            BeginProfileNameEdit();
            return 0;

        case deleteProfileId:
        {
            CommitProfileNameEdit();
            int profileCount = static_cast<int>(profileManager->profiles.size());
            int selectedIndex = selectedProfileIndex;
            int nextSelection = selectedIndex == profileCount - 1 ? selectedIndex - 1 : selectedIndex;
            profileManager->DeleteProfile(selectedIndex);
            PopulateProfileList();

            CUISList* list = static_cast<CUISList*>(FindChildOfClass(profileListId, g_cUISListClassName));
            list->SelectOnlyItem(nextSelection, 0, 1);
            RefreshSelectedProfile();
            return 0;
        }

        case selectProfileId:
            ActivateSelectedProfile(*this);
            return 0;
        }
    }

    if (notification->notificationCode == profileActivationNotification)
    {
        ActivateSelectedProfile(*this);
        return 0;
    }

    return InterfaceDialog::HandleEvent(event);
}

int CVXUIProfile::Initialize()
{
    const int status = InterfaceDialog::Initialize();
    previousFocusWindow = static_cast<CDesktop*>(g_uiRootWindow)->GetFocus();
    auto* list = static_cast<CUISList*>(FindChildOfClass(profileList, g_cUISListClassName));
    list->destroyItemCallback = ReleaseAllocatedValue;
    static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(list);
    auto* button = static_cast<CWindow*>(FindChildOfClass(optionalMenuButton, g_cUIButtonClassName));
    if (button && g_menuButtonFlagOverrideEnabled)
        button->ModifyFlags(0, visibleControlFlag, 1);
    return status;
}

void CVXUIProfile::HandleInputMessage(unsigned int message, unsigned int argument)
{
    if (message != pointerPressed && message != dialogPointerPressed)
        return;
    auto* editor = static_cast<CUITextW*>(FindChildOfClass(profileNameEditor, g_cUITextWClassName));
    const auto* position = reinterpret_cast<const Point16*>(argument);
    if (position->x < editor->bounds[0] || position->x > editor->bounds[2] ||
        position->y < editor->bounds[1] || position->y > editor->bounds[3])
        CommitProfileNameEdit();
}

void CVXUIProfile::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    const unsigned short keyCode = static_cast<unsigned short>(key);
    if (message != ProfileKeyMessage || (keyCode != VK_RETURN && keyCode != VK_ESCAPE))
    {
        return;
    }
    if (CommitProfileNameEdit() || selectedProfileIndex < 0)
    {
        return;
    }

    g_currentProfile = profileManager->DetachProfile(selectedProfileIndex);
    g_menuFrame->RequestMenuChange(new CVXUIMainMenu());
}
