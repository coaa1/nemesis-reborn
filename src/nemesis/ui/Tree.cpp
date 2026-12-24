#include "ui/Tree.h"

#include "base/Geometry.h"
#include "base/StringUtilities.h"
#include "game/MultiplayerSynchronizer.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "platform/OSWindow.h"
#include "resource/Browseable.h"
#include "resource/HPFileSystem.h"
#include "resource/IndexedResourceReader.h"
#include "ui/Control.h"
#include "ui/ScrollControl.h"
#include "ui/Window.h"

#include "stl/algorithm.h"

namespace
{
struct TreeTextBuffers
{
    unsigned short* characters;
    int* positions;
    unsigned short* glyphs;

    explicit TreeTextBuffers(unsigned int capacity)
        : characters(new unsigned short[capacity]), positions(nullptr), glyphs(nullptr)
    {
    }

    ~TreeTextBuffers()
    {
        delete[] positions;
        if (glyphs)
            delete[] glyphs;
        delete[] characters;
    }

    void AllocatePositions(unsigned int capacity, bool includeGlyphs)
    {
        positions = new int[capacity]();
        if (includeGlyphs)
            glyphs = new unsigned short[capacity]();
    }
};

enum TreeNodeFlags
{
    NodeExpanded = 1,
    NodeCollapsed = 2,
    NodeSelected = 4
};

enum TreeControlFlags
{
    TreeVisible = 0x10,
    HighlightSelectedText = 0x20000000,
    HorizontalScrollFlags = 0x70000,
    VerticalScrollFlags = 0xf0000
};

enum TreeNotification : unsigned int
{
    NodeChanged = 0x0c100001,
    NodeSelectionChanging = 0x0c100002,
    NodeSelectionChanged = 0x0c100003,
    NodeExpanding = 0x0c100005,
    NodeExpansionDeferred = 0x0c100006,
    NodeCollapsedNotification = 0x0c100007,
    NodeCollapseDeferred = 0x0c100008,
    DeferredNodeExpansion = 0x0c100009
};

const int DisabledConnectorColor = -1;
const unsigned short DottedConnectorStyle = 0x5555;
const unsigned short NodeOutsideTree = 0xffff;

short MeasureVisibleSubtree(CUITree* tree, UITreeNode* node)
{
    const bool expanded = (node->flags & NodeExpanded) != 0;
    const unsigned short depth = tree->GetNodeDepth(node);
    const short indentation = static_cast<short>(depth * tree->indentWidth);
    short width = static_cast<short>(indentation + tree->GetNodeWidth(node));
    if (expanded)
    {
        for (UITreeNode* child = node->firstChild; child; child = child->nextSibling)
        {
            const short childWidth = tree->GetSubtreeContentWidth(child);
            if (width < childWidth)
                width = childWidth;
        }
    }
    return width;
}

enum TreeNodeStateFlags
{
    NodeStateExpanded = 1,
    NodeStateCollapsed = 2,
    NodeStateSelected = 4,
    NodeExpansionFlags = NodeStateExpanded | NodeStateCollapsed
};

enum
{
    TreeInitialized = 0x10,
    TreeDrawConnectors = 0x10000000,
    TreeDrawSelection = 0x20000000,
    TreeHorizontalScrollFlags = 0x70000,
    TreeVerticalScrollFlags = 0xf0000
};

enum TreeInputMessages
{
    TreePointerMove = 1,
    TreePointerHover = 0x101,
    TreePrimaryPress = 0x111,
    TreeSecondaryPress = 0x113,
    TreeKeyPress = 0x201
};

const unsigned int TreeNodeContextNotification = 0xc100004;
const unsigned char TreeScratchInitialized = 1;

short MeasureRootContentWidth(CUITree& tree, UITreeNode* node)
{
    const bool expanded = (node->flags & NodeStateExpanded) != 0;
    const unsigned short depth = tree.GetNodeDepth(node);
    const unsigned short indentation = static_cast<unsigned short>(depth * tree.indentWidth);
    short width = static_cast<short>(indentation + tree.GetNodeWidth(node));
    if (expanded)
    {
        for (UITreeNode* child = node->firstChild; child; child = child->nextSibling)
        {
            const short childWidth = tree.GetSubtreeContentWidth(child);
            if (width < childWidth)
                width = childWidth;
        }
    }
    return width;
}

int SubtractTreeScrollDistance(int position, unsigned int distance)
{
    return static_cast<int>(static_cast<unsigned int>(position) - distance);
}

int AddTreeScrollDistance(int position, unsigned int distance)
{
    return static_cast<int>(static_cast<unsigned int>(position) + distance);
}

enum TreeNodeVisibilityFlags
{
    TreeNodeExpanded = 1,
    TreeNodeDescendantsHidden = 2,
    TreeNodeExpansionFlags = TreeNodeExpanded | TreeNodeDescendantsHidden
};

enum TreeInsertPosition
{
    TreeInsertBefore = 0x3764,
    TreeInsertAfter = 0x3765,
    TreeInsertFirstChild = 0x3766
};

const unsigned int TreeInitializeNotification = 0x02dfbdfb;
const unsigned int TreeAnimationNotification = 0x0c100009;
const unsigned int TreeFirstScrollNotification = 0x23432301;
const unsigned int TreeLastScrollNotification = 0x23432304;

unsigned int ClampTreeViewportRow(
    unsigned int firstRow, unsigned int visibleRows, unsigned int pageRows)
{
    if (static_cast<int>(firstRow) < 0)
    {
        return 0;
    }
    if (visibleRows < firstRow || visibleRows - firstRow < pageRows - 1u)
    {
        return visibleRows < pageRows - 1u ? 0u : visibleRows - pageRows + 1u;
    }
    return firstRow;
}

UITreeNode* FindTreeNodeAtVisibleRow(UITreeNode* node, unsigned int row)
{
    unsigned int index = 0;
    while (index < row)
    {
        unsigned int nextIndex = index + node->visibleDescendantCount + 1u;
        if (nextIndex > row)
        {
            node = node->firstChild;
            ++index;
        }
        else
        {
            node = node->nextSibling;
            index = nextIndex;
        }
        if (!node)
        {
            break;
        }
    }
    return node;
}

unsigned int CountVisibleRootRows(const UITreeNode* firstRoot)
{
    unsigned int rows = 0;
    for (const UITreeNode* node = firstRoot; node; node = node->nextSibling)
    {
        rows += node->visibleDescendantCount + 1u;
    }
    return rows;
}

UITreeNode* FindPreviousTreeSibling(UITreeNode* firstRoot, UITreeNode* node)
{
    UITreeNode* previous = node->parent ? node->parent->firstChild : firstRoot;
    while (previous->nextSibling != node)
    {
        previous = previous->nextSibling;
    }
    return previous;
}

bool IsInTreeSubtree(UITreeNode* node, const UITreeNode* subtreeRoot)
{
    for (UITreeNode* ancestor = node; ancestor; ancestor = ancestor->parent)
    {
        if (ancestor == subtreeRoot)
        {
            return true;
        }
    }
    return false;
}

unsigned int CountExpandedChildren(CUITree& tree, UITreeNode* node)
{
    unsigned int count = 0;
    if (node && !(node->flags & TreeNodeDescendantsHidden) && (node->flags & TreeNodeExpansionFlags))
    {
        for (UITreeNode* child = node->firstChild; child; child = child->nextSibling)
        {
            count += static_cast<CCommonTreeBox&>(tree).CountVisibleDescendants(child) + 1u;
        }
    }
    return count;
}

short MeasureExpandedSubtree(CUITree& tree, UITreeNode* node)
{
    if (!node)
    {
        return 0;
    }

    bool expanded = (node->flags & TreeNodeExpanded) != 0;
    short depth = static_cast<short>(tree.GetNodeDepth(node));
    short indentation = static_cast<short>(depth * tree.indentWidth);
    short width = static_cast<short>(indentation + tree.GetNodeWidth(node));
    if (expanded)
    {
        for (UITreeNode* child = node->firstChild; child; child = child->nextSibling)
        {
            width = stl::max(width, tree.GetSubtreeContentWidth(child));
        }
    }
    return width;
}

void AdvanceTreeExpansionAnimation(CUITree& tree, const WindowEvent& notification)
{
    ++tree.nodeExpansionPending;
    tree.Invalidate(tree.expandCollapseAnimationRect, 1);
    tree.desktop->owner->dispatcher->ProcessEvents();

    if (tree.nodeExpansionPending >= tree.expandCollapseFrameCount)
    {
        tree.expandCollapseAnimationRect = nullptr;
        UITreeNode* node = reinterpret_cast<UITreeNode*>(notification.firstParameter);
        if (tree.pendingNodeExpanded)
        {
            tree.ExpandNode(node, 0, 1);
        }
        else
        {
            tree.CollapseNode(node, 0, 1);
        }
        return;
    }

    unsigned int delay = tree.expandCollapseAnimationDuration /
        static_cast<unsigned int>(tree.expandCollapseFrameCount);
    tree.PostNotification(&tree, TreeAnimationNotification,
        notification.firstParameter, notification.secondParameter, delay);
}

enum TreeStyleFlag
{
    TreeHighlightSelection = 0x20000000
};

enum TreeNodeFlag
{
    NodeExpandable = NodeExpanded | NodeCollapsed
};

const int NoColor = -1;

enum TreeFlags
{
    kConnectorColorPending = 0x10
};

const unsigned int kExpandedTreeNode = 1u;

// The original sizes its buffers without the overflow check later compilers add to new[].
template<class T> static T* AllocateBuffer(unsigned int count)
{
    return static_cast<T*>(operator new[](count * sizeof(T)));
}
}

