#include "ui/AdventureMenu.h"

#include "app/GameSession.h"
#include "base/Memory.h"
#include "base/StringUtilities.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ConversationEditor.h"
#include "editor/ObjectProperties.h"
#include "editor/SettlementProperties.h"
#include "game/GameSettings.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptObjectLists.h"
#include "graphics/VXImage.h"
#include "platform/DirectoryEnumerator.h"
#include "resource/HPFileSystem.h"
#include "resource/NativeFile.h"
#include "resource/Persistent.h"
#include "resource/XmlParser.h"
#include "ui/ComboBox.h"
#include "ui/Dialog.h"
#include "ui/List.h"
#include "ui/MainMenu.h"
#include "ui/Menu.h"
#include "ui/MultiplayerLobby.h"
#include "ui/OptionsDialog.h"
#include "ui/ProfileMenu.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "world/MapResourceData.h"

#include "stl/algorithm.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
bool IsAttribute(const XmlElement& element, unsigned int index, const char* name)
{
    return index < element.attributeCount && _stricmp(element.attributes[index].name, name) == 0;
}

enum
{
    adventureListId = 0x1001,
    adventureDifficultyId = 0x1003,
    acceptAdventureId = 0x1005,
    cancelAdventureId = 0x1006,
    menuOverrideButtonId = 0xca10,
    disabledWindowFlag = 2,
    selectionChangedNotification = 0x0e,
    itemActivatedNotification = 0x10,
    buttonPressedNotification = 0x12345604,
    comboSelectionChangedNotification = 0x1a000004
};

stl::string WithoutExtension(const char* filename)
{
    stl::string name(filename);
    stl::string::size_type dot = name.rfind('.');
    if (dot != stl::string::npos)
        name.erase(dot);
    return name;
}

struct AdventureListEntry
{
    const char* title;
    char* archiveName;
};

bool AdventureTitleLess(const AdventureListEntry& left, const AdventureListEntry& right)
{
    return stricmp(left.title, right.title) < 0;
}

enum
{
    AdvancedOptionsButton = 0xca10,
    DifficultyControl = 0x1003,
    AdventureListControl = 0x1001,
    DisabledWindowFlag = 2,
    EasyDifficulty = 0,
    NormalDifficulty = 1,
    HardDifficulty = 2,
    DifficultyCount = 3,
    AppendItem = -1
};

__declspec(noinline) static char* CopyTranslatedDifficulty(const stl::string& translated)
{
    return AllocateStringCopy(GetTranslatedStringData(translated));
}

// Settings of every kind are destroyed through their shared persistent base.
struct LoadedAdventureSettings : virtual public CVXPersistent
{
    virtual void* Clone() = 0;
};

enum AdventureMenuControlId
{
    AdventureListId = 0x1001,
    AdventureDescriptionId = 0x1002,
    AdventureOptionId = 0x1003,
    DescriptionScrollId = 0x100206,
    DescriptionScrollCompanionId = 0x100205,
    AdventureScrollId = 0x100106,
    AdventureScrollCompanionId = 0x100105
};

const unsigned int VisibleControlFlag = 2;
const unsigned int DefaultAdventureDifficulty = 1;

ListEntry* GetSelectedAdventureEntry(CUISList* list)
{
    if (!list || list->lastSelectedIndex >= list->itemCount)
        return nullptr;
    return &list->items[list->lastSelectedIndex];
}

void MatchAdventureScrollVisibility(CWindow* scroll, CWindow* companion)
{
    if (!scroll || !companion)
        return;

    const bool visible = (scroll->GetFlags() & VisibleControlFlag) != 0;
    companion->ModifyFlags(visible ? VisibleControlFlag : 0, visible ? 0 : VisibleControlFlag, 1);
}
}

const char* MenuHelpLinksXmlReader::EndTag(unsigned int unused, void* element)
{
    const XmlElement* node = static_cast<const XmlElement*>(element);
    if (_stricmp(node->name, "text") != 0)
        return nullptr;

    // The text of a tip, and the link named by the tip around it.
    stl::string text(reinterpret_cast<const char*>(node->text), node->textSize);
    stl::string link;
    const XmlElement& tip = *node->previous;
    if (_stricmp(tip.name, "tip") == 0)
    {
        unsigned int index = 0;
        while (index < tip.attributeCount)
        {
            const unsigned int firstUnread = index;
            if (IsAttribute(tip, index, "link"))
                link = UnescapeXmlText(UnescapeXmlText(tip.attributes[index++].value).c_str()).c_str();
            if (index == firstUnread)
                ++index;
        }
    }

    stl::pair<stl::string, stl::string> entry;
    entry.second = link;
    entry.first = text;
    entries.push_back(entry);
    return nullptr;
}

const char* CVXUIAdventureMenu::GetClassName()
{
    return g_cVXUIAdventureMenuClassName;
}

void* CVXUIAdventureMenu::CastTo(const char* className)
{
    if (className == g_cVXUIAdventureMenuClassName)
        return this;
    return CVXUIMenu::CastTo(className);
}

CVXUIAdventureMenu::CVXUIAdventureMenu() : CVXUIMenu()
{
}

