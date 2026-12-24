#include "editor/NoteProperties.h"

#include "base/Geometry.h"
#include "base/Object.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "editor/BuildingImportDialog.h"
#include "editor/MapEditorGame.h"
#include "editor/ObjectProperties.h"
#include "game/MapNotes.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "graphics/VXImage.h"
#include "resource/Browseable.h"
#include "ui/Browser.h"
#include "ui/Button.h"
#include "ui/ComboBox.h"
#include "ui/Control.h"
#include "ui/Dialog.h"
#include "ui/List.h"
#include "ui/MapView.h"
#include "ui/MultiplayerLobby.h"
#include "ui/PropertyDialog.h"
#include "ui/ScriptInterface.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "world/MapResourceData.h"

#include "stl/deque.h"
#include "stl/hash_set.h"
#include "stl/map.h"
#include "stl/memory.h"
#include "stl/string.h"

namespace
{
bool HasStoredName(CUIAdvBrowseable* entry, const char* name)
{
    return entry && CompareStrings(reinterpret_cast<const unsigned char*>(entry->storedText),
                                    reinterpret_cast<const unsigned char*>(name)) == 0;
}

const char* FormatNoteSection(char* section, int mapNote, unsigned int id)
{
    sprintf(section, "%cnote%u", mapNote ? 'l' : 'g', id);
    return section;
}

stl::deque<MapNote>& NotesForScope(int isMapNote)
{
    return isMapNote ? g_mapNoteDefinitions->notes : g_gameNoteDefinitions->notes;
}

enum NoteDialogControl
{
    NoteNameControl = 0x6001,
    NoteMapControl = 0x6003,
    GoToNoteControl = 0x6007,
    FirstNoteActionControl = 0x6008,
    SecondNoteActionControl = 0x6009
};

const unsigned int DisabledControlFlag = 0x200;
const int UnsetNoteCoordinate = -1;

// The browser that shows the notes is a window as well.
class BrowserWindow : public CBrowser, public CWindow
{
public:
    virtual const char* GetClassName() = 0;
    virtual void* CastTo(const char* className) = 0;
};

MapNoteCollection& NoteCollectionForScope(int isMapNote)
{
    return isMapNote ? *g_mapNoteDefinitions : *g_gameNoteDefinitions;
}

enum
{
    NoteMapCombo = 0x6003,
    GoToNoteButton = 0x6007,
    FirstExistingNoteControl = 0x6008,
    SecondExistingNoteControl = 0x6009,
    NoteTextBufferSize = 512,
    NoteTextCapacity = NoteTextBufferSize - 1,
    NoteSectionNameCapacity = 500,
    FirstNoteId = 1,
    NoNoteId = 0,
    NoteSortContext = 1
};

MapNoteCollection& NoteCollectionForMapScope(bool mapScope)
{
    return *(mapScope ? g_mapNoteDefinitions : g_gameNoteDefinitions);
}

bool HasNoteLocation(const MapNoteData& note)
{
    return note.location.x != UnsetNoteCoordinate || note.location.y != UnsetNoteCoordinate;
}

void AssignMapName(stl::deque<MapNote>& notes, int noteIndex, const stl::string& mapName)
{
    notes[noteIndex].mapName = mapName;
}

// Where the view touches the map border the result leans towards it, so notes can be placed near the edges.
int CenterOfVisibleSpan(int viewStart, int viewEnd, int mapStart, int mapEnd)
{
    int center = (viewStart + viewEnd) / 2;
    if (viewStart == mapStart)
    {
        center = (center + viewStart) / 2;
    }
    if (viewEnd == mapEnd)
    {
        center = (center + viewEnd) / 2;
    }
    return center;
}

enum NoteControlId
{
    noteTitleControl = 0x6001,
    noteTextControl,
    noteMapControl,
    noteLocationControl,
    noteIconControl,
    setNoteLocationControl,
    goToNoteControl,
    clearNoteLocationControl,
    deleteNoteControl
};

enum NoteEventCode
{
    noteChangedEvent = 0x02babde1,
    noteLocationChangedEvent = 0x1a000004,
    noteButtonEvent = 0x12345604
};

stl::deque<MapNote>& NoteEntriesForScope(int isMapNote)
{
    return (isMapNote ? g_mapNoteDefinitions : g_gameNoteDefinitions)->notes;
}

void FormatNoteName(char* name, int isMapNote, unsigned int id)
{
    sprintf(name, "%cnote%u", isMapNote ? 'l' : 'g', id);
}

void FormatNotePath(char* path, int isMapNote, unsigned int id)
{
    strcpy(path, isMapNote ? "CurMap/notes/" : "notes/");
    FormatNoteName(path + strlen(path), isMapNote, id);
}

const unsigned int NoteFieldCapacity = 511;

void FormatNoteNameFromSignedId(char* name, int isMapNote, int noteId)
{
    sprintf(name, "%cnote%u", isMapNote ? 'l' : 'g', noteId);
}

void FormatNoteBrowserPath(char* path, int isMapNote, int noteId)
{
    strcpy(path, isMapNote ? kMapNotesBrowserPath : kGameNotesBrowserPath);
    FormatNoteNameFromSignedId(path + strlen(path), isMapNote, noteId);
}

void ShowUnnamedNote(const char* browserPath)
{
    SetPropertyBrowserEntryText(browserPath,
        g_gameLocalization->TranslateNoteText(kUnnamedCaption, kEmptyTextLiteral).c_str());
}

CUITextW* FindNoteTextControl(NotePropertiesDialog& dialog, NoteControlId controlId)
{
    return static_cast<CUITextW*>(dialog.FindChildOfClass(controlId, g_cUITextWClassName));
}

enum NodePlacement
{
    kPlaceNotesHeading = 2,
    kPlaceAsLastChild = 3
};

constexpr int kSortNotes = 1;

struct NoteSectionName
{
    NoteSectionName(int isMapNote, unsigned int noteId)
    {
        sprintf(text, "%cnote%u", isMapNote ? 'l' : 'g', noteId);
    }