short CUITree::GetNodeWidth(void* node)
{
    return 0;
}

const char* CUITree::GetClassName()
{
    return g_cuiTreeClassName;
}

void* CUITree::CastTo(const char* className)
{
    if (className == g_cuiTreeClassName)
        return this;
    return CUIControl::CastTo(className);
}

CUITree::CUITree(unsigned int parentWindow, unsigned int initialBounds, unsigned int initialFlags,
                 unsigned int id, unsigned int notificationTargetId)
    : CUIControl(reinterpret_cast<CWindow*>(parentWindow), reinterpret_cast<const void*>(initialBounds),
                 initialFlags, id, notificationTargetId, nullptr)
{
    firstVisibleNode = nullptr;
    lastNotifiedNode = nullptr;
    selectedNode = nullptr;
    rootNodes = nullptr;
    contentLeftInset = 0;
    expandCollapseImage = nullptr;
    expandCollapseFrameCount = 0;
    expandCollapseAnimationDuration = 0;
    connectorBlue = 0;
    connectorGreen = 0;
    connectorRed = 0;
    connectorAlpha = 0;
    indentWidth = 1;
    rowHeight = 1;
    pendingNodeExpanded = 1;
    pageRows = 0;
    visibleNodeCount = 0;
    viewportRowOffset = 0;
    firstVisibleNodeDepth = 0;
    expandCollapseAnimationRect = nullptr;
    nodeExpansionPending = 0;
    maximumContentWidth = 0;
    verticalScroll = nullptr;
    horizontalScroll = nullptr;
    connectorLineColor = DisabledConnectorColor;
    connectorLineStyle = DottedConnectorStyle;
}

CUITree::~CUITree()
{
}

__declspec(noinline) void CCommonTreeBox::RecalculateVisibleDescendantCounts(void* node)
{
    UITreeNode* treeNode = static_cast<UITreeNode*>(node);
    if (!treeNode)
        return;

    if ((treeNode->flags & (NodeExpanded | NodeCollapsed)) == (NodeExpanded | NodeCollapsed))
        treeNode->flags &= ~NodeExpanded;

    for (UITreeNode* child = treeNode->firstChild; child; child = child->nextSibling)
        RecalculateVisibleDescendantCounts(child);

    unsigned int count = 0;
    if (!(treeNode->flags & NodeCollapsed) && (treeNode->flags & (NodeExpanded | NodeCollapsed)))
    {
        for (UITreeNode* child = treeNode->firstChild; child; child = child->nextSibling)
            count += 1u + CountVisibleDescendants(child);
    }
    treeNode->visibleDescendantCount = count;
}