const char* CVXUIAdventureMenu::LoadMenu()
{
    return InterfaceDialog::LoadFromFile("menuini/AdventureMenu.ini", nullptr, nullptr,
        reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
}

// Compiler gap: not proven equal to the original (different: 167 of 216 trials agree. First difference: call #4: original calls 00000000, rebuilt calls 10028200). The game runs the original machine code for this function.
int CVXUIAdventureMenu::Initialize()
{
    CWindow* advancedOptions = static_cast<CWindow*>(FindChildOfClass(AdvancedOptionsButton, g_cUIButtonClassName));
    if (advancedOptions && g_menuButtonFlagOverrideEnabled)
    {
        advancedOptions->ModifyFlags(0, DisabledWindowFlag, 1);
    }

    CVXUIPlayerComboBox* difficulties =
        static_cast<CVXUIPlayerComboBox*>(FindChildOfClass(DifficultyControl, g_itemSelectionComboClassName));
    if (difficulties)
    {
        difficulties->listControl->destroyItemCallback = ReleaseAllocatedValue;
        const char* const difficultyNames[DifficultyCount] = {"Easy", "Normal", "Hard"};
        for (int difficulty = EasyDifficulty; difficulty < DifficultyCount; ++difficulty)
        {
            difficulties->listControl->InsertItem(
                CopyTranslatedDifficulty(
                    g_gameLocalization->TranslateNoteText(difficultyNames[difficulty], "Adventure difficulty level")),
                nullptr, difficulty, 0, AppendItem, 1);
        }
        difficulties->SetSelectedIndex(NormalDifficulty, 1);
    }

    if (PopulateAdventureList())
    {
        g_menuFrame->RequestMenuChange(new CVXUIMainMenu());
    }
    else
    {
        CUISList* adventures = static_cast<CUISList*>(FindChildOfClass(AdventureListControl, g_cUISListClassName));
        if (adventures)
        {
            adventures->SetItemSelected(0, 1, 1, 1);
        }
    }

    return InterfaceDialog::Initialize();
}

int CVXUIAdventureMenu::HandleEvent(void* event)
{
    WindowEvent* notification = static_cast<WindowEvent*>(event);
    unsigned int sourceId = notification->source ? notification->source->GetId() : 0;
    switch (notification->notificationCode)
    {
    case selectionChangedNotification:
        if (sourceId == adventureListId)
            UpdateAdventureDescription();
        break;
    case itemActivatedNotification:
        if (sourceId == adventureListId)
            AcceptSelectedAdventure();
        break;
    case buttonPressedNotification:
        if (sourceId == acceptAdventureId)
            AcceptSelectedAdventure();
        else if (sourceId == cancelAdventureId)
            g_menuFrame->RequestMenuChange(new CVXUIMainMenu());
        break;
    case comboSelectionChangedNotification:
        if (sourceId == adventureDifficultyId)
            OnAdventureOptionChanged();
        break;
    }
    return InterfaceDialog::HandleEvent(event);
}

void ReleaseAdventureListItemResources(CUISList* list, ListEntry* item)
{
    AdventureMenuListItem* adventure = reinterpret_cast<AdventureMenuListItem*>(item);
    if (!adventure)
        return;

    if (adventure->text)
    {
        GetMemoryPool()->Free(adventure->text);
        adventure->text = nullptr;
    }
    if (adventure->archiveName)
        GetMemoryPool()->Free(adventure->archiveName);
    delete reinterpret_cast<LoadedAdventureSettings*>(adventure->settings);
}

const char* CVXUIAdventureMenu::PopulateAdventureList()
{
    CUISList* list = static_cast<CUISList*>(FindChildOfClass(adventureListId, g_cUISListClassName));
    if (!list)
        return g_variantSelectionError;

    list->destroyItemCallback = ReleaseAdventureListItemResources;
    int previousUpdateState = g_propertyDialogUpdateInProgress;
    g_propertyDialogUpdateInProgress = 1;
    list->RemoveItems(0, list->itemCount, 1);

    stl::vector<AdventureListEntry> entries;
    DialogFileSearch search;
    const char* error = g_findFirst(&search, "adventures/");
    while (!error)
    {
        if (!(search.attributes & FILE_ATTRIBUTE_DIRECTORY))
        {
            const char* extension = strrchr(search.filename, '.');
            if (extension && stricmp(extension + 1, "bfhp") == 0)
            {
                stl::string path = "adventures/";
                path += search.filename;
                path = WithoutExtension(path.c_str());
                TVXBasicGameSettings* settings = nullptr;
                if (!CreateGameSettingsFromArchive(const_cast<char*>(path.c_str()), &settings, 0, nullptr))
                {
                    AdventureListEntry entry;
                    entry.title = AllocateStringCopy(settings->scenario.name.c_str());
                    stl::string archiveName = WithoutExtension(search.filename);
                    entry.archiveName = AllocateStringCopy(archiveName.c_str());
                    entries.insert(entries.begin(), entry);
                }
                delete settings;
            }
        }
        error = g_findNext(&search);
    }
    g_findClose(&search);
    if (error == g_errorNoMoreFiles)
        error = nullptr;

    stl::sort(entries.begin(), entries.end(), AdventureTitleLess);
    g_listPopulationTarget = list;
    for (const AdventureListEntry& entry : entries)
    {
        if (g_listPopulationTarget)
            g_listPopulationTarget->InsertItem(entry.title, nullptr,
                reinterpret_cast<unsigned int>(entry.archiveName), 0, static_cast<unsigned int>(-1), 1);
    }
    g_listPopulationTarget = nullptr;
    g_propertyDialogUpdateInProgress = previousUpdateState;
    return error;
}

const char* CVXUIAdventureMenu::UpdateAdventureDescription()
{
    CUISList* list = static_cast<CUISList*>(FindChildOfClass(AdventureListId, g_cUISListClassName));
    CUITextW* text = static_cast<CUITextW*>(FindChildOfClass(AdventureDescriptionId, g_cUITextWClassName));
    FindChildOfClass(AdventureOptionId, g_itemSelectionComboClassName);

    ListEntry* entry = GetSelectedAdventureEntry(list);
    TVXBasicGameSettings* adventure = nullptr;
    if (entry && entry->dataString)
    {
        char path[1024];
        strcpy(path, "adventures/");
        strcat(path, reinterpret_cast<const char*>(entry->dataString));
        if (CreateGameSettingsFromArchive(path, &adventure, 0, nullptr) && adventure)
        {
            delete adventure;
            adventure = nullptr;
        }
    }

    stl::string description;
    if (adventure)
    {
        const stl::string authorLabel = g_gameLocalization->TranslateNoteText("Author", "");
        const char* translatedAuthorLabel = GetTranslatedStringData(authorLabel);
        description = adventure->scenario.name + "\n\n" + translatedAuthorLabel + ": "
            + adventure->scenario.author + "\n\n" + adventure->scenario.description;
        delete adventure;
    }
    else
    {
        description = entry ? entry->text : "";
    }

    if (text)
    {
        text->textWidth = static_cast<short>(text->bounds[2] - text->bounds[0] + 1);
        text->SetText(description.c_str(), 1);
    }

    CWindow* scroll = static_cast<CWindow*>(FindChildOfClass(DescriptionScrollId, g_cUIScrollClassName));
    CWindow* companion = static_cast<CWindow*>(FindChildOfClass(DescriptionScrollCompanionId, g_uiControlClassName));
    MatchAdventureScrollVisibility(scroll, companion);

    scroll = static_cast<CWindow*>(FindChildOfClass(AdventureScrollId, g_cUIScrollClassName));
    companion = static_cast<CWindow*>(FindChildOfClass(AdventureScrollCompanionId, g_uiControlClassName));
    MatchAdventureScrollVisibility(scroll, companion);
    return g_variantSelectionError;
}

int CVXUIAdventureMenu::OnAdventureOptionChanged()
{
    CUISList* list = static_cast<CUISList*>(FindChildOfClass(AdventureListId, g_cUISListClassName));
    CUIComboBox* combo = static_cast<CUIComboBox*>(FindChildOfClass(AdventureOptionId, g_itemSelectionComboClassName));
    ListEntry* entry = GetSelectedAdventureEntry(list);
    if (!entry)
        return 0;

    TVXBasicGameSettings* adventure = nullptr;
    if (entry->dataString)
    {
        char path[1024];
        strcpy(path, "adventures/");
        strcat(path, reinterpret_cast<const char*>(entry->dataString));
        const char* error = CreateGameSettingsFromArchive(path, &adventure, 0, nullptr);
        if (!error)
        {
            if (adventure && combo)
            {
                adventure->difficulty = combo->GetSelectedIndex();
                return 0;
            }
        }
        else if (adventure)
        {
            delete adventure;
            adventure = nullptr;
        }
    }
    adventure->difficulty = DefaultAdventureDifficulty;
    return 0;
}

const char* CVXUIAdventureMenu::AcceptSelectedAdventure()
{
    CUISList* list = static_cast<CUISList*>(FindChildOfClass(AdventureListId, g_cUISListClassName));
    CUIComboBox* combo = static_cast<CUIComboBox*>(FindChildOfClass(AdventureOptionId, g_itemSelectionComboClassName));
    ListEntry* entry = GetSelectedAdventureEntry(list);
    if (!entry || !entry->text)
        return g_variantSelectionError;

    TVXBasicGameSettings* adventure = nullptr;
    if (entry->dataString)
    {
        char path[1024];
        strcpy(path, "adventures/");
        strcat(path, reinterpret_cast<const char*>(entry->dataString));
        const char* error = CreateGameSettingsFromArchive(path, &adventure, 0, nullptr);
        if (error)
        {
            if (adventure)
            {
                delete adventure;
                return g_variantSelectionError;
            }
        }
        else if (adventure)
        {
            if (combo)
                adventure->difficulty = combo->GetSelectedIndex();
            g_editorMode = 0;
            g_menuFrame->AcceptResult(reinterpret_cast<unsigned int>(adventure));
        }
    }
    return adventure ? nullptr : g_variantSelectionError;
}
