#include "editor/DecorImportDialog.h"

#include "base/Geometry.h"
#include "base/HandlePool.h"
#include "base/Strings.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ConversationEditor.h"
#include "editor/SettlementProperties.h"
#include "game/MultiplayerSynchronizer.h"
#include "graphics/Bitmap.h"
#include "graphics/CursorManager.h"
#include "ui/ChooseDialog.h"
#include "ui/ComboBox.h"
#include "ui/Control.h"
#include "ui/Dialog.h"
#include "ui/List.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "world/EntityResource.h"
#include "world/MapResourceData.h"

#include "stl/algorithm.h"

#include <commdlg.h>

namespace
{
enum ImportControlId
{
    browseDirectoryControl = 0x100,
    importActionControl = 0x101,
    secondaryImportActionControl = 0x102,
    thirdImportActionControl = 0x103,
    importDirectoryControl = 0x200,
    importNameControl = 0x201,
    importTextControl = 0x202,
    firstLayerTextControl = 0x400,
    importKindControl = 0x300,
    firstAuxiliaryTextControl = 0x500,
    animationDurationControl = firstAuxiliaryTextControl,
    animationRateControl = firstAuxiliaryTextControl + 1
};

enum DecorImportNotification
{
    commandNotification = 0x12345604,
    textChangedNotification = 0x2babde1,
    selectionChangedNotification = 0x1a000004
};

enum DecorImportCommand
{
    saveSessionCommand = 0x10082
};

constexpr unsigned int importControlFlag = 0x200;
constexpr int importTextCapacity = 2048;
constexpr int importLayerTextCount = 6;
constexpr int importAuxiliaryTextCount = 2;
constexpr unsigned int rgbColorMask = 0xffffff;
constexpr int initialMinimumCoordinate = 999999;
constexpr unsigned int browsePathCapacity = 0x800;
constexpr unsigned int directoryTextLimit = 0x1000;
constexpr unsigned int nameTextLimit = 0x80;
constexpr int messageTextControl = 0x1002;
constexpr int firstPlayedFrame = 2;
constexpr int millisecondsPerSecond = 1000;

struct BgrPixel24
{
    unsigned char blue;
    unsigned char green;
    unsigned char red;
};

CUITextW* FindImportText(DecorImportDialog& dialog, unsigned int controlId)
{
    return static_cast<CUITextW*>(dialog.FindChildOfClass(controlId, g_cUITextWClassName));
}

void SetImportActionEnabled(DecorImportDialog& dialog, unsigned int controlId, bool enabled)
{
    CWindow* control = static_cast<CWindow*>(dialog.FindChildOfClass(controlId, g_uiControlClassName));
    if (control)
        control->ModifyFlags(enabled ? 0 : importControlFlag, enabled ? importControlFlag : 0, 1);
}

// The image, save and copy steps of a decor import are the ones the building import dialog uses, and the program
// keeps them as BuildingImportDialog methods; the two dialogs lay out their entity and image centre alike.
BuildingImportDialog& SharedImportSteps(DecorImportDialog& dialog)
{
    return reinterpret_cast<BuildingImportDialog&>(dialog);
}

void DiscardEntity(DecorImportDialog& dialog)
{
    if (!dialog.entityResource)
        return;
    dialog.entityResource->GetMapResource()->ReleaseResources();
    delete dialog.entityResource;
    dialog.entityResource = nullptr;
}
}