    char text[32];
};

NoteBrowseable* CreateNoteEntry(const MapNote& note, int isMapNote)
{
    if (note.id.empty())
    {
        return new NoteBrowseable(GetTranslatedStringData(g_gameLocalization->TranslateNoteText("Unnamed", "")), NoteSectionName(isMapNote, note.noteId).text,
                                  isMapNote, note.noteId);
    }
    return new NoteBrowseable(note.id.c_str(), NoteSectionName(isMapNote, note.noteId).text, isMapNote, note.noteId);
}

void AddNoteEntry(CBrowser* browser, NoteBrowseable* entry, CUITreeBrowseable* heading)
{
    RegisterEditorObject(entry);
    browser->InsertNode(entry, heading, kPlaceAsLastChild);
}

void RemoveNoteEntries(CBrowser* browser, CBrowseable* folder)
{
    // The last child is the "New note" entry, which stays.
    for (CBrowseable* item = folder->GetFirstChildBrowseable(); item->GetNextSiblingBrowseable();
         item = item->GetNextSiblingBrowseable())
    {
        if (item == browser->GetCurrentNode())
            folder->CreatePropertyDialog();
        browser->RemoveNode(static_cast<CUITreeBrowseable*>(item->CastTo(g_treeBrowseableClassName)));
    }
}

MapNoteCollection& NoteCollectionToClear(bool isMapNote)
{
    return isMapNote ? *g_mapNoteDefinitions : *g_gameNoteDefinitions;
}

bool IsMapNotesFolder(CBrowseable* folder)
{
    if (!folder)
    {
        return false;
    }
    CUIAdvBrowseable* entry = static_cast<CUIAdvBrowseable*>(folder->CastTo(kAdventureBrowseableClassName));
    return entry && CompareStrings(reinterpret_cast<const unsigned char*>(entry->storedText),
        reinterpret_cast<const unsigned char*>("CurMap")) == 0;
}

// Kept out of line so the null check is not optimized away in callers that have already used the item.
__declspec(noinline) CUITreeBrowseable* AsTreeBrowseable(CBrowseable* item)
{
    return item ? static_cast<CUITreeBrowseable*>(item->CastTo(g_treeBrowseableClassName)) : nullptr;
}

void RemoveNoteEntries(CBrowser* browser, CUIAdvBrowseable* folder)
{
    CBrowseable* item = folder->GetFirstChildBrowseable();
    while (item->GetNextSiblingBrowseable())
    {
        if (item == browser->GetCurrentNode())
        {
            folder->CreatePropertyDialog();
        }
        browser->RemoveNode(AsTreeBrowseable(item));
        item = item->GetNextSiblingBrowseable();
    }
}

void ReportNoteValidationError(stl::string& message, const char* diagnostic, int* errorCount,
    void (__cdecl *report)(stl::string*, const char*, int))
{
    if (errorCount)
    {
        ++*errorCount;
    }
    if (report)
    {
        report(&message, diagnostic, 0);
    }
}
}