const char* CCommonTreeBox::InitializeTree(void* roots, CBitmap* expansionImage, int tint, short newRowHeight,
    short newIndentWidth, short animationFrameCount, int unused, CUIScroll* vertical, CUIScroll* horizontal,
    short leftInset)
{
    if (!expansionImage || !newRowHeight || !animationFrameCount)
        return g_variantSelectionError;

    expandCollapseImage = expansionImage;
    expandCollapseFrameCount = animationFrameCount;
    indentWidth = newIndentWidth;
    rowHeight = newRowHeight;
    contentLeftInset = leftInset;
    verticalScroll = vertical;
    horizontalScroll = horizontal;
    rootNodes = static_cast<UITreeNode*>(roots);
    const short contentHeight = static_cast<short>(bounds[3] - bounds[1] + 1);
    firstVisibleNode = rootNodes;
    firstVisibleNodeDepth = 1;
    imageTint = tint;
    pageRows = contentHeight / newRowHeight + (contentHeight % newRowHeight != 0);

    ModifyFlags(TreeInitialized, 0, 1);
    for (UITreeNode* node = rootNodes; node; node = node->nextSibling)
    {
        if ((node->flags & NodeStateExpanded) && (node->flags & NodeStateCollapsed))
            node->flags &= ~NodeStateExpanded;
        for (UITreeNode* child = node->firstChild; child; child = child->nextSibling)
            RecalculateVisibleDescendantCounts(child);

        int descendants = 0;
        if (!(node->flags & NodeStateCollapsed) && (node->flags & NodeExpansionFlags))
        {
            for (UITreeNode* child = node->firstChild; child; child = child->nextSibling)
                descendants += 1 + CountVisibleDescendants(child);
        }
        node->visibleDescendantCount = descendants;

        const short width = MeasureRootContentWidth(*this, node);
        if (maximumContentWidth < width)
            maximumContentWidth = width;
        visibleNodeCount += node->visibleDescendantCount + 1;
    }

    if (horizontalScroll)
        horizontalScroll->ModifyFlags(TreeHorizontalScrollFlags, 0, 1);
    if (verticalScroll)
        verticalScroll->ModifyFlags(TreeVerticalScrollFlags, 0, 1);
    UpdateScrollRanges();
    Invalidate(nullptr, 1);
    return nullptr;
}

void CUITree::WalkVisibleRowsFromViewportStart(short rowCount)
{
    void* node = firstVisibleNode;
    for (unsigned short remaining = static_cast<unsigned short>(rowCount); node && remaining != 1; --remaining)
        node = GetNextVisibleNode(node, nullptr);
}

void* CUITree::GetNodeAtPoint(short x, short y)
{
    x = static_cast<short>(x - contentLeftInset);
    void* node = firstVisibleNode;
    if (!node || x < bounds[0] || x > bounds[2] || y < bounds[1] || y > bounds[3])
        return nullptr;

    const int distance = y - bounds[1];
    unsigned short depth = static_cast<unsigned short>(firstVisibleNodeDepth);
    int row = distance / rowHeight + (distance % rowHeight != 0);
    for (; node; --row)
    {
        if (static_cast<short>(row) == 1)
        {
            const int scrollOffset = horizontalScroll ? horizontalScroll->value : 0;
            const int contentStart = indentWidth * static_cast<short>(depth) - scrollOffset + bounds[0];
            return x < contentStart ? nullptr : node;
        }
        node = GetNextVisibleNode(node, &depth);
    }
    return nullptr;
}

unsigned short CUITree::GetNodeDepth(void* node)
{
    UITreeNode* current = static_cast<UITreeNode*>(node);
    if (!current)
        return 0;

    unsigned int depth = 1;
    while (current->parent)
    {
        current = current->parent;
        ++depth;
    }
    for (UITreeNode* root = static_cast<UITreeNode*>(rootNodes); root; root = root->nextSibling)
    {
        if (root == current)
            return static_cast<unsigned short>(depth);
    }
    return NodeOutsideTree;
}

void* CUITree::GetNextVisibleNode(void* node, unsigned short* depth)
{
    UITreeNode* current = static_cast<UITreeNode*>(node);
    if (!current)
        return nullptr;

    if (current->firstChild && !(current->flags & NodeCollapsed))
    {
        if (depth)
            *depth = GetNodeDepth(current->firstChild);
        return current->firstChild;
    }
    while (!current->nextSibling)
    {
        current = current->parent;
        if (!current)
            return nullptr;
    }
    if (depth)
        *depth = GetNodeDepth(current->nextSibling);
    return current->nextSibling;
}

int CUITree::ContainsNode(void* node)
{
    UITreeNode* current = static_cast<UITreeNode*>(node);
    if (!current)
        return false;
    while (current->parent)
        current = current->parent;
    for (UITreeNode* root = static_cast<UITreeNode*>(rootNodes); root; root = root->nextSibling)
    {
        if (root == current)
            return true;
    }
    return false;
}

void CUITree::AdjustAncestorVisibleDescendantCounts(void* node, int delta)
{
    UITreeNode* current = static_cast<UITreeNode*>(node);
    if (!current)
        return;
    for (UITreeNode* ancestor = current->parent; ancestor; ancestor = ancestor->parent)
        ancestor->visibleDescendantCount += delta;
}

short CUITree::RecalculateMaximumContentWidth()
{
    void* node = rootNodes;
    if (!node)
        return 0;

    maximumContentWidth = 0;
    unsigned short depth = 1;
    do
    {
        const short width = GetNodeWidth(node);
        const short indentedWidth = static_cast<short>(width + static_cast<short>(depth) * indentWidth);
        if (maximumContentWidth < indentedWidth)
            maximumContentWidth = indentedWidth;
        node = GetNextVisibleNode(node, &depth);
    } while (node);
    return maximumContentWidth;
}

