#pragma once
#include "base/Geometry.h"
#include "base/Object.h"
#include "graphics/Bitmap.h"
#include "resource/Browseable.h"
#include "resource/IndexedResourceReader.h"
#include "ui/Control.h"
#include "ui/ScrollControl.h"

class CBitmap;
class CBrowseable;
class CUIScroll;
class IndexedResourceReader;
class Rect16;
struct UITreeNode;

#pragma pack(push, 2)
class CUITree : public CUIControl, virtual public CObject
{
public:
    virtual ~CUITree();
    virtual void SetBounds(const void* newBounds, int redraw, int moveChildren);
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual int HandleEvent(void* event);
    virtual void HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData);
    virtual void HandleInputMessage(unsigned int message, unsigned int argument);
    virtual void NotifyNodeChange(void* node);
    virtual void SelectNode(void* node);
    virtual void ScrollToRow(int row, int rowOffset, int updateScrollControl);
    virtual void ScrollToNode(UITreeNode* node, int rowOffset, int updateScrollControl);
    virtual int ContainsNode(void* node);
    virtual void ExpandNode(void* node, int deferred, int redraw);
    virtual void CollapseNode(void* node, int deferred, int redraw);
    virtual void RefreshParentNode(UITreeNode* node, int redraw);
    virtual const char* DetachNode(UITreeNode* node);
    virtual const char* InsertNode(UITreeNode* node, UITreeNode* anchor, short position);
    virtual void DrawNode(void* node, void* renderer, short x, short y);
    virtual short GetNodeWidth(void* node);
    virtual void* GetNextVisibleNode(void* node, unsigned short* depth);
    virtual void AdjustAncestorVisibleDescendantCounts(void* node, int delta);
    virtual short RecalculateMaximumContentWidth();
    virtual void WalkVisibleRowsFromViewportStart(short rowCount);
    virtual void* GetNodeAtPoint(short x, short y);
    virtual int GetNodeIndex(UITreeNode* node);
    virtual unsigned short GetNodeDepth(void* node);
    virtual void UpdateScrollRanges();
    virtual void DrawNodeRow(void* surface, void* node, int depth, int row);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CUITree(unsigned int parentWindow, unsigned int initialBounds, unsigned int initialFlags, unsigned int id, unsigned int notificationTargetId);
    short GetSubtreeContentWidth(void* node);
    void ExpandBrowseable(CBrowseable* node, int deferred, int redraw)
    {
        ExpandNode(node ? &node->treeLinks : nullptr, deferred, redraw);
    }
    void SelectBrowseable(CBrowseable* node)
    {
        SelectNode(node ? &node->treeLinks : nullptr);
    }

    UITreeNode* rootNodes;
    CBitmap* expandCollapseImage;
    int imageTint;
    short expandCollapseFrameCount;
    unsigned int expandCollapseAnimationDuration;
    short contentLeftInset;
    short nodeExpansionPending;
    int pendingNodeExpanded;
    Rect16* expandCollapseAnimationRect;
    UITreeNode* selectedNode;
    UITreeNode* lastNotifiedNode;
    CUIScroll* verticalScroll;
    CUIScroll* horizontalScroll;
    unsigned int verticalScrollId;
    unsigned int horizontalScrollId;
    unsigned char connectorRed;
    unsigned char connectorGreen;
    unsigned char connectorBlue;
    unsigned char connectorAlpha;
    int connectorLineColor;
    unsigned short connectorLineStyle;
    short rowHeight;
    short indentWidth;
    unsigned int visibleNodeCount;
    int pageRows;
    short maximumContentWidth;
    int viewportRowOffset;
    UITreeNode* firstVisibleNode;
    short firstVisibleNodeDepth;
};

class CCommonTreeBox : public CUITree, virtual public CObject
{
public:
    virtual void Draw(void* renderer, Rect16* bounds);
    virtual void DrawNode(void* node, void* renderer, short x, short y);
    virtual short GetNodeWidth(void* node);
    virtual const char* InitializeTree(IndexedResourceReader* font, void* roots, CBitmap* expansionImage, int imageTint, short rowHeight, short indentWidth, short animationFrameCount, int unused, CUIScroll* verticalScroll, CUIScroll* horizontalScroll, short contentLeftInset);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    void RecalculateVisibleDescendantCounts(void* node);
    const char* InitializeTree(void* roots, CBitmap* expansionImage, int imageTint, short rowHeight, short indentWidth, short animationFrameCount, int unused, CUIScroll* verticalScroll, CUIScroll* horizontalScroll, short contentLeftInset);
    int CountVisibleDescendants(void* node);
    CCommonTreeBox(unsigned int parentWindow, unsigned int initialBounds, unsigned int initialFlags, unsigned int controlId, unsigned int targetId);

    int selectionBackgroundSourceColor;
    int selectionBackgroundColor;
    int textSourceColor;
    int textColor;
    short imageOffsetX;
    short imageOffsetY;
    short textOffsetX;
    short textOffsetY;
    IndexedResourceReader* font;
};
#pragma pack(pop)

void ReturnFromTreeScratchExitCallback();

extern const char* g_cuiTreeClassName;
extern const char* g_commonTreeBoxClassName;
extern unsigned char g_treeScratchInitializationFlags;
extern Rect16 g_treeExpandCollapseAnimationRect;
