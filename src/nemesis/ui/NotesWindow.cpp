#include "ui/NotesWindow.h"

#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/StringUtilities.h"
#include "editor/BuildingImportDialog.h"
#include "editor/NoteProperties.h"
#include "editor/ObjectProperties.h"
#include "game/MapNotes.h"
#include "game/MultiplayerGame.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptNotes.h"
#include "game/ScriptUtilities.h"
#include "graphics/Font.h"
#include "resource/TranslationTable.h"
#include "resource/XmlParser.h"
#include "ui/Dialog.h"
#include "ui/List.h"
#include "ui/MultiplayerLobby.h"
#include "ui/OptionsDialog.h"
#include "ui/ProfileMenu.h"
#include "ui/ScriptInterface.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "world/MapMetadata.h"

#include "stl/string.h"

namespace
{
enum
{
    NotesListId = 0x1002,
    NoteTextId = 0x1003,
    ShowLocationId = 0x1000,
    CloseNotesId = 0x1001,
    DisabledWindowFlag = 0x200,
    NotesWindowFlag = 0x400,
    NoteActivated = 0x10,
    NoteSelectionChanged = 0xe,
    ControlCommand = 0x12345604,
    SelectedItemFlag = 1,
    NotesControlLayoutOptions = 0x1007f,
    NotesLayoutControlId = 0x75ee,
    NotesLayoutParentId = 0x75ef
};

struct NoteTextBuffer
{
    explicit NoteTextBuffer(unsigned int characterCount)
        : storage(new unsigned char[(characterCount + 1) * sizeof(unsigned short)])
    {
    }

    NoteTextBuffer(const NoteTextBuffer&) = delete;
    NoteTextBuffer& operator=(const NoteTextBuffer&) = delete;

    ~NoteTextBuffer()
    {
        delete[] storage;
    }

    unsigned short* data()
    {
        return reinterpret_cast<unsigned short*>(storage);
    }

    unsigned char* storage;
};

void CenterNotesBounds(Rect16& rectangle, const short* parentBounds)
{
    short parentCenterX = static_cast<short>((int(parentBounds[0]) + parentBounds[2]) / 2);
    short parentCenterY = static_cast<short>((int(parentBounds[1]) + parentBounds[3]) / 2);
    short centerX = static_cast<short>((int(rectangle.left) + rectangle.right) / 2);
    short centerY = static_cast<short>((int(rectangle.top) + rectangle.bottom) / 2);
    short offsetX = static_cast<short>(parentCenterX - centerX);
    short offsetY = static_cast<short>(parentCenterY - centerY);
    rectangle.left = static_cast<short>(rectangle.left + offsetX);
    rectangle.top = static_cast<short>(rectangle.top + offsetY);
    rectangle.right = static_cast<short>(rectangle.right + offsetX);
    rectangle.bottom = static_cast<short>(rectangle.bottom + offsetY);
}

constexpr unsigned int kShowLocationControlId = 0x1000;
constexpr unsigned int kCloseNotesControlId = 0x1001;
constexpr unsigned int kNoteListControlId = 0x1002;
constexpr unsigned int kNoteDescriptionControlId = 0x1003;
constexpr unsigned int kNotesLayoutArgument = 0x1007f;
constexpr unsigned int kNotesLayoutControlId = 0x75ee;
constexpr unsigned int kNotesLayoutParentId = 0x75ef;
constexpr unsigned int kSelectionChangedNotification = 0xe;
constexpr unsigned int kNoteTextNotification = 0x10;
constexpr unsigned int kCommandNotification = 0x12345604;
constexpr unsigned int kDisabledWindowFlag = 0x200;
constexpr unsigned int kNoSelectedItem = static_cast<unsigned int>(-1);
constexpr int kNoNoteCoordinate = -1;

Rect16 CenterNotesBounds(const short* dialogBounds, const short* rootBounds)
{
    Rect16 centered = {dialogBounds[0], dialogBounds[1], dialogBounds[2], dialogBounds[3]};
    const short rootCenterX = static_cast<short>((static_cast<int>(rootBounds[0]) + rootBounds[2]) / 2);
    const short rootCenterY = static_cast<short>((static_cast<int>(rootBounds[1]) + rootBounds[3]) / 2);
    const short dialogCenterX = static_cast<short>((static_cast<int>(centered.left) + centered.right) / 2);
    const short dialogCenterY = static_cast<short>((static_cast<int>(centered.top) + centered.bottom) / 2);
    const short offsetX = static_cast<short>(rootCenterX - dialogCenterX);
    const short offsetY = static_cast<short>(rootCenterY - dialogCenterY);
    centered.left = static_cast<short>(centered.left + offsetX);
    centered.top = static_cast<short>(centered.top + offsetY);
    centered.right = static_cast<short>(centered.right + offsetX);
    centered.bottom = static_cast<short>(centered.bottom + offsetY);
    return centered;
}

stl::string BuildNoteDescription(const MapNoteData& note)
{
    stl::string description;
    if (!note.mapName.empty())
    {
        MapMetadata* metadata = new MapMetadata;
        auto map = g_game->mapNames.begin();
        for (; map != g_game->mapNames.end(); ++map)
        {
            if (map->second == note.mapName)
            {
                break;
            }
        }

        char path[256];
        sprintf(path, "CurrentGame/Maps/%s/map.xml", map->first.c_str());
        if (MapLoadParameters::ParseXmlFile(path) == nullptr && !metadata->displayName.empty())
        {
            TranslationTable* translations = g_localAdventureLocalization
                ? g_localAdventureLocalization : g_gameLocalization;
            description = translations->TranslateNoteText(metadata->displayName, "") + "\n\n";
        }
    }
    description.append(note.text);
    return description;
}

bool HasNoteDefinition(MapNoteCollection* collection, stl::string name)
{
    return collection->definitions.count(name) != 0;
}
}

