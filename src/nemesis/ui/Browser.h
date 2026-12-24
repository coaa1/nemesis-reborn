#pragma once
#include "base/Geometry.h"
#include "base/Object.h"
#include "graphics/Bitmap.h"
#include "resource/Browseable.h"
#include "resource/IndexedResourceReader.h"
#include "ui/ScrollControl.h"
#include "ui/Tree.h"
#include "ui/Window.h"

struct BrowseableTreeLinks;
class CBitmap;
class CBrowseable;
class CBrowser;
class CUIControl;
class CUIScroll;
class CUITree;
class CUITreeBrowseable;
class CWindow;
class IndexedResourceReader;
class InterfaceDialog;
class Rect16;

#pragma pack(push, 2)
class CUITreeBrowseable : public CBrowseable
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CUITreeBrowseable();
    virtual CBrowser* GetBrowseToken();
    virtual CBrowseable* GetParentBrowseable() const;
    virtual CBrowseable* GetFirstChildBrowseable();
    virtual CBrowseable* GetNextSiblingBrowseable();
    virtual int HasStoredChildBrowseables();
    virtual int WriteObjectPath(unsigned int** cursor, CBrowseable* target, unsigned int rootValue);
    virtual CBrowseable* ResolveObjectPath(const unsigned int* path, int prepare);
    CUITreeBrowseable* FindLocalizedChild(const char* name);
    CUITreeBrowseable* FindOrCreateLocalizedChild(const char* key);
    CUITreeBrowseable(const char* initialText, CBitmap* image, CBrowser* browser, unsigned int userData, int translate);
    void SetText(const char* text);

    char* text;
    CBitmap* nodeImage;
};

class CBrowser : virtual public CObject
{
public:
    virtual ~CBrowser();
    virtual CBrowseable* GetFirstNode() = 0;
    virtual CBrowseable* FindNodeByPath(const unsigned int* path, int expand);
    virtual CBrowseable* GetCurrentNode();
    virtual void InsertNode(CUITreeBrowseable* node, CUITreeBrowseable* relative, unsigned int placement);
    virtual void RemoveNode(CUITreeBrowseable* node);
    virtual void RefreshBrowser();
    virtual void GetNodePath(unsigned int** path, CBrowseable* node);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    void SelectNodeSilently(BrowseableTreeLinks* node);
    static void GetNodePath(int x, int y)
    {
    }
};

class CUITreeBrowser : public CBrowser, public CCommonTreeBox, virtual public CObject
{
public:
    virtual ~CUITreeBrowser();
    virtual CBrowseable* GetFirstNode();
    virtual CBrowseable* FindNodeByPath(const unsigned int* path, int expand);
    virtual CBrowseable* GetCurrentNode();
    virtual void InsertNode(CUITreeBrowseable* node, CUITreeBrowseable* relative, unsigned int placement);
    virtual void RemoveNode(CUITreeBrowseable* node);
    virtual void GetNodePath(unsigned int** path, CBrowseable* node);
    virtual void SetNodeMarkers(CBrowser* browser, CBrowseable* node, int recursive);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CUITreeBrowser(CWindow* parentWindow, const void* initialBounds, unsigned int initialFlags, unsigned int controlId, unsigned int targetId);
    virtual const char* InitializeTree(IndexedResourceReader* font, void* roots, CBitmap* expansionImage, int imageTint, short rowHeight, short indentWidth, short animationFrameCount, int unused, CUIScroll* verticalScroll, CUIScroll* horizontalScroll, short contentLeftInset);
    virtual void ExpandNode(void* node, int deferred, int redraw);
    virtual void CollapseNode(void* node, int deferred, int redraw);
    virtual void SelectNode(void* node);
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    CUITreeBrowser(unsigned int parentWindow, unsigned int initialBounds, unsigned int initialFlags, unsigned int controlId, unsigned int targetId)
        : CUITreeBrowser(reinterpret_cast<CWindow*>(parentWindow), reinterpret_cast<const void*>(initialBounds), initialFlags, controlId, targetId)
    {
    }
    CUITree* GetTreeView()
    {
        return this;
    }
};
#pragma pack(pop)

void VisitSubtreePostorderAndSubmitToOwner(CBrowser* destination, CUITreeBrowseable* source);
void DrainRootBranchesIntoOwner(CBrowser* browser);
CUITreeBrowseable* FindBrowserNodeByPath(CBrowser* browser, const char* path);
int CompareBrowserItems(const void* left, const void* right);
void SortBrowseableChildren(void* source, void* context);
void __stdcall BuildBrowseableNameChain(char* output);
void ReleaseTreeBrowserResources(CUIControl* control);
CWindow* CreateConfiguredExplorerTreeBrowser(InterfaceDialog* dialog, Rect16 bounds, CBrowser** browser, const char* configuration, CUITreeBrowseable* root);

extern const char kExplorerDialogLoadArguments[5];
extern const char kEditorTreeTranslationContext[11];
extern const char* kBrowserClassName;
extern const char* kTreeBrowserClassName;
extern CBrowser* g_editorToolsTree;
extern int* g_savedTerrainPaintSelectionIndex;