void CUITree::NotifyNodeChange(void* node)
{
    if (!node || node == lastNotifiedNode)
        return;
    lastNotifiedNode = static_cast<UITreeNode*>(node);
    NotifyControl(targetId, NodeChanged, reinterpret_cast<unsigned int>(node), 0, 0);
}

void CUITree::SelectNode(void* node)
{
    UITreeNode* selected = static_cast<UITreeNode*>(node);
    if (!selected)
        return;
    if (selected != selectedNode)
        NotifyControl(targetId, NodeSelectionChanging, reinterpret_cast<unsigned int>(selected), 0, 0);
    if (selectedNode)
        static_cast<UITreeNode*>(selectedNode)->flags &= ~NodeSelected;
    selectedNode = selected;
    selected->flags |= NodeSelected;
    NotifyControl(targetId, NodeSelectionChanged, reinterpret_cast<unsigned int>(selected), 0, 0);
    Invalidate(nullptr, 1);
}

__declspec(noinline) int CCommonTreeBox::CountVisibleDescendants(void* node)
{
    UITreeNode* treeNode = static_cast<UITreeNode*>(node);
    if (!treeNode || (treeNode->flags & NodeCollapsed) ||
        !(treeNode->flags & (NodeExpanded | NodeCollapsed)))
        return 0;

    unsigned int count = 0;
    for (UITreeNode* child = treeNode->firstChild; child; child = child->nextSibling)
        count += 1u + CountVisibleDescendants(child);
    return static_cast<int>(count);
}

short CUITree::GetSubtreeContentWidth(void* node)
{
    UITreeNode* subtreeRoot = static_cast<UITreeNode*>(node);
    if (!subtreeRoot)
        return 0;
    const bool expanded = (subtreeRoot->flags & NodeExpanded) != 0;
    const unsigned short depth = GetNodeDepth(node);
    const short indentation = static_cast<short>(depth * indentWidth);
    short width = static_cast<short>(indentation + GetNodeWidth(node));
    if (expanded)
    {
        for (UITreeNode* child = subtreeRoot->firstChild; child; child = child->nextSibling)
        {
            const short childWidth = GetSubtreeContentWidth(child);
            if (width < childWidth)
                width = childWidth;
        }
    }
    return width;
}

void CUITree::ExpandNode(void* node, int deferred, int redraw)
{
    UITreeNode* expandedNode = static_cast<UITreeNode*>(node);
    if (!expandedNode || (expandedNode->flags & NodeExpanded))
        return;

    const unsigned int nodeArgument = reinterpret_cast<unsigned int>(node);
    if (deferred)
    {
        pendingNodeExpanded = 1;
        nodeExpansionPending = 1;
        SubmitTimedEvent(reinterpret_cast<unsigned int>(this), DeferredNodeExpansion,
                         nodeArgument, 0, 0);
        NotifyControl(targetId, NodeExpansionDeferred, nodeArgument, 0, 0);
        return;
    }
    NotifyControl(targetId, NodeExpanding, nodeArgument, 0, -1);
    if (!ContainsNode(node))
        return;

    expandedNode->flags = (expandedNode->flags & ~NodeCollapsed) | NodeExpanded;
    for (UITreeNode* child = expandedNode->firstChild; child; child = child->nextSibling)
        static_cast<CCommonTreeBox*>(this)->RecalculateVisibleDescendantCounts(child);

    unsigned int count = 0;
    if (!(expandedNode->flags & NodeCollapsed) && (expandedNode->flags & (NodeExpanded | NodeCollapsed)))
    {
        for (UITreeNode* child = expandedNode->firstChild; child; child = child->nextSibling)
            count += 1u + static_cast<CCommonTreeBox*>(this)->CountVisibleDescendants(child);
    }
    expandedNode->visibleDescendantCount = count;
    AdjustAncestorVisibleDescendantCounts(node, static_cast<int>(count));
    visibleNodeCount += expandedNode->visibleDescendantCount;

    const bool expanded = (expandedNode->flags & NodeExpanded) != 0;
    const unsigned short depth = GetNodeDepth(node);
    const unsigned short indentation = static_cast<unsigned short>(depth * indentWidth);
    short width = static_cast<short>(indentation + GetNodeWidth(node));
    if (expanded)
    {
        for (UITreeNode* child = expandedNode->firstChild; child; child = child->nextSibling)
        {
            const short childWidth = GetSubtreeContentWidth(child);
            if (width < childWidth)
                width = childWidth;
        }
    }
    if (width > maximumContentWidth)
        maximumContentWidth = width;
    UpdateScrollRanges();
    if (redraw)
        Invalidate(nullptr, 1);
}

void CUITree::CollapseNode(void* node, int deferred, int redraw)
{
    UITreeNode* collapsedNode = static_cast<UITreeNode*>(node);
    if (!collapsedNode || (collapsedNode->flags & NodeCollapsed))
        return;

    const unsigned int nodeArgument = reinterpret_cast<unsigned int>(node);
    if (deferred)
    {
        pendingNodeExpanded = 0;
        nodeExpansionPending = 1;
        SubmitTimedEvent(reinterpret_cast<unsigned int>(this), DeferredNodeExpansion,
                         nodeArgument, 0, 0);
        NotifyControl(targetId, NodeCollapseDeferred, nodeArgument, 0, 0);
        return;
    }
    unsigned int removedCount = 0;
    if (collapsedNode->flags & (NodeExpanded | NodeCollapsed))
    {
        for (UITreeNode* child = collapsedNode->firstChild; child; child = child->nextSibling)
            removedCount += static_cast<unsigned int>(static_cast<CCommonTreeBox*>(this)->CountVisibleDescendants(child)) + 1;
    }
    visibleNodeCount -= removedCount;
    collapsedNode->visibleDescendantCount -= removedCount;
    AdjustAncestorVisibleDescendantCounts(node, static_cast<int>(0u - removedCount));

    const short width = MeasureVisibleSubtree(this, collapsedNode);
    collapsedNode->flags = (collapsedNode->flags & ~NodeExpanded) | NodeCollapsed;
    if (width >= maximumContentWidth)
        RecalculateMaximumContentWidth();
    NotifyControl(targetId, NodeCollapsedNotification, nodeArgument, 0, -1);
    if (!ContainsNode(node))
        return;
    UpdateScrollRanges();
    if (redraw)
        Invalidate(nullptr, 1);
}

