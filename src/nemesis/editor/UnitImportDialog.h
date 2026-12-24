#pragma once
#include "editor/BuildingImportDialog.h"
#include "platform/CRuntime.h"
#include "ui/Dialog.h"
#include "ui/TextControl.h"
#include "world/EntityResource.h"

class CUITextW;
class EntityResource;

#pragma pack(push, 2)
class UnitImportDialog : public InterfaceDialog
{
public:
    virtual ~UnitImportDialog();
    virtual int HandleEvent(void* event);
    void SaveImportState();
    void RestoreImportState();
    UnitImportDialog();
    int GetAnimationIndex(unsigned int controlId);
    void SetAnimationControlsEnabled(unsigned int baseId, int enabled);
    int ImportAnimation(int controlId, const char* root, const char* name, int* outVariations, int* outFrames, int option);
    void SetAnimationDuration(unsigned int controlId, unsigned int duration);
    int ImportAnimationFolders();
    int MarkMissingTextField(unsigned int controlId);
    int ValidateAndPrepareUnitSave();
    void CopyIncomingUnitFiles();
    template <class TextControl>
    static int ReadNumericImportText(TextControl* control)
    {
        if (!control)
            return 0;
        char text[0x400];
        control->CopyText(text, sizeof(text));
        return atoi(text);
    }
    int ForwardTextControlContents(unsigned int textId)
    {
        return ReadNumericImportText(static_cast<CUITextW*>(FindChildOfClass(textId, g_cUITextWClassName)));
    }

    EntityResource* entity;
    int fileCopyPending;
    int idleStateIndex;
    int attackStateIndex;
    unsigned int extendedState;
    int otherAnimationCount;
};
#pragma pack(pop)
