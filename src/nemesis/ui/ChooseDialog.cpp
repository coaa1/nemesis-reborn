#include "ui/ChooseDialog.h"

#include "base/Geometry.h"
#include "base/Memory.h"
#include "base/StringUtilities.h"
#include "editor/BuildingImportDialog.h"
#include "game/MultiplayerSynchronizer.h"
#include "game/ScriptEnvironment.h"
#include "ui/Dialog.h"
#include "ui/List.h"
#include "ui/ProfileMenu.h"
#include "ui/TextControl.h"
#include "ui/Window.h"

namespace
{
constexpr unsigned int kChoiceListId = 0x3001;
constexpr unsigned int kTitleControlId = 0x1007f;
constexpr unsigned int kSelectionNotification = 0x0e;
constexpr unsigned int kChoiceCommandNotification = 0x12345604;
constexpr unsigned int kFirstChoiceCommand = 0x10080;
constexpr unsigned int kLastChoiceCommand = 0x100ff;
constexpr unsigned int kAppendItem = static_cast<unsigned int>(-1);
constexpr unsigned int kLineBufferSize = 128;
constexpr int kPairedSeparatorSum = '\r' + '\n';
}

ChooseDialog::ChooseDialog(CWindow* parent, const char* firstText, const char* secondText)
    : InterfaceDialog(parent), selectedText(nullptr)
{
    InterfaceDialog::LoadFromFile("Commonini/ChooseDlg.ini", nullptr, nullptr,
        reinterpret_cast<unsigned int>(kDefaultDialogLoadArgument));
    choiceList = static_cast<CUISList*>(CUIDialog::FindChildOfClass(kChoiceListId, g_cUISListClassName));
    choiceList->destroyItemCallback = ReleaseAllocatedValue;
    Initialize(firstText, secondText);
}

int ChooseDialog::Initialize(const char* title, const char* text)
{
    int status = InterfaceDialog::Initialize();
    if (status != 0)
        return status;

    Rect16 dialogBounds = {100, 100, 420, 580};
    SetBounds(&dialogBounds, 1, 1);

    auto* titleControl = static_cast<CUITextW*>(FindChildOfClass(kTitleControlId, g_cUITextWClassName));
    if (titleControl)
        titleControl->SetText(reinterpret_cast<const unsigned char*>(title), 1);

    char line[kLineBufferSize];
    while (*text)
    {
        unsigned int length = 0;
        while (*text != '\n' && *text != '\r' && *text && length + 2 < kLineBufferSize)
        {
            line[length++] = *text++;
        }
        line[length] = '\0';
        choiceList->InsertItem(AllocateStringCopy(line), nullptr, 0, 0, kAppendItem, 1);
        if (*text)
        {
            bool pairedSeparator = static_cast<signed char>(text[0]) + static_cast<signed char>(text[1])
                == kPairedSeparatorSum;
            text += pairedSeparator ? 2 : 1;
        }
    }
    return 0;
}

int ChooseDialog::HandleEvent(void* event)
{
    auto& notification = *static_cast<WindowEvent*>(event);
    unsigned int sourceId = notification.source ? notification.source->GetId() : 0;
    if (notification.notificationCode == kSelectionNotification)
    {
        if (choiceList && notification.source == choiceList && choiceList->lastSelectedIndex < choiceList->itemCount)
            selectedText = choiceList->items[choiceList->lastSelectedIndex].text;
    }
    else if (notification.notificationCode == kChoiceCommandNotification
        && sourceId >= kFirstChoiceCommand && sourceId <= kLastChoiceCommand)
    {
        selectedText = kEmptyTextLiteral;
        return 0;
    }
    return InterfaceDialog::HandleEvent(event);
}