void ShowNotes(stl::string text)
{
    if (!g_notesWindow)
    {
        g_notesWindow = new NotesWindow(g_uiRootWindow);
        g_notesWindow->LoadFromFile("menuini/Notes.ini", nullptr, nullptr,
            reinterpret_cast<unsigned int>(kSharedDialogArgumentBlock));
        g_notesWindow->ModifyFlags(NotesWindowFlag, 0, 1);
        g_notesWindow->Initialize();
    }
    if (!text.empty())
    {
        g_notesWindow->SelectNoteAndShowLocation(text);
    }
}

void RefreshNotesWindow()
{
    if (g_notesWindow)
    {
        g_notesWindow->RefreshNotes();
    }
}

void DrawNoteListItem(CUISList* list, int index, void* surface, void* itemBounds)
{
    const ListEntry& item = list->items[index];
    int style = item.dataString ? 2 : 0;
    if (item.flags & SelectedItemFlag)
    {
        style += 4;
    }

    const unsigned char* utf8 = reinterpret_cast<const unsigned char*>(item.text);
    int length = CountUtf8Characters(utf8);
    NoteTextBuffer buffer(static_cast<unsigned int>(length));
    unsigned short* text = buffer.data();
    DecodeUtf8ToUcs2(text, length, utf8, length);
    text[length] = 0;
    const Rect16& rectangle = *static_cast<const Rect16*>(itemBounds);
    Point16 topLeft = { rectangle.left, rectangle.top };
    Point16 bottomRight = { rectangle.right, rectangle.bottom };
    DrawAndMeasureWideText(topLeft, bottomRight, nullptr, list->font, text, length,
        surface, list->textColors[style], list->textBackgroundColors[style], 0, 0, 1, 1);
}

void ReleaseNoteListItemStrings(CUISList* list, ListEntry* item)
{
    if (item->text)
    {
        GetMemoryPool()->Free(item->text);
        item->text = nullptr;
    }
    if (item->containingObject)
    {
        GetMemoryPool()->Free(item->containingObject);
    }
}

