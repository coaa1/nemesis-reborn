#include "editor/DecorImportDialog.h"

#include "base/Geometry.h"
#include "base/HandlePool.h"
#include "base/Strings.h"
#include "editor/BuildingImportDialog.h"
#include "editor/ConversationEditor.h"
#include "graphics/Bitmap.h"
#include "ui/ChooseDialog.h"
#include "ui/Dialog.h"
#include "ui/ScriptInterface.h"
#include "ui/SelectionController.h"
#include "ui/TextControl.h"
#include "ui/Window.h"
#include "world/EntityResource.h"
#include "world/MapResourceData.h"

#include "stl/algorithm.h"

namespace
{
enum ImportControlId
{
    importActionControl = 0x101,
    secondaryImportActionControl = 0x102,
    thirdImportActionControl = 0x103,
    importDirectoryControl = 0x200,
    importNameControl = 0x201,
    importTextControl = 0x202,
    firstLayerTextControl = 0x400,
    firstAuxiliaryTextControl = 0x500
};

constexpr unsigned int importControlFlag = 0x200;
constexpr int importTextCapacity = 2048;
constexpr int importLayerTextCount = 6;
constexpr int importAuxiliaryTextCount = 2;
constexpr unsigned int rgbColorMask = 0xffffff;
constexpr int initialMinimumCoordinate = 999999;

struct BgrPixel24
{
    unsigned char blue;
    unsigned char green;
    unsigned char red;
};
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

// Compiler gap: not proven equal to the original (different: 68 of 272 trials agree. First difference: call #0: original calls 00000000, rebuilt calls 00443660). The game runs the original machine code for this function.
int DecorImportDialog::HandleEvent(void* event)
{
    return InterfaceDialog::HandleEvent(event);
}