void CUITree::RefreshParentNode(UITreeNode* node, int redraw)
{
    if (!node)
    {
        return;
    }
    RefreshParentNode(node->parent, 0);
    ExpandNode(node->parent, 0, redraw);
}

void CUITree::UpdateScrollRanges()
{
    if (verticalScroll)
    {
        int oldPosition = verticalScroll->value;
        unsigned int totalRows = CountVisibleRootRows(rootNodes);

        unsigned int rowsPerPage = static_cast<unsigned int>(pageRows);
        int maximum = totalRows < rowsPerPage - 1u ? 0 : static_cast<int>(totalRows - rowsPerPage + 1u);
        verticalScroll->SetRange(0, maximum, pageRows, 1, 1);
        verticalScroll->SetValue(stl::min(verticalScroll->value, maximum), 1);
        ScrollToRow(oldPosition, 0, 0);
        verticalScroll->Invalidate(nullptr, 1);
    }

    if (horizontalScroll)
    {
        short maximum = stl::max<short>(0,
            static_cast<short>(maximumContentWidth - bounds[2] + contentLeftInset + bounds[0] - 1));
        short pageWidth = static_cast<short>(bounds[2] - bounds[0] + 1);
        horizontalScroll->SetRange(0, maximum, pageWidth, 1, 1);
    }
}

const char* CUITree::DetachNode(UITreeNode* node)
{
    if (!ContainsNode(node))
    {
        return g_variantSelectionError;
    }

    if (node == firstVisibleNode)
    {
        firstVisibleNode = node->nextSibling;
        firstVisibleNodeDepth = firstVisibleNode ? GetNodeDepth(firstVisibleNode) : 0;
    }

    if (IsInTreeSubtree(lastNotifiedNode, node))
    {
        lastNotifiedNode = nullptr;
    }
    if (IsInTreeSubtree(selectedNode, node))
    {
        selectedNode = nullptr;
    }

    unsigned int removedCount = CountExpandedChildren(*this, node);
    visibleNodeCount -= removedCount;
    node->visibleDescendantCount -= removedCount;
    AdjustAncestorVisibleDescendantCounts(node, static_cast<int>(0u - removedCount));

    if (MeasureExpandedSubtree(*this, node) >= maximumContentWidth)
    {
        RecalculateMaximumContentWidth();
    }

    UITreeNode* parentNode = node->parent;
    if (parentNode && parentNode->firstChild == node)
    {
        parentNode->firstChild = node->nextSibling;
    }
    else if (node == rootNodes)
    {
        rootNodes = node->nextSibling;
    }
    else
    {
        FindPreviousTreeSibling(rootNodes, node)->nextSibling = node->nextSibling;
    }

    UpdateScrollRanges();
    return nullptr;
}

const char* CUITree::InsertNode(UITreeNode* node, UITreeNode* anchor, short position)
{
    if (!ContainsNode(anchor) && rootNodes)
    {
        return g_variantSelectionError;
    }
    if (!node)
    {
        return nullptr;
    }

    if (!rootNodes)
    {
        rootNodes = node;
        firstVisibleNode = node;
    }
    else
    {
        switch (position)
        {
        case TreeInsertBefore:
        {
            node->nextSibling = anchor;
            UITreeNode* parentNode = anchor->parent;
            if (parentNode && parentNode->firstChild == anchor)
            {
                parentNode->firstChild = node;
            }
            else if (rootNodes == anchor)
            {
                rootNodes = node;
            }
            else
            {
                FindPreviousTreeSibling(rootNodes, anchor)->nextSibling = node;
            }
            node->parent = anchor->parent;
            break;
        }
        case TreeInsertAfter:
            node->nextSibling = anchor->nextSibling;
            anchor->nextSibling = node;
            node->parent = anchor->parent;
            break;
        case TreeInsertFirstChild:
            node->nextSibling = anchor->firstChild;
            node->parent = anchor;
            anchor->firstChild = node;
            break;
        default:
            return g_variantSelectionError;
        }
    }

    if ((node->flags & TreeNodeExpanded) && (node->flags & TreeNodeDescendantsHidden))
    {
        node->flags &= ~TreeNodeExpanded;
    }
    for (UITreeNode* child = node->firstChild; child; child = child->nextSibling)
    {
        static_cast<CCommonTreeBox*>(this)->RecalculateVisibleDescendantCounts(child);
    }

    unsigned int count = CountExpandedChildren(*this, node);
    node->visibleDescendantCount = count;
    if (!node->parent)
    {
        count = 1;
    }
    else if (node->parent->flags & TreeNodeExpanded)
    {
        ++count;
    }
    else
    {
        count = 0;
    }

    AdjustAncestorVisibleDescendantCounts(node, static_cast<int>(count));
    visibleNodeCount += count;
    if (count)
    {
        short width = MeasureExpandedSubtree(*this, node);
        if (width > maximumContentWidth)
        {
            maximumContentWidth = width;
        }
    }

    UpdateScrollRanges();
    return nullptr;
}

int CUITree::GetNodeIndex(UITreeNode* node)
{
    if (!ContainsNode(node))
    {
        return -1;
    }

    unsigned int index = 0;
    for (UITreeNode* ancestor = node; ancestor; ancestor = ancestor->parent)
    {
        UITreeNode* sibling = ancestor->parent ? ancestor->parent->firstChild : rootNodes;
        while (sibling && sibling != ancestor)
        {
            sibling = sibling->nextSibling;
            index += 1u + (sibling ? sibling->visibleDescendantCount : 0u);
        }
    }
    return static_cast<int>(index);
}