void DecorImportDialog::SaveSession()
{
    g_decorImportSessionSaved = 1;
    if (entityResource)
        entityResource->SaveToFile("import_temp/temp.ent.xml");

    CUITextW* directory = static_cast<CUITextW*>(FindChildOfClass(importDirectoryControl, g_cUITextWClassName));
    CUITextW* name = static_cast<CUITextW*>(FindChildOfClass(importNameControl, g_cUITextWClassName));
    CUITextW* text = static_cast<CUITextW*>(FindChildOfClass(importTextControl, g_cUITextWClassName));
    directory->CopyText(g_savedDecorImportDirectory, importTextCapacity);
    name->CopyText(g_savedDecorImportName, importTextCapacity);
    text->CopyText(g_savedDecorImportText, importTextCapacity);
    for (int layer = 0; layer < importLayerTextCount; ++layer)
    {
        CUITextW* layerText = static_cast<CUITextW*>(
            FindChildOfClass(firstLayerTextControl + layer, g_cUITextWClassName));
        layerText->CopyText(g_savedDecorImportLayerTexts[layer], importTextCapacity);
    }
}

void DecorImportDialog::RestoreSession()
{
    if (!g_decorImportSessionSaved)
        return;

    g_decorImportSessionSaved = 0;
    CUITextW* directory = static_cast<CUITextW*>(FindChildOfClass(importDirectoryControl, g_cUITextWClassName));
    CUITextW* name = static_cast<CUITextW*>(FindChildOfClass(importNameControl, g_cUITextWClassName));
    CUITextW* text = static_cast<CUITextW*>(FindChildOfClass(importTextControl, g_cUITextWClassName));
    directory->SetText(g_savedDecorImportDirectory, 1);
    g_keyboardInput->ProcessEvents();
    name->SetText(g_savedDecorImportName, 1);
    text->SetText(g_savedDecorImportText, 1);

    if (LoadEntityResource("import_temp/temp.ent.xml", &entityResource))
        entityResource = nullptr;
    g_deleteFile("import_temp/temp.ent.xml");
    EraseStringTableEntry("import_temp/temp.ent.xml");

    for (int layer = 0; layer < importLayerTextCount; ++layer)
    {
        CUITextW* layerText = static_cast<CUITextW*>(
            FindChildOfClass(firstLayerTextControl + layer, g_cUITextWClassName));
        layerText->SetText(g_savedDecorImportLayerTexts[layer], 1);
    }
    for (int auxiliary = 0; auxiliary < importAuxiliaryTextCount; ++auxiliary)
    {
        CUITextW* auxiliaryText = static_cast<CUITextW*>(
            FindChildOfClass(firstAuxiliaryTextControl + auxiliary, g_cUITextWClassName));
        auxiliaryText->SetText(g_secondaryImportAuxiliaryTexts[auxiliary], 1);
    }

    const bool empty = entityResource == nullptr;
    CWindow* control = static_cast<CWindow*>(FindChildOfClass(importActionControl, g_uiControlClassName));
    if (control)
        control->ModifyFlags(empty ? 0 : importControlFlag, empty ? importControlFlag : 0, 1);
    const bool populated = entityResource != nullptr;
    control = static_cast<CWindow*>(FindChildOfClass(secondaryImportActionControl, g_uiControlClassName));
    if (control)
        control->ModifyFlags(populated ? 0 : importControlFlag, populated ? importControlFlag : 0, 1);
    g_keyboardInput->ProcessEvents();
}

DecorImportDialog::DecorImportDialog()
    : InterfaceDialog(g_uiRootWindow), entityResource(nullptr), selectedImportKind(0), importCenter{0, 0}
{
    InterfaceDialog::LoadFromFile("editorini/DecorImport.ini", nullptr, nullptr,
        reinterpret_cast<unsigned int>(kDefaultDialogLoadArgument));
    InterfaceDialog::Initialize();

    Rect16 dialogBounds;
    CWindow::GetBounds(&dialogBounds);
    Rect16 parentBounds;
    g_uiRootWindow->GetBounds(&parentBounds);
    Point16 center
    {
        static_cast<short>((static_cast<int>(parentBounds.left) + parentBounds.right) / 2),
        static_cast<short>((static_cast<int>(parentBounds.top) + parentBounds.bottom) / 2)
    };
    dialogBounds.CenterOnPoint16(&center);
    CUIDialog::SetBounds(&dialogBounds, 1, 1);

    for (int controlId = importActionControl; controlId <= thirdImportActionControl; ++controlId)
    {
        CWindow* control = static_cast<CWindow*>(FindChildOfClass(controlId, g_uiControlClassName));
        if (control)
            control->ModifyFlags(importControlFlag, 0, 1);
    }
    RestoreSession();
}