int NotesWindow::Initialize()
{
    PositionNamedControlsBesideDialogText(
        this, kNotesLayoutArgument, kNotesLayoutControlId, kNotesLayoutParentId);
    g_notesWindowBlocksControllerEvents = 1;
    static_cast<CDesktop*>(g_uiRootWindow)->SetFocus(this);
    CUISList* list = static_cast<CUISList*>(FindChildOfClass(kNoteListControlId, g_cUISListClassName));
    list->drawRowCallback = DrawNoteListItem;
    list->measureItemCallback = MeasureWideListItem;
    list->destroyItemCallback = ReleaseNoteListItemStrings;
    RefreshNotes();

    Rect16 centeredBounds = CenterNotesBounds(bounds, g_uiRootWindow->bounds);
    const int initialized = InterfaceDialog::Initialize();
    SetBounds(&centeredBounds, 1, 1);
    if (!IsMultiplayerSession())
    {
        g_game->OnPlayerJoined(0);
        g_game->VisitDirtyRegionMask();
    }
    return initialized;
}

stl::string TranslateNoteName(stl::string name)
{
    stl::string translatedName;
    MapNoteCollection* collection =
        HasNoteDefinition(g_gameNoteDefinitions, name) ? g_gameNoteDefinitions : g_mapNoteDefinitions;

    if (collection->translations)
    {
        translatedName = collection->translations->TranslateNoteText(name, kEmptyTextLiteral);
    }

    return translatedName.empty() ? name : translatedName;
}

int NotesWindow::HandleEvent(void* event)
{
    WindowEvent* notification = static_cast<WindowEvent*>(event);
    if (notification->notificationCode == kNoteTextNotification)
    {
        CUISList* list = static_cast<CUISList*>(FindChildOfClass(kNoteListControlId, g_cUISListClassName));
        SelectNoteAndShowLocation(stl::string(list->items[notification->firstParameter].text));
    }
    else if (notification->notificationCode == kSelectionChangedNotification
        || notification->notificationCode == kCommandNotification)
    {
        if (notification->notificationCode == kCommandNotification)
        {
            if (notification->firstParameter == kCloseNotesControlId)
            {
                Invalidate(nullptr, 1);
                delete this;
                g_notesWindow = nullptr;
                return 0;
            }
            if (notification->firstParameter == kShowLocationControlId)
            {
                CUISList* list = static_cast<CUISList*>(FindChildOfClass(kNoteListControlId, g_cUISListClassName));
                if (list->FindFirstSelectedItem() != kNoSelectedItem)
                {
                    const char* key = list->items[list->FindFirstSelectedItem()].containingObject;
                    SelectNoteAndShowLocation(stl::string(key));
                }
            }
        }

        CUITextW* text = static_cast<CUITextW*>(
            FindChildOfClass(kNoteDescriptionControlId, g_cUITextWClassName));
        CUISList* list = static_cast<CUISList*>(FindChildOfClass(kNoteListControlId, g_cUISListClassName));
        if (list->FindFirstSelectedItem() != kNoSelectedItem)
        {
            MapNoteData* selectedNote;
            {
                const stl::string key(list->items[list->FindFirstSelectedItem()].containingObject);
                selectedNote = &g_activeNotes->notes[key];
            }
            MapNoteData& note = *selectedNote;
            const stl::string description = BuildNoteDescription(note);
            text->SetText(description.c_str(), 1);
            CWindow* button = static_cast<CWindow*>(
                FindChildOfClass(kShowLocationControlId, g_cUIButtonClassName));
            const bool enabled = note.location.x != kNoNoteCoordinate
                && note.location.y != kNoNoteCoordinate && note.mapName == g_game->mapName;
            button->ModifyFlags(enabled ? 0 : kDisabledWindowFlag, enabled ? kDisabledWindowFlag : 0, 1);
        }
    }
    return InterfaceDialog::HandleEvent(event);
}