void __stdcall ReplaceNoteDefinitionText(stl::string oldText, stl::string replacement)
{
    for (MapNote& note : g_mapNoteDefinitions->notes)
    {
        if (note.mapName == oldText)
            note.mapName = replacement;
    }
    for (MapNote& note : g_gameNoteDefinitions->notes)
    {
        if (note.mapName == oldText)
            note.mapName = replacement;
    }
}

stl::string LookupGameStringMappingValue(stl::string key)
{
    for (const auto& mapping : g_game->mapNames)
    {
        if (mapping.first == key)
        {
            return mapping.second;
        }
    }
    return kEmptyTextLiteral;
}

stl::string LookupGameStringMappingKey(stl::string value)
{
    for (const auto& mapping : g_game->mapNames)
    {
        if (mapping.second == value)
        {
            return mapping.first;
        }
    }
    return kEmptyTextLiteral;
}

void NoteBrowseable::CreatePropertyDialog()
{
    propertyDialog = new NotePropertiesDialog(static_cast<BrowserWindow*>(GetBrowseToken())->GetParentWindow(), this,
        NoteCollectionForScope(isMapNote), isMapNote, noteId);
    CUIAdvBrowseable::CreatePropertyDialog();
}

CObject* NoteEntryFactory::CreateAndRegisterNoteForDifferentSource(CBrowseable* source)
{
    if (source->GetBrowseToken() == currentSourceToken)
        return nullptr;
    return RegisterEditorObject(
        new NoteBrowseable(caption, FormatNoteSection(sectionName, isMapNote, noteId), isMapNote, noteId));
}

// Compiler gap: not proven equal to the original (different: 179 of 269 trials agree. First difference: memory at 0xc: original leaves 0x00030000, rebuilt leaves 0x00000000). The game runs the original machine code for this function.
void NotePropertiesDialog::UpdateGoToNoteButton()
{
    CUIButton* goToButton = static_cast<CUIButton*>(FindChildOfClass(GoToNoteButton, g_cUIButtonClassName));
    CUIComboBox* mapCombo = static_cast<CUIComboBox*>(
        FindChildOfClass(NoteMapCombo, g_itemSelectionComboClassName));
    char mapDisplayName[NoteTextBufferSize];
    mapCombo->textControl->CopyText(mapDisplayName, NoteTextCapacity);
    if (!mapDisplayName[0])
    {
        goToButton->ModifyFlags(DisabledControlFlag, 0, true);
        return;
    }

    const MapNoteCollection& collection = NoteCollectionForMapScope(isMapNote);
    stl::deque<MapNote>::const_iterator notePosition = collection.notes.begin();
    stl::advance(notePosition, noteIndex);
    if (!HasNoteLocation(*notePosition))
    {
        goToButton->ModifyFlags(DisabledControlFlag, 0, true);
        return;
    }

    const stl::string& currentName = g_game->noteMapKey;
    const bool matches = currentName == LookupGameStringMappingKey(mapDisplayName);
    goToButton->ModifyFlags(matches ? 0 : DisabledControlFlag, matches ? DisabledControlFlag : 0, true);
}

void NotePropertiesDialog::SetNoteLocationToViewCenter()
{
    AssignMapName(NotesForScope(isMapNote), noteIndex, LookupGameStringMappingValue(g_game->noteMapKey));

    const Rect32& view = g_mapView->viewport;
    const Rect32& map = g_mapView->projectedMapBounds;
    const int centerX = CenterOfVisibleSpan(view.left, view.right, map.left, map.right);
    const int centerY = CenterOfVisibleSpan(view.top, view.bottom, map.top, map.bottom);
    MapNote& note = NotesForScope(isMapNote)[noteIndex];
    Point32 terrainPosition;
    note.location = *UnprojectTerrainPoint(&terrainPosition, centerX, centerY);
    Refresh();

    char sectionName[32];
    sprintf(sectionName, "%cnote%u", isMapNote ? 'l' : 'g', noteId);
    FormatDialogValue(this, sectionName);
    UpdateGoToNoteButton();
    ClearQueuedDialogAndComboEvents();
}

