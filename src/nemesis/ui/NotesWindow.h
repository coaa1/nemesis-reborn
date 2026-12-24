#pragma once
#include "stl/string.h"
#include "ui/Dialog.h"
#include "ui/Window.h"

class CUISList;
class CWindow;
class InterfaceDialog;
struct ListEntry;
class NotesWindow;

#pragma pack(push, 2)
class NotesWindow : public InterfaceDialog
{
public:
    virtual ~NotesWindow();
    virtual int HandleEvent(void* event);
    virtual int Initialize();
    NotesWindow(CWindow* parent) : InterfaceDialog(parent)
    {
    }
};
#pragma pack(pop)

void ShowNotes(stl::string text);
void RefreshNotesWindow();
void DrawNoteListItem(CUISList* list, int index, void* surface, void* itemBounds);
void ReleaseNoteListItemStrings(CUISList* list, ListEntry* item);
stl::string TranslateNoteName(stl::string name);

extern NotesWindow* g_notesWindow;