void CUITree::ScrollToRow(int row, int rowOffset, int updateScrollControl)
{
    unsigned int requestedRow = static_cast<unsigned int>(row) - static_cast<unsigned int>(rowOffset);
    unsigned int firstRow = ClampTreeViewportRow(requestedRow, visibleNodeCount, static_cast<unsigned int>(pageRows));
    UITreeNode* node = FindTreeNodeAtVisibleRow(rootNodes, firstRow);
    firstVisibleNode = node;
    firstVisibleNodeDepth = GetNodeDepth(node);
    if (verticalScroll && updateScrollControl)
    {
        verticalScroll->SetValue(static_cast<int>(firstRow), 1);
    }
    Invalidate(nullptr, 1);
}

void CUITree::ScrollToNode(UITreeNode* node, int rowOffset, int updateScrollControl)
{
    int index = GetNodeIndex(node);
    if (index == -1)
    {
        return;
    }
    ScrollToRow(index, rowOffset, updateScrollControl);
}

void CUITree::HandleInputMessage(unsigned int message, unsigned int argument)
{
    const Point16* position = reinterpret_cast<const Point16*>(argument);
    if (message == TreePointerMove || message == TreePointerHover)
    {
        void* node = GetNodeAtPoint(position->x, position->y);
        NotifyNodeChange(node);
    }
    else if (message == TreePrimaryPress)
    {
        if (desktop->GetFocus() != this)
            desktop->SetFocus(this);
        if (position->x >= bounds[0] + contentLeftInset)
        {
            UITreeNode* node = static_cast<UITreeNode*>(GetNodeAtPoint(position->x, position->y));
            if (node)
            {
                SelectNode(node);
            }
            else
            {
                if (!(g_treeScratchInitializationFlags & TreeScratchInitialized))
                {
                    g_treeScratchInitializationFlags |= TreeScratchInitialized;
                    atexit(ReturnFromTreeScratchExitCallback);
                }
                Rect16& expansionBounds = g_treeExpandCollapseAnimationRect;
                const int frameWidth = expandCollapseImage->width / expandCollapseFrameCount;
                expansionBounds.top = bounds[1];
                expansionBounds.left = bounds[0];
                expansionBounds.bottom = static_cast<short>(expandCollapseImage->height + bounds[1] - 1);
                expansionBounds.right = static_cast<short>(frameWidth + static_cast<unsigned short>(bounds[0]) - 1);
                const int distance = position->y - bounds[1];
                const int row = distance / rowHeight + (distance % rowHeight != 0);
                node = firstVisibleNode;
                unsigned short depth = firstVisibleNodeDepth;
                for (int remaining = row; node && static_cast<short>(remaining) != 1; --remaining)
                    node = static_cast<UITreeNode*>(GetNextVisibleNode(node, &depth));

                if (node && (node->flags & NodeExpansionFlags))
                {
                    const int scrollOffset = horizontalScroll ? horizontalScroll->value : 0;
                    const int extraY = rowHeight -
                        static_cast<short>(expansionBounds.bottom - expansionBounds.top + 1);
                    const int centerY = extraY > 0 ? extraY / 2 : 0;
                    const int extraX = indentWidth -
                        static_cast<short>(expansionBounds.right - expansionBounds.left + 1);
                    const int centerX = extraX > 0 ? extraX / 2 : 0;
                    const short offsetY = static_cast<short>((row - 1) * rowHeight + centerY);
                    const short offsetX = static_cast<short>((static_cast<short>(depth) - 1) * indentWidth -
                        scrollOffset + contentLeftInset + centerX);
                    expansionBounds.top = static_cast<short>(expansionBounds.top + offsetY);
                    expansionBounds.bottom = static_cast<short>(expansionBounds.bottom + offsetY);
                    expansionBounds.right = static_cast<short>(expansionBounds.right + offsetX);
                    expansionBounds.left = static_cast<short>(expansionBounds.left + offsetX);
                    if (position->x >= expansionBounds.left && position->x <= expansionBounds.right &&
                        position->y >= expansionBounds.top && position->y <= expansionBounds.bottom)
                    {
                        expandCollapseAnimationRect = &expansionBounds;
                        if (node->flags & NodeExpanded)
                            CollapseNode(node, 1, 1);
                        else
                            ExpandNode(node, 1, 1);
                    }
                }
            }
        }
    }
    else if (message == TreeSecondaryPress)
    {
        void* node = GetNodeAtPoint(position->x, position->y);
        if (node)
            NotifyControl(targetId, TreeNodeContextNotification, reinterpret_cast<unsigned int>(node), 0, 0);
    }
    CUIControl::HandleInputMessage(message, argument);
}

void ReturnFromTreeScratchExitCallback()
{
}

int CUITree::HandleEvent(void* event)
{
    WindowEvent* notification = static_cast<WindowEvent*>(event);
    if (notification->notificationCode == TreeInitializeNotification)
    {
        if (verticalScrollId && !verticalScroll)
        {
            verticalScroll = static_cast<CUIScroll*>(parent->FindChildById(verticalScrollId));
        }
        if (horizontalScrollId && !horizontalScroll)
        {
            horizontalScroll = static_cast<CUIScroll*>(parent->FindChildById(horizontalScrollId));
        }
        UpdateScrollRanges();
    }
    else if (notification->notificationCode == TreeAnimationNotification)
    {
        AdvanceTreeExpansionAnimation(*this, *notification);
    }
    else if (notification->notificationCode >= TreeFirstScrollNotification &&
        notification->notificationCode <= TreeLastScrollNotification && notification->source)
    {
        if (notification->source == verticalScroll)
        {
            ScrollToRow(static_cast<short>(notification->firstParameter), 0, 0);
        }
        else if (notification->source == horizontalScroll)
        {
            Invalidate(nullptr, 1);
        }
    }

    return CUIControl::HandleEvent(event);
}