Point32* __stdcall FindImportCenter(Point32* center, const char* directory)
{
    char path[importTextCapacity];
    CopyString(path, directory);
    AppendString(path, "/center.bmp");
    CBitmap* bitmap = LoadBitmapFromFile(path, nullptr, 0);
    if (!bitmap)
        {
        *center = Point32{0, 0};
        return center;
    }

    int minX = initialMinimumCoordinate;
    int minY = initialMinimumCoordinate;
    int maxX = -1;
    int maxY = -1;
    const unsigned int background = bitmap->GetPixel(0, 0) & rgbColorMask;
    LockMemory(bitmap->pixelsHandle);
    for (int y = 0; y < bitmap->height; ++y)
    {
        const BgrPixel24* pixels = static_cast<const BgrPixel24*>(bitmap->GetPixelAddress(0, y));
        const int width = bitmap->width;
        for (int x = 0; x < width; ++x)
        {
            const BgrPixel24& pixel = pixels[x];
            const unsigned int color = pixel.blue | (static_cast<unsigned int>(pixel.green) << 8) |
                (static_cast<unsigned int>(pixel.red) << 16);
            if (color == background)
                continue;
            minX = stl::min(minX, x);
            maxX = stl::max(maxX, x);
            minY = stl::min(minY, y);
            maxY = stl::max(maxY, y);
        }
    }
    UnlockMemory(bitmap->pixelsHandle);
    delete bitmap;
    if (minX > maxX || minY > maxY)
        {
        *center = Point32{0, 0};
        return center;
    }
    *center = Point32{(minX + maxX) / 2, (minY + maxY) / 2};
    return center;
}