void NotePropertiesDialog::DeleteNote()
{
    stl::deque<MapNote>& notes = NoteEntriesForScope(isMapNote);
    for (stl::deque<MapNote>::iterator note = notes.begin(); note != notes.end(); ++note)
    {
        if (note->noteId == static_cast<unsigned int>(noteId))
        {
            notes.erase(note);
            break;
        }
    }
    char path[1024];
    FormatNotePath(path, isMapNote, noteId);
    RemovePropertyBrowserEntry(path, 0);
    BroadcastChange("reind_notes");
}

int NotePropertiesDialog::Initialize()
{
    int initialized = UpdatingPropertyDialog::Initialize();
    if (noteId == 0)
    {
        CWindow* deleteButton = static_cast<CWindow*>(FindChildOfClass(deleteNoteControl, g_cUIButtonClassName));
        CWindow* clearButton = static_cast<CWindow*>(FindChildOfClass(clearNoteLocationControl, g_cUIButtonClassName));
        CWindow* goToButton = static_cast<CWindow*>(FindChildOfClass(goToNoteControl, g_cUIButtonClassName));
        deleteButton->ModifyFlags(0x200, 0, 1);
        clearButton->ModifyFlags(0x200, 0, 1);
        goToButton->ModifyFlags(0x200, 0, 1);
    }
    CUIComboBox* combo = static_cast<CUIComboBox*>(FindChildOfClass(noteMapControl, g_itemSelectionComboClassName));
    CUISList* items = combo->listControl;
    items->RemoveItems(0, items->itemCount, 1);
    for (stl::map<stl::string, stl::string>::const_iterator map = g_game->mapNames.begin();
         map != g_game->mapNames.end(); ++map)
    {
        char* text = AllocateStringCopy(map->second.c_str());
        combo->listControl->InsertItem(text, nullptr, 0, 0, -1, 1);
    }
    UpdateGoToNoteButton();
    ClearQueuedDialogAndComboEvents();
    return initialized;
}

void NotePropertiesDialog::HandlePropertyNotification(const char* notification)
{
    char noteName[256];
    FormatNoteNameFromSignedId(noteName, isMapNote, noteId);
    if (strcmp(noteName, notification) == 0)
    {
        Refresh();
    }

    if (strcmp(notification, kReindexNotesNotification) == 0)
    {
        stl::deque<MapNote>& notes = NoteEntriesForScope(isMapNote);
        noteIndex = 0;
        for (stl::deque<MapNote>::iterator note = notes.begin(); note != notes.end(); ++note)
        {
            if (note->noteId == noteId)
            {
                break;
            }
            ++noteIndex;
        }
    }

    if (strcmp(notification, kSortNotesNotification) == 0)
    {
        SortBrowseableChildren(browseable->GetParentBrowseable(), nullptr);
    }
}

void NotePropertiesDialog::Refresh()
{
    if (noteId == 0)
        return;
    MapNote& note = NoteEntriesForScope(isMapNote)[noteIndex];
    CUITextW* title = static_cast<CUITextW*>(FindChildOfClass(noteTitleControl, g_cUITextWClassName));
    title->SetText(note.id.c_str(), 1);
    CUITextW* text = static_cast<CUITextW*>(FindChildOfClass(noteTextControl, g_cUITextWClassName));
    text->SetText(note.text.c_str(), 1);
    CUITextW* icon = static_cast<CUITextW*>(FindChildOfClass(noteIconControl, g_cUITextWClassName));
    icon->SetText(note.icon.c_str(), 1);
    CUIComboBox* combo = static_cast<CUIComboBox*>(FindChildOfClass(noteMapControl, g_itemSelectionComboClassName));
    if (note.location.x == -1 && note.location.y == -1)
    {
        CUITextW* location = static_cast<CUITextW*>(FindChildOfClass(noteLocationControl, g_cUITextWClassName));
        location->SetText(kEmptyTextLiteral, 1);
        combo->textControl->SetText(kEmptyTextLiteral, 1);
    }
    else
    {
        char coordinates[128];
        sprintf(coordinates, "%d,%d", note.location.x, note.location.y);
        CUITextW* location = static_cast<CUITextW*>(FindChildOfClass(noteLocationControl, g_cUITextWClassName));
        location->SetText(coordinates, 1);
        combo->textControl->SetText(note.mapName.c_str(), 1);
    }
    UpdateGoToNoteButton();
    modified = 0;
    ClearQueuedDialogAndComboEvents();
}