void CUITree::HandleKeyEvent(unsigned int message, unsigned int key, unsigned int keyData)
{
    if (message == TreeKeyPress)
    {
        switch (static_cast<unsigned short>(key))
        {
        case VK_PRIOR:
            if (verticalScroll)
                ScrollToRow(SubtractTreeScrollDistance(verticalScroll->value, pageRows), 0, 1);
            break;
        case VK_NEXT:
            if (verticalScroll)
                ScrollToRow(AddTreeScrollDistance(verticalScroll->value, pageRows), 0, 1);
            break;
        case VK_END:
            if (horizontalScroll)
            {
                horizontalScroll->SetValue(horizontalScroll->buttonsImage, 1);
                Invalidate(nullptr, 1);
            }
            break;
        case VK_HOME:
            if (horizontalScroll)
            {
                horizontalScroll->SetValue(horizontalScroll->minimum, 1);
                Invalidate(nullptr, 1);
            }
            break;
        case VK_LEFT:
            if (horizontalScroll)
            {
                horizontalScroll->SetValue(
                    SubtractTreeScrollDistance(horizontalScroll->value, horizontalScroll->smallStep), 1);
                Invalidate(nullptr, 1);
            }
            break;
        case VK_UP:
            if (verticalScroll)
                ScrollToRow(SubtractTreeScrollDistance(verticalScroll->value, 1), 0, 1);
            break;
        case VK_RIGHT:
            if (horizontalScroll)
            {
                horizontalScroll->SetValue(
                    AddTreeScrollDistance(horizontalScroll->value, horizontalScroll->smallStep), 1);
                Invalidate(nullptr, 1);
            }
            break;
        case VK_DOWN:
            if (verticalScroll)
                ScrollToRow(AddTreeScrollDistance(verticalScroll->value, 1), 0, 1);
            break;
        }
    }
    CUIControl::HandleKeyEvent(message, key, keyData);
}

// Compiler gap: not proven equal to the original (different: 37 of 269 trials agree. First difference: call #0 to 1002c300: stack argument 2 is 0x2000000 in the original, 0x0 in the rebuilt). The game runs the original machine code for this function.
void CUITree::DrawNodeRow(void* surface, void* node, int depth, int row)
{
    const UITreeNode* item = static_cast<UITreeNode*>(node);
    if (!item)
        return;

    CDC* context = static_cast<CDC*>(surface);
    const int scrollOffset = horizontalScroll ? horizontalScroll->value : 0;
    const unsigned short left =
        static_cast<unsigned short>(bounds[0] + contentLeftInset - scrollOffset + indentWidth * (depth - 1));
    const unsigned short top = static_cast<unsigned short>(bounds[1] + rowHeight * (row - 1));
    const unsigned short right = static_cast<unsigned short>(left + indentWidth);
    if (HasFlags(TreeDrawConnectors))
    {
        const unsigned short bottom = static_cast<unsigned short>(top + rowHeight);
        const int middle = (static_cast<short>(top) + static_cast<short>(bottom)) / 2;
        const int lineTop = item->parent ? top : middle;
        const int lineBottom = item->parent && item->nextSibling ? bottom : middle;
        unsigned short centerX = static_cast<unsigned short>(left + indentWidth / 2);
        context->DrawLine(centerX, lineTop, centerX, lineBottom, connectorLineColor, connectorLineStyle);
        context->DrawLine(centerX, middle, right, middle, connectorLineColor, connectorLineStyle);
        for (const UITreeNode* ancestor = item->parent; ancestor; ancestor = ancestor->parent)
        {
            centerX -= indentWidth;
            if (ancestor->parent && ancestor->nextSibling)
                context->DrawLine(centerX, top, centerX, bottom, connectorLineColor, connectorLineStyle);
        }
    }

    if (item->flags & NodeExpandable)
    {
        CBitmap* image = expandCollapseImage;
        const short frameWidth = static_cast<short>(image->width / expandCollapseFrameCount);
        const unsigned short frameX = static_cast<unsigned short>(left + (indentWidth - frameWidth) / 2);
        const unsigned short frameY = static_cast<unsigned short>(top + (rowHeight - image->height) / 2);
        const int sourceX = (item->flags & NodeCollapsed) ? 0 : image->width - frameWidth;
        context->DrawBitmapRegion(image, frameX, frameY, frameWidth, image->height + 1, sourceX, 0, imageTint, 0);
    }
    DrawNode(node, surface, right, top);
}

// Compiler gap: not proven equal to the original (different: 108 of 269 trials agree. First difference: call #3 to 00000000: stack argument 3 is 0x10040000 in the original, 0x0 in the rebuilt). The game runs the original machine code for this function.
void CUITree::Draw(void* renderer, Rect16* bounds)
{
    if (!expandCollapseImage)
    {
        return;
    }

    CDC* drawingContext = static_cast<CDC*>(renderer);
    if (HasFlags(kConnectorColorPending))
    {
        drawingContext->LocalToSurface(&connectorRed, &connectorLineColor);
        ModifyFlags(0, kConnectorColorPending, 0);
    }

    if (expandCollapseAnimationRect)
    {
        const Rect16& target = *expandCollapseAnimationRect;
        int sourceX = (nodeExpansionPending - 1) * expandCollapseImage->width / expandCollapseFrameCount;
        int width = static_cast<unsigned short>(target.right - target.left) + 1;
        int height = static_cast<unsigned short>(target.bottom - target.top) + 1;
        drawingContext->DrawBitmapRegion(expandCollapseImage, target.left, target.top, width, height, sourceX, 0,
            imageTint, 0);
    }

    void* node = firstVisibleNode;
    unsigned short depth = firstVisibleNodeDepth;
    for (unsigned short row = 1; node && row <= pageRows; ++row)
    {
        DrawNodeRow(renderer, node, depth, row);
        node = GetNextVisibleNode(node, &depth);
    }
}

