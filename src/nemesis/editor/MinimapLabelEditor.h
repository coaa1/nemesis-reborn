#pragma once
#include "stl/vector.h"
#include "base/Geometry.h"
#include "graphics/Bitmap.h"
#include "ui/Dialog.h"
#include "ui/MinimapLabels.h"
#include "ui/PropertyDialog.h"
#include "ui/TextControl.h"
#include "ui/Window.h"

class CBitmap;
class CUITextW;
class CWindow;
struct MinimapLabel;
class MinimapLabelEditor;
class Point16;
class Point32;
class Rect16;
class UpdatingPropertyDialog;

#pragma pack(push, 2)
// Provisional polymorphic property editor containing labels, selection, control identifiers, and host.
class MinimapLabelEditor
{
public:
    virtual ~MinimapLabelEditor();
    MinimapLabelEditor(unsigned int controlIdBase, UpdatingPropertyDialog* host);
    void OnPropertyChanged(const char* section);
    const char* SaveProperties();
    void RefreshProperties();
    void AddLabel(const char** text, const Point32* position);
    void RemoveLabel(unsigned int index);
    int HandleEvent(void* event);
    void RefreshSelectionControls();
    void ApplySelectedLabelText();

    int selectedLabelIndex;
    unsigned int controlIdBase;
    stl::vector<MinimapLabel*> labels;
    bool minimapNeedsRebuild;
    UpdatingPropertyDialog* host;
};

class MinimapLabelDialog : public InterfaceDialog
{
public:
    virtual ~MinimapLabelDialog();
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual int Initialize();
    MinimapLabelDialog(CWindow* parent, unsigned int labelIndex, MinimapLabelEditor* editor);
    void SetMinimapImage(CBitmap* source);
    void MoveSelectedLabel(const Point16* position);

    CBitmap* minimapImage;
    bool labelDraggingEnabled;
    unsigned int labelIndex;
    MinimapLabelEditor* editor;
    CUITextW* draggedLabel;
    short labelDragOffsetX;
    short labelDragOffsetY;
};
#pragma pack(pop)
