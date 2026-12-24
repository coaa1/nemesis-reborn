#pragma once
#include "stl/hash_set.h"
#include "stl/string.h"
#include "base/Object.h"
#include "game/MapNotes.h"
#include "resource/Browseable.h"
#include "ui/Browser.h"
#include "ui/PropertyDialog.h"
#include "ui/Window.h"

class CBrowseable;
class CBrowser;
class CObject;
class CUIAdvBrowseable;
class CUITreeBrowseable;
class CWindow;
class MapNote;
class MapNoteCollection;
class UpdatingPropertyDialog;

#pragma pack(push, 2)
class NoteBrowseable : public CUIAdvBrowseable
{
public:
    virtual ~NoteBrowseable();
    virtual void CreatePropertyDialog();
    NoteBrowseable(const char* caption, const char* section, int mapNote, unsigned int id)
        : CUIAdvBrowseable(caption, "EditorIni/AdvNotes.ini", section, 1), isMapNote(mapNote), noteId(id)
    {
    }

    int isMapNote;
    int noteId;
};

class NotePropertiesDialog : public UpdatingPropertyDialog
{
public:
    virtual int HandleEvent(void* event);
    virtual int Initialize();
    virtual void HandlePropertyNotification(const char* notification);
    virtual void Refresh();
    virtual int ApplyChanges();
    void CreateNote();
    void UpdateGoToNoteButton();
    void SetNoteLocationToViewCenter();
    void DeleteNote();
    NotePropertiesDialog(CWindow* parentWindow, CUIAdvBrowseable* owner, const MapNoteCollection& collection,
        int mapNote, int id)
        : UpdatingPropertyDialog(reinterpret_cast<unsigned int>(parentWindow), owner, 500), noteId(id), isMapNote(mapNote)
    {
        if (!noteId)
        {
            return;
        }
        noteIndex = 0;
        for (const MapNote& note : collection.notes)
        {
            if (note.noteId == noteId)
            {
                break;
            }
            ++noteIndex;
        }
    }

    int noteIndex;
    int noteId;
    int isMapNote;
};

// Stores note entry configuration and its formatted section name.
class NoteEntryFactory
{
public:
    virtual CObject* CreateAndRegisterNoteForDifferentSource(CBrowseable* source);
    NoteEntryFactory(unsigned int sourceToken, const char* text, int mapScope, unsigned int id)
        : currentSourceToken(reinterpret_cast<CBrowser*>(sourceToken)), caption(text), isMapNote(mapScope), noteId(id)
    {
    }
    NoteEntryFactory(CBrowser* browser, const char* text, int mapScope, unsigned int id)
        : currentSourceToken(browser), caption(text), isMapNote(mapScope), noteId(id)
    {
    }

    CBrowser* currentSourceToken;
    const char* caption;
    int isMapNote;
    unsigned int noteId;
    char sectionName[32];
};
#pragma pack(pop)

void __stdcall ReplaceNoteDefinitionText(stl::string oldText, stl::string replacement);
stl::string LookupGameStringMappingValue(stl::string key);
stl::string LookupGameStringMappingKey(stl::string value);
void PopulateNotesBrowser(CBrowser* browser, CUITreeBrowseable* owner, int useCurrentMap);
CUIAdvBrowseable* FindNotesBrowserFolder(int useCurrentMap, CBrowser* context);
void ClearNotes(CUIAdvBrowseable* source);
void InitializeNoteKeyRegistry();
void DestroyNoteKeyRegistry();
void ClearNoteKeyRegistry();
unsigned int ValidateMapNotes(int currentMap, int* errors, void (*report)(const stl::string*, const char*, int));

extern const char kNewNoteCaption[9];
extern const char kReindexNotesNotification[12];
extern const char kMapNotesBrowserPath[14];
extern const char kGameNotesBrowserPath[7];
extern const char kSortNotesNotification[10];
extern const char* const kNoteKeyInsertionDiagnostic;
extern const char* const kNoteValidationFailureDiagnostic;
extern MapNoteCollection* g_mapNoteDefinitions;
extern MapNoteCollection* g_gameNoteDefinitions;
extern stl::hash_set<stl::string> g_noteKeyRegistry;
extern void** g_noteKeyBucketBegin;
extern void** g_noteKeyBucketEnd;
extern void** g_noteKeyBucketAllocationEnd;
extern unsigned int g_noteKeyEntryCount;