int DecorImportDialog::HandleEvent(void* event)
{
    const WindowEvent& notification = *static_cast<const WindowEvent*>(event);
    OPENFILENAMEA browse;
    char decorName[nameTextLimit];
    char previousDirectory[browsePathCapacity];
    char number[nameTextLimit];
    char path[directoryTextLimit];

    if (notification.notificationCode == commandNotification)
    {
        if (notification.firstParameter == browseDirectoryControl)
        {
            GetCurrentDirectoryA(sizeof(previousDirectory), previousDirectory);
            FillMemory(&browse, 0, sizeof(browse));
            path[0] = 0;
            CopyString(path, "center.bmp");
            browse.lStructSize = sizeof(browse);
            browse.hwndOwner = nullptr;
            browse.hInstance = nullptr;
            browse.lpstrFilter = "center.bmp";
            browse.lpstrCustomFilter = nullptr;
            browse.nMaxCustFilter = 0;
            browse.nFilterIndex = 1;
            browse.lpstrFile = path;
            browse.nMaxFile = browsePathCapacity;
            browse.lpstrFileTitle = nullptr;
            browse.nMaxFileTitle = 0;
            browse.lpstrInitialDir = nullptr;
            browse.lpstrTitle = nullptr;
            browse.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST;
            browse.nFileOffset = 0;
            browse.nFileExtension = 0;
            browse.lpstrDefExt = nullptr;
            browse.lCustData = 0;
            browse.lpfnHook = nullptr;
            browse.lpTemplateName = nullptr;

            if (GetOpenFileNameA(&browse))
            {
                CUITextW* directory = FindImportText(*this, importDirectoryControl);
                path[browse.nFileOffset] = 0;
                directory->SetText(reinterpret_cast<const unsigned char*>(path), directoryTextLimit);

                path[strlen(path) - 1] = 0;
                char* separator = strrchr(path, '\\');
                if (!separator)
                    separator = strrchr(path, '/');
                if (separator)
                {
                    CopyString(decorName, separator + 1);
                    CUITextW* name = FindImportText(*this, importNameControl);
                    name->SetText(reinterpret_cast<const unsigned char*>(decorName), nameTextLimit);
                }
            }
            else
            {
                CommDlgExtendedError();
            }
            SetCurrentDirectoryA(previousDirectory);
            return 0;
        }

        if (notification.firstParameter == saveSessionCommand)
            SaveSession();

        if (notification.firstParameter == importActionControl)
        {
            SelectCursor("wait");
            if (SharedImportSteps(*this).ImportBuildingImages())
            {
                SetImportActionEnabled(*this, secondaryImportActionControl, true);
                SetImportActionEnabled(*this, importActionControl, false);
            }
            SelectCursor(g_defaultCursorName);
            return 0;
        }

        if (notification.firstParameter == secondaryImportActionControl)
        {
            if (!SharedImportSteps(*this).SaveImportedBuilding())
            {
                RunModalTextDialog(g_keyboardInput, "editorini/OkMsgBox.ini",
                    "The fields marked with ?? are not filled correctly", messageTextControl, nullptr,
                    kSharedDialogArgumentBlock, nullptr);
                return 0;
            }
            SetImportActionEnabled(*this, thirdImportActionControl, true);
            SetImportActionEnabled(*this, secondaryImportActionControl, false);
            return 0;
        }

        if (notification.firstParameter == thirdImportActionControl)
        {
            SelectCursor("wait");
            if (SharedImportSteps(*this).SynchronizeBuildingFilesWithIncomingDirectory())
                SetImportActionEnabled(*this, thirdImportActionControl, false);
            SelectCursor(g_defaultCursorName);
            return 0;
        }
    }

    if (notification.notificationCode == textChangedNotification)
    {
        const unsigned int senderId = notification.source ? notification.source->GetId() : 0;
        if (senderId == importDirectoryControl)
        {
            DiscardEntity(*this);
            ResetImportControls();
            if (FindImportText(*this, importDirectoryControl)->textLength > 0)
                SetImportActionEnabled(*this, importActionControl, true);
        }
        else if (entityResource)
        {
            SetImportActionEnabled(*this, secondaryImportActionControl, true);
            SetImportActionEnabled(*this, thirdImportActionControl, false);
        }

        if (senderId == animationDurationControl || senderId == animationRateControl)
        {
            CUITextW* rate = FindImportText(*this, animationRateControl);
            CUITextW* duration = FindImportText(*this, animationDurationControl);
            const bool durationEdited = senderId == animationDurationControl;
            (durationEdited ? duration : rate)->CopyText(number, sizeof(number));
            const int value = atoi(number);
            if (value)
            {
                if (!entityResource || !entityResource->animations[0])
                    return 0;

                const int playedFrames = entityResource->animations[0]->maxFrameIndex - firstPlayedFrame;
                sprintf(number, "%d", playedFrames * millisecondsPerSecond / value);
                g_propertyDialogUpdateInProgress = 1;
                (durationEdited ? rate : duration)->SetText(reinterpret_cast<const unsigned char*>(number), 1);
                g_propertyDialogUpdateInProgress = 0;
            }
        }
    }

    if (notification.notificationCode == selectionChangedNotification)
    {
        DiscardEntity(*this);
        CUISList* kinds = static_cast<CUIComboBox*>(FindChildOfClass(importKindControl, g_itemSelectionComboClassName))->listControl;
        if (kinds->lastSelectedIndex < kinds->itemCount)
            selectedImportKind = kinds->items[kinds->lastSelectedIndex].dataString;
        ResetImportControls();
        CUITextW* directory = FindImportText(*this, importDirectoryControl);
        if (selectedImportKind && directory->textLength > 0)
            SetImportActionEnabled(*this, importActionControl, true);
    }

    return InterfaceDialog::HandleEvent(event);
}
