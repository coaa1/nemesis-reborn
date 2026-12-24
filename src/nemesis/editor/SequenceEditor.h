#pragma once
#include "stl/string.h"
#include "base/Object.h"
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
class UpdatingPropertyDialog;

#pragma pack(push, 2)
class SequenceBrowser : public CUIAdvBrowseable
{
public:
    virtual ~SequenceBrowser();
    virtual void CreatePropertyDialog();
    SequenceBrowser(const char* label, const char* filename, int mode)
        : CUIAdvBrowseable(label, "EditorIni/AdvSequence.ini", filename, 1), sequenceMode(mode)
    {
    }

    int sequenceMode;
};

class SequenceEditorDialog : public UpdatingPropertyDialog
{
public:
    virtual ~SequenceEditorDialog();
    virtual int HandleEvent(void* event);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual int Initialize();
    virtual void HandlePropertyNotification(const char* notification);
    virtual void Refresh();
    virtual int ApplyChanges();
    void CreateSequence();
    void DeleteEditedSequence();
    void CompileSequenceScript();
    void SynchronizeOptionControlFlags();
    SequenceEditorDialog(const char* filename, int mode, CWindow* parentWindow, CUIAdvBrowseable* owner)
        : UpdatingPropertyDialog(reinterpret_cast<unsigned int>(parentWindow), owner, notificationArgument),
          sequenceFilename(filename), sequenceMode(mode), sequenceIndex(unresolvedSequenceIndex)
    {
    }
    enum
    {
        notificationArgument = 1000,
        unresolvedSequenceIndex = 0xffff
    };

    const char* sequenceFilename;
    int sequenceMode;
    unsigned int sequenceIndex;
};

// Provisional callback object retaining excluded selection, browser construction context, and sequence mode.
class SequenceEditorOpenVisitor
{
public:
    virtual CObject* OpenSequenceBrowser(CBrowseable* selection);
    SequenceEditorOpenVisitor(CBrowser* browser, const char* browserLabel, const char* sequenceFilename, int mode)
        : excludedBrowser(browser), label(browserLabel), filename(sequenceFilename), sequenceMode(mode)
    {
    }

    CBrowser* excludedBrowser;
    const char* label;
    const char* filename;
    int sequenceMode;
};
#pragma pack(pop)

void PopulateSequenceBrowser(CBrowser* tree, CUITreeBrowseable* parent, int mode);
CUIAdvBrowseable* FindSequenceBrowserRoot(int mode, CBrowser* context);
void ClearSequences(CUIAdvBrowseable* source);
unsigned int ValidateSequences(int mode, int* errors, void (*report)(const stl::string*, const char*, int), stl::string scriptPrefix);

extern const char kEditorTranslationSuffix[7];
extern char g_sortSequencesCommand[8];
extern char g_reindexSequencesCommand[12];
extern char g_sequenceChangedFormat[8];
extern const char kNewSequenceCaption[13];
extern const char* const kSequenceCompilationFailureDiagnostic;
extern const char* const kSequenceRecordFailureDiagnostic;
extern const char* const kSequencePreloadFailureDiagnostic;