void CUITree::SetBounds(const void* newBounds, int redraw, int moveChildren)
{
    CWindow::SetBounds(newBounds, redraw, moveChildren);
    short height = static_cast<short>(bounds[3] - bounds[1] + 1);
    pageRows = (static_cast<int>(height) - 1) / rowHeight + 1;

    for (UITreeNode* node = rootNodes; node; node = node->nextSibling)
    {
        bool includeChildren = (node->flags & kExpandedTreeNode) != 0;
        unsigned short depth = GetNodeDepth(node);
        unsigned short indentation = static_cast<unsigned short>(depth * indentWidth);
        short nodeWidth = GetNodeWidth(node);
        short extent = static_cast<short>(indentation + nodeWidth);

        if (includeChildren)
        {
            for (UITreeNode* child = node->firstChild; child; child = child->nextSibling)
            {
                short childExtent = GetSubtreeContentWidth(child);
                if (extent < childExtent)
                {
                    extent = childExtent;
                }
            }
        }

        if (extent > maximumContentWidth)
        {
            maximumContentWidth = extent;
        }
    }

    UpdateScrollRanges();
}

const char* CCommonTreeBox::GetClassName()
{
    return g_commonTreeBoxClassName;
}

void* CCommonTreeBox::CastTo(const char* className)
{
    if (className == g_commonTreeBoxClassName || className == g_cuiTreeClassName)
        return this;
    return CUIControl::CastTo(className);
}

CCommonTreeBox::CCommonTreeBox(unsigned int parentWindow, unsigned int initialBounds,
    unsigned int initialFlags, unsigned int id, unsigned int notificationTarget)
    : CUITree(parentWindow, initialBounds, initialFlags, id, notificationTarget),
      selectionBackgroundSourceColor(0x808080), selectionBackgroundColor(-1), textSourceColor(0),
      imageOffsetX(0), imageOffsetY(0), textOffsetX(2), textOffsetY(0)
{
    imageTint = -1;
}

const char* CCommonTreeBox::InitializeTree(IndexedResourceReader* treeFont, void* roots, CBitmap* expansionImage,
    int tint, short newRowHeight, short newIndentWidth, short animationFrameCount, int unused,
    CUIScroll* vertical, CUIScroll* horizontal, short leftInset)
{
    font = treeFont;
    return InitializeTree(roots, expansionImage, tint, newRowHeight, newIndentWidth, animationFrameCount, unused,
        vertical, horizontal, leftInset);
}

void CCommonTreeBox::Draw(void* renderer, Rect16* drawBounds)
{
    if (HasFlags(TreeVisible))
    {
        CDC* context = static_cast<CDC*>(renderer);
        context->LocalToSurface(&selectionBackgroundSourceColor, &selectionBackgroundColor);
        context->LocalToSurface(&textSourceColor, &textColor);
    }
    CUITree::Draw(renderer, drawBounds);
}

void CCommonTreeBox::DrawNode(void* node, void* renderer, short x, short y)
{
    const UITreeNode* item = static_cast<UITreeNode*>(node);
    CDC* context = static_cast<CDC*>(renderer);
    CBitmap* image = item->image;
    const unsigned short imageX = static_cast<unsigned short>(imageOffsetX + x);
    const unsigned short imageY = static_cast<unsigned short>(imageOffsetY + y);
    if (!font || !item->text)
    {
        if (image)
            context->DrawBitmapRegion(image, imageX, imageY, static_cast<unsigned short>(image->width),
                static_cast<unsigned short>(image->height), 0, 0, imageTint, 0);
        return;
    }

    const int length = CountUtf8Characters(item->text);
    const unsigned int capacity = length + 1;
    unsigned short* characters = AllocateBuffer<unsigned short>(capacity);
    DecodeUtf8ToUcs2(characters, length, item->text, length);
    characters[length] = 0;
    int* positions = AllocateBuffer<int>(capacity);
    unsigned short* glyphs = AllocateBuffer<unsigned short>(capacity);
    stl::fill(positions, positions + capacity, 0);
    stl::fill(glyphs, glyphs + capacity, 0);
    font->LayoutText(characters, length, glyphs, 0, positions, 0, 0, capacity);

    const int imageAdvance = image ? image->width + imageOffsetX : 0;
    if (HasFlags(TreeHighlightSelection) && (item->flags & NodeSelected) && selectionBackgroundColor != NoColor)
    {
        short height = image ? static_cast<short>(image->height + imageOffsetY) : 0;
        float metrics[14];
        font->CopySelectedEntryIntegersAsFloats(metrics);
        const short textHeight = static_cast<short>(static_cast<int>(metrics[4] + metrics[0]));
        if (textHeight > height)
            height = textHeight;

        Rect16 highlight;
        highlight.left = static_cast<short>(textOffsetX + imageAdvance + x);
        highlight.top = static_cast<short>(textOffsetY + y);
        highlight.right = static_cast<short>(highlight.left + positions[length] - 1);
        highlight.bottom = static_cast<short>(highlight.top + height - 1);
        context->FillRect(&highlight, selectionBackgroundColor);
    }

    if (image)
        context->DrawBitmapRegion(image, imageX, imageY, static_cast<unsigned short>(image->width),
            static_cast<unsigned short>(image->height), 0, 0, imageTint, 0);
    if (textColor != NoColor)
    {
        const short textX = static_cast<short>(textOffsetX + x + imageAdvance);
        for (int index = 0; index < length; ++index)
            font->DrawGlyph(renderer, textX + positions[index], textOffsetY + y, glyphs[index], textColor);
    }
    delete[] positions;
    delete[] glyphs;
    delete[] characters;
}

short CCommonTreeBox::GetNodeWidth(void* node)
{
    UITreeNode* item = static_cast<UITreeNode*>(node);
    short width = item->image ? static_cast<short>(item->image->width + imageOffsetX) : 0;
    IndexedResourceReader* nodeFont = font;
    if (nodeFont && item->text)
    {
        const unsigned char* text = item->text;
        int length = CountUtf8Characters(text);
        unsigned int capacity = length + 1;
        TreeTextBuffers buffers(capacity);
        DecodeUtf8ToUcs2(buffers.characters, length, text, length);
        buffers.characters[length] = 0;
        buffers.AllocatePositions(capacity, false);
        nodeFont->LayoutText(buffers.characters, length, nullptr, 0, buffers.positions, 0, 0, capacity);
        width = static_cast<short>(width + static_cast<unsigned short>(
            static_cast<unsigned short>(buffers.positions[length]) + textOffsetX));
    }
    return width;
}