int NotePropertiesDialog::ApplyChanges()
{
    MapNote& note = NoteEntriesForScope(isMapNote)[noteIndex];
    char buffer[NoteFieldCapacity + 1];
    stl::string title;

    FindNoteTextControl(*this, noteTitleControl)->CopyText(buffer, NoteFieldCapacity);
    title = buffer;
    if (title != note.id)
    {
        FormatNoteBrowserPath(buffer, isMapNote, noteId);
        note.id = title;
        if (title.empty())
        {
            ShowUnnamedNote(buffer);
        }
        else
        {
            SetPropertyBrowserEntryText(buffer, note.id.c_str());
        }
        SortBrowseableChildren(browseable->GetParentBrowseable(), nullptr);
        ApplyAndNotifyPropertyChange(kSortNotesNotification);
    }

    FindNoteTextControl(*this, noteTextControl)->CopyText(buffer, NoteFieldCapacity);
    note.text = buffer;

    FindNoteTextControl(*this, noteIconControl)->CopyText(buffer, NoteFieldCapacity);
    note.icon = buffer;

    char mapName[NoteFieldCapacity + 1];
    CUIComboBox* mapSelector =
        static_cast<CUIComboBox*>(FindChildOfClass(NoteMapControl, g_itemSelectionComboClassName));
    mapSelector->textControl->CopyText(mapName, NoteFieldCapacity);
    note.mapName = mapName;

    UpdateGoToNoteButton();
    modified = false;
    return 0;
}

int NotePropertiesDialog::HandleEvent(void* event)
{
    LayoutNotification* notification = static_cast<LayoutNotification*>(event);
    if (notification->code == noteChangedEvent || notification->code == noteLocationChangedEvent)
    {
        if (noteId == 0)
            CreateNote();
        else
        {
            bool updateLocation = notification->code == noteLocationChangedEvent;
            char name[256];
            FormatNoteName(name, isMapNote, noteId);
            FormatDialogValue(this, name);
            if (updateLocation)
                UpdateGoToNoteButton();
        }
    }
    else if (notification->code == noteButtonEvent)
    {
        if (!notification->source)
            return UpdatingPropertyDialog::HandleEvent(event);
        CUIControl* control = static_cast<CUIControl*>(
            static_cast<CObject*>(notification->source)->CastTo(g_uiControlClassName));
        if (!control)
            return UpdatingPropertyDialog::HandleEvent(event);
        switch (control->controlId)
        {
        case setNoteLocationControl:
            if (noteId == 0)
                CreateNote();
            SetNoteLocationToViewCenter();
            break;
        case goToNoteControl:
        {
            const Point32& location = NoteEntriesForScope(isMapNote)[noteIndex].location;
            if (location.x != -1 || location.y != -1)
            {
                Point32 position = NoteEntriesForScope(isMapNote)[noteIndex].location;
                int height = g_world->SampleHeight(&position);
                Point32 projected;
                projected.x = position.x;
                projected.y = (static_cast<int>(static_cast<unsigned int>(position.y) * 181u) >> 8) - height;
                Rect32 viewport = g_mapView->viewport;
                viewport.MoveCenterTo(&projected);
                g_mapView->SetViewport(viewport, 0);
            }
            break;
        }
        case clearNoteLocationControl:
        {
            MapNote& note = NoteEntriesForScope(isMapNote)[noteIndex];
            note.location.x = -1;
            note.location.y = -1;
            Refresh();
            char name[256];
            FormatNoteName(name, isMapNote, noteId);
            FormatDialogValue(this, name);
            UpdateGoToNoteButton();
            ClearQueuedDialogAndComboEvents();
            break;
        }
        case deleteNoteControl:
            DeleteNote();
            return 0;
        }
    }
    return UpdatingPropertyDialog::HandleEvent(event);
}

void PopulateNotesBrowser(CBrowser* browser, CUITreeBrowseable* owner, int useCurrentMap)
{
    const MapNoteCollection* collection = useCurrentMap ? g_mapNoteDefinitions : g_gameNoteDefinitions;
    auto* heading = new ConfiguredPropertiesEntry("Notes", "notes", ClearNotes);
    browser->InsertNode(heading, owner, kPlaceNotesHeading);

    for (const MapNote& note : collection->notes)
        AddNoteEntry(browser, CreateNoteEntry(note, useCurrentMap), heading);

    auto* newNoteEntry = new NoteBrowseable(GetTranslatedStringData(g_gameLocalization->TranslateNoteText(kNewNoteCaption, "")), nullptr, useCurrentMap, 0);
    AddNoteEntry(browser, newNoteEntry, heading);
    SortBrowseableChildren(heading, reinterpret_cast<void*>(kSortNotes));
}

CUIAdvBrowseable* FindNotesBrowserFolder(int useCurrentMap, CBrowser* context)
{
    CBrowseable* node = context->GetFirstNode()->GetFirstChildBrowseable();
    if (!useCurrentMap)
    {
        do
        {
            if (node)
            {
                auto* entry = static_cast<CUIAdvBrowseable*>(node->CastTo(kAdventureBrowseableClassName));
                if (HasStoredName(entry, "notes"))
                    return entry;
            }
            node = node->GetNextSiblingBrowseable();
        } while (node);
    }
    do
    {
        if (node)
        {
            auto* entry = static_cast<CUIAdvBrowseable*>(node->CastTo(kAdventureBrowseableClassName));
            if (HasStoredName(entry, "CurMap"))
            {
                node = node->GetFirstChildBrowseable();
                do
                {
                    if (node)
                    {
                        entry = static_cast<CUIAdvBrowseable*>(node->CastTo(kAdventureBrowseableClassName));
                        if (HasStoredName(entry, "notes"))
                            return entry;
                    }
                    node = node->GetNextSiblingBrowseable();
                } while (node);
            }
        }
        node = node->GetNextSiblingBrowseable();
    } while (node);
    return nullptr;
}

void ClearNotes(CUIAdvBrowseable* source)
{
    const bool isMapNote = IsMapNotesFolder(source->GetParentBrowseable());
    NoteCollectionToClear(isMapNote).notes.clear();

    for (CUIAdvExplorerDlg* registered : g_propertyDialogs)
    {
        if (!registered)
        {
            continue;
        }
        CUIAdvExplorerDlg* explorer =
            static_cast<CUIAdvExplorerDlg*>(registered->CastTo(g_cuiAdvExplorerDlgClassName));
        if (explorer)
        {
            RemoveNoteEntries(explorer->browser, FindNotesBrowserFolder(isMapNote, explorer->browser));
        }
    }
    MarkEditorModified();
}

void InitializeNoteKeyRegistry()
{
    new (&g_noteKeyRegistry) stl::hash_set<stl::string>(100);
    atexit(DestroyNoteKeyRegistry);
}

void DestroyNoteKeyRegistry()
{
    g_noteKeyRegistry.~hash_set();
}

void ClearNoteKeyRegistry()
{
    g_noteKeyRegistry.clear();
}

int ValidateMapNotes(int currentMap, int* errorCount,
    void (__cdecl *report)(stl::string*, const char*, int))
{
    MapNoteCollection document;
    stl::string message;
    bool valid = true;
    if (document.LoadXml(currentMap ? "CurrentMap/Notes.xml" : "CurrentGame/Notes.xml", 1, 0))
    {
        return 1;
    }
    for (const MapNote& note : document.notes)
    {
        if (g_noteKeyRegistry.find(note.id) != g_noteKeyRegistry.end())
        {
            valid = false;
            message = stl::string("[Note] note key text '") + note.id + "' already used";
            ReportNoteValidationError(message, kNoteKeyInsertionDiagnostic, errorCount, report);
        }
        g_noteKeyRegistry.insert(note.id);
        if (note.mapName.empty())
        {
            continue;
        }
        bool mapExists = false;
        for (const auto& map : g_game->mapNames)
        {
            if (map.second == note.mapName)
            {
                mapExists = true;
                break;
            }
        }
        if (mapExists)
        {
            continue;
        }
        valid = false;
        char buffer[1024];
        sprintf(buffer, "[Note] note '%s' refered to not existing map '%s'",
            note.id.c_str(), note.mapName.c_str());
        message = buffer;
        ReportNoteValidationError(message, kNoteValidationFailureDiagnostic, errorCount, report);
    }
    return valid ? 1 : 0;
}
