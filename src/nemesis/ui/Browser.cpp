#include "ui/Browser.h"

#include "base/Geometry.h"
#include "base/IntrusiveList.h"
#include "base/Object.h"
#include "base/Strings.h"
#include "editor/MapEditorGame.h"
#include "editor/MapToolsDialog.h"
#include "editor/TerrainPaintTool.h"
#include "editor/ToolWindow.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "graphics/Bitmap.h"
#include "resource/Browseable.h"
#include "resource/HandleObject.h"
#include "resource/IndexedResourceReader.h"
#include "ui/Control.h"
#include "ui/ControlDefinitionLoader.h"
#include "ui/Dialog.h"
#include "ui/MultiplayerLobby.h"
#include "ui/PropertyDialog.h"
#include "ui/ScrollControl.h"
#include "ui/Tree.h"
#include "ui/Window.h"
#include "world/MapObject.h"

#include "stl/string.h"

namespace
{
enum BrowseablePlacement
{
    InsertAsChild = 3
};

enum BrowserNodeFlags
{
    BrowserNodeSelected = 4
};

enum BrowserResourceType
{
    BrowserImageResource = 9,
    BrowserFontResource = 13
};

enum
{
    ExplorerTreeFlags = 0x30000003,
    ExplorerTreeControlId = 0x100fa,
    BitmapResource = 25,
    FontResource = 13,
    ExplorerResourceSize = -1,
    ExplorerTextSourceColor = 0,
    ExplorerSelectionBackgroundSourceColor = 0x00a4a4a4,
    ExplorerInitialImageTint = 0,
    ExplorerInitialRowHeight = 16,
    ExplorerRowHeight = 18,
    ExplorerIndentWidth = 8,
    ExplorerExpansionFrames = 2,
    ExplorerTextOffsetX = 4,
    ExplorerTextOffsetY = 2,
    ExplorerContentLeftInset = 2,
    ExplorerExtraIndent = 3,
    ExplorerImageTint = -1
};

class ExplorerBrowserControl : public CBrowser, public CCommonTreeBox
{
public:
    virtual const char* GetClassName() = 0;
    virtual void* CastTo(const char* className) = 0;
};

class BrowseableLinkOwner : public CObject, public BrowseableTreeLinks
{
};

CBrowseable* BrowseableFromLinks(BrowseableTreeLinks* links)
{
    if (!links)
    {
        return nullptr;
    }
    BrowseableLinkOwner* owner = static_cast<BrowseableLinkOwner*>(links);
    return static_cast<CBrowseable*>(static_cast<CObject*>(owner));
}

SortableList* BrowseableChildList(CBrowseable* node)
{
    return node ? reinterpret_cast<SortableList*>(&node->treeLinks) : nullptr;
}

void CopyExplorerPlaceholderLayout(ExplorerBrowserControl& tree, const CUIControl* placeholder)
{
    tree.controlId = ExplorerTreeControlId;
    tree.verticalScrollId = placeholder->targetId;
    tree.leftResizeWeight = placeholder->leftResizeWeight;
    tree.widthResizeWeight = placeholder->widthResizeWeight;
    tree.rightResizeWeight = placeholder->rightResizeWeight;
    tree.topResizeWeight = placeholder->topResizeWeight;
    tree.heightResizeWeight = placeholder->heightResizeWeight;
    tree.bottomResizeWeight = placeholder->bottomResizeWeight;
}

enum TreeInsertionCommand
{
    TreeInsertBefore = 0x3764,
    TreeInsertAfter = 0x3765,
    TreeInsertChild = 0x3766
};

enum
{
    BrowseableExpanded = 1,
    BrowseableHasChildren = 2,
    BrowseablePropertyDialogOpen = 4
};

enum TreeNodePlacement
{
    TreeInsertFirst = 0x3764,
    TreeInsertAsChild = 0x3766
};

CBrowseable* BrowseableFromTreeNode(UITreeNode* node)
{
    if (!node)
        return nullptr;
    BrowseableLinkOwner* owner = static_cast<BrowseableLinkOwner*>(reinterpret_cast<BrowseableTreeLinks*>(node));
    return static_cast<CBrowseable*>(static_cast<CObject*>(owner));
}

enum
{
    PlaceFirst = 0,
    PlaceAfter = 1,
    PlaceAsFirstChild = 2,
    PlaceAsLastChild = 3
};

UITreeNode* GetTreeNode(CBrowseable* node)
{
    return node ? reinterpret_cast<UITreeNode*>(&node->treeLinks) : nullptr;
}

// Out of line so that the null check is kept although the node has been used before.
__declspec(noinline) CUITreeBrowseable* AsTreeBrowseable(CBrowseable* node)
{
    return node ? static_cast<CUITreeBrowseable*>(node->CastTo(kTreeBrowseableClassName)) : 0;
}

CBrowseable* BrowseableFromTreeNode(void* node)
{
    return node ? CONTAINING_RECORD(node, CBrowseable, treeLinks) : nullptr;
}

// The pointer message that opens or closes a node with children; its argument points to the position.
const unsigned int kNodeToggleMessage = 0x111;

// Set in a node's flags while its children are shown.
const unsigned int kNodeExpandedFlag = 1;

enum
{
    ExplorerBitmapResource = 25,
    ExplorerFontResource = 13,
    ExplorerSelectionColor = 0x00a4a4a4
};

struct ExplorerTreeResources
{
    union
    {
        const char* configuration;
        CBitmap* expansionImage;
    };
    IndexedResourceReader* font;
};

void CopyExplorerPlaceholderLayout(CUITreeBrowser* tree, const CUIControl* placeholder)
{
    tree->controlId = ExplorerTreeControlId;
    tree->verticalScrollId = placeholder->targetId;
    tree->leftResizeWeight = placeholder->leftResizeWeight;
    tree->widthResizeWeight = placeholder->widthResizeWeight;
    tree->rightResizeWeight = placeholder->rightResizeWeight;
    tree->topResizeWeight = placeholder->topResizeWeight;
    tree->heightResizeWeight = placeholder->heightResizeWeight;
    tree->bottomResizeWeight = placeholder->bottomResizeWeight;
}
}

// Script objects ignore attacks unless a derived class reacts to them.
void CVXScriptObj::OnAttacked(CHandleObject* attacker)
{
}

void CBrowser::GetNodePath(unsigned int** path, CBrowseable* node)
{
}

CBrowser* CUITreeBrowseable::GetBrowseToken()
{
    return marker;
}

void CBrowser::InsertNode(CUITreeBrowseable* node, CUITreeBrowseable* relative, unsigned int placement)
{
}

void CBrowser::RemoveNode(CUITreeBrowseable* node)
{
}

CBrowseable* CBrowser::FindNodeByPath(const unsigned int* path, int expand)
{
    return nullptr;
}

CBrowseable* CUITreeBrowseable::GetParentBrowseable() const
{
    return BrowseableFromLinks(treeLinks.parent);
}

CBrowseable* CUITreeBrowseable::GetFirstChildBrowseable()
{
    return BrowseableFromLinks(treeLinks.firstChild);
}

CBrowseable* CUITreeBrowseable::GetNextSiblingBrowseable()
{
    return BrowseableFromLinks(reinterpret_cast<BrowseableTreeLinks*>(treeLinks.nextSibling));
}

int CUITreeBrowseable::HasStoredChildBrowseables()
{
    return treeLinks.firstChild != nullptr;
}

void VisitSubtreePostorderAndSubmitToOwner(CBrowser* destination, CUITreeBrowseable* source)
{
    while (CBrowseable* child = source->GetFirstChildBrowseable())
    {
        VisitSubtreePostorderAndSubmitToOwner(destination, static_cast<CUITreeBrowseable*>(child));
    }
    destination->RemoveNode(source);
}

void DrainRootBranchesIntoOwner(CBrowser* browser)
{
    for (;;)
    {
        CBrowseable* root = browser->GetFirstNode();
        if (!root)
        {
            return;
        }
        auto* branch = static_cast<CUITreeBrowseable*>(root->GetFirstChildBrowseable());
        if (!branch)
        {
            return;
        }
        while (CBrowseable* child = branch->GetFirstChildBrowseable())
        {
            VisitSubtreePostorderAndSubmitToOwner(browser, static_cast<CUITreeBrowseable*>(child));
        }
        browser->RemoveNode(branch);
    }
}

CUITreeBrowseable* FindBrowserNodeByPath(CBrowser* browser, const char* path)
{
    CBrowseable* node = browser->GetFirstNode();
    while (path && *path)
    {
        node = node->GetFirstChildBrowseable();
        if (!node)
        {
            return nullptr;
        }
        const char* name;
        for (;;)
        {
            CUIAdvBrowseable* adventure = static_cast<CUIAdvBrowseable*>(node->CastTo(kAdventureBrowseableClassName));
            name = adventure ? adventure->storedText : nullptr;
            if (!name)
            {
                name = static_cast<CUITreeBrowseable*>(node)->text;
            }
            if (strncmp(name, path, StringLength(name)) == 0 &&
                (path[StringLength(name)] == '/' || path[StringLength(name)] == '\0'))
            {
                break;
            }
            node = node->GetNextSiblingBrowseable();
            if (!node)
            {
                return nullptr;
            }
        }
        path += StringLength(name);
        if (*path == '/')
        {
            ++path;
        }
    }
    return static_cast<CUITreeBrowseable*>(node);
}

int CompareBrowserItems(const void* left, const void* right)
{
    const UITreeNode* leftNode = *static_cast<UITreeNode* const*>(left);
    const UITreeNode* rightNode = *static_cast<UITreeNode* const*>(right);
    return _stricmp(reinterpret_cast<const char*>(leftNode->text), reinterpret_cast<const char*>(rightNode->text));
}

void SortBrowseableChildren(void* source, void* context)
{
    CBrowseable* browseable = static_cast<CBrowseable*>(source);
    SortableList* children = BrowseableChildList(browseable);
    CBrowser* owner = browseable->GetBrowseToken();
    CObject* object = owner ? static_cast<CObject*>(owner) : nullptr;
    if (!object)
    {
        return;
    }
    void* treeObject = object->CastTo(kTreeBrowserClassName);
    if (!treeObject)
    {
        return;
    }
    ExplorerBrowserControl* browser = static_cast<ExplorerBrowserControl*>(treeObject);
    UITreeNode* selected = reinterpret_cast<UITreeNode*>(browseable->treeLinks.firstChild);
    while (selected && !(selected->flags & BrowserNodeSelected))
    {
        selected = selected->nextSibling;
    }
    int rowOffset = 0;
    if (selected)
    {
        rowOffset = browser->GetNodeIndex(selected) - browser->viewportRowOffset;
    }
    SortLinkedList(children, CompareBrowserItems, reinterpret_cast<int>(context));
    if (selected)
    {
        browser->ScrollToRow(browser->GetNodeIndex(selected), rowOffset, 1);
    }
    browser->Invalidate(nullptr, 1);
}

CUITreeBrowseable* CUITreeBrowseable::FindLocalizedChild(const char* name)
{
    CBrowseable* child = GetFirstChildBrowseable();
    const stl::string translatedName = g_gameLocalization->TranslateNoteText(name, kEditorTreeTranslationContext);
    for (; child; child = child->GetNextSiblingBrowseable())
    {
        CUITreeBrowseable* entry = static_cast<CUITreeBrowseable*>(child);
        if (CompareStrings(reinterpret_cast<const unsigned char*>(entry->text),
                           reinterpret_cast<const unsigned char*>(translatedName.c_str())) == 0)
        {
            return entry;
        }
    }
    return nullptr;
}

CUITreeBrowseable* CUITreeBrowseable::FindOrCreateLocalizedChild(const char* key)
{
    for (CBrowseable* child = GetFirstChildBrowseable(); child; child = child->GetNextSiblingBrowseable())
    {
        CUITreeBrowseable* entry = static_cast<CUITreeBrowseable*>(child);
        if (CompareStrings(reinterpret_cast<const unsigned char*>(entry->text),
                reinterpret_cast<const unsigned char*>(
                    g_gameLocalization->TranslateNoteText(key, kEmptyTextLiteral).c_str())) == 0)
        {
            return entry;
        }
    }
    CUITreeBrowseable* created = static_cast<DefaultEditorToolEntry*>(this)->CreateDefaultToolBrowseable(key);
    g_editorToolsTree->InsertNode(created, this, InsertAsChild);
    return created;
}

const char* CBrowser::GetClassName()
{
    return kBrowserClassName;
}

void* CBrowser::CastTo(const char* className)
{
    if (className == kBrowserClassName)
    {
        return this;
    }
    return CObject::CastTo(className);
}

const char* CUITreeBrowseable::GetClassName()
{
    return kTreeBrowseableClassName;
}

void* CUITreeBrowseable::CastTo(const char* className)
{
    if (className == kTreeBrowseableClassName || className == g_treeBrowseableClassName)
        return this;

    return CObject::CastTo(className);
}

CUITreeBrowseable::CUITreeBrowseable(
    const char* initialText, CBitmap* image, CBrowser* browser, unsigned int userData, int translate)
{
    if (!initialText)
    {
        text = nullptr;
    }
    else if (!translate)
    {
        text = CopyString(new char[StringLength(initialText) + 1], initialText);
    }
    else
    {
        const stl::string translated =
            g_gameLocalization->TranslateNoteText(initialText, kEditorTreeTranslationContext);
        text = new char[translated.size() + 1];
        strcpy(text, translated.c_str());
    }

    treeLinks.nextSibling = nullptr;
    treeLinks.firstChild = nullptr;
    treeLinks.parent = nullptr;
    nodeFlags = 0;
    visibleDescendantCount = 0;
    nodeImage = image;
    marker = browser;
    browseData = userData;
}

CUITreeBrowseable::~CUITreeBrowseable()
{
    if (text)
    {
        delete[] text;
    }
}

int CUITreeBrowseable::WriteObjectPath(unsigned int** cursor, CBrowseable* target, unsigned int rootValue)
{
    CBrowseable* parent = static_cast<const CUITreeBrowseable*>(this)->GetParentBrowseable();
    if (parent && parent->WriteObjectPath(cursor, this, rootValue))
    {
        return 1;
    }

    if (!target)
    {
        *(*cursor)++ = 0;
        return 1;
    }

    unsigned int childIndex = 1;
    for (CBrowseable* child = GetFirstChildBrowseable(); child; child = child->GetNextSiblingBrowseable())
    {
        if (child == target)
        {
            *(*cursor)++ = childIndex;
            break;
        }
        ++childIndex;
    }
    return 0;
}

CBrowseable* CUITreeBrowseable::ResolveObjectPath(const unsigned int* path, int prepare)
{
    const unsigned int childNumber = *path++;
    if (childNumber == 0)
        return this;

    if (prepare && !HasChildBrowseables())
        Select();

    CBrowseable* child = GetFirstChildBrowseable();
    for (unsigned int number = 1; child && number < childNumber; ++number)
        child = child->GetNextSiblingBrowseable();

    return child ? child->ResolveObjectPath(path, prepare) : nullptr;
}

void CUITreeBrowseable::SetText(const char* newText)
{
    if (text)
        delete[] text;
    text = new char[strlen(newText) + 1];
    strcpy(text, newText);
}

const char* CUITreeBrowser::GetClassName()
{
    return kTreeBrowserClassName;
}

void* CUITreeBrowser::CastTo(const char* className)
{
    if (className == kTreeBrowserClassName)
        return this;

    if (void* base = CCommonTreeBox::CastTo(className))
        return base;

    if (className == kBrowserClassName)
        return static_cast<CBrowser*>(this);

    return CObject::CastTo(className);
}

CUITreeBrowser::CUITreeBrowser(CWindow* parentWindow, const void* initialBounds,
    unsigned int initialFlags, unsigned int controlId, unsigned int targetId)
    : CCommonTreeBox(reinterpret_cast<unsigned int>(parentWindow), reinterpret_cast<unsigned int>(initialBounds),
        initialFlags, controlId, targetId)
{
    widthResizeWeight = 1;
    rightResizeWeight = 1;
    heightResizeWeight = 1;
    bottomResizeWeight = 0;
}

CBrowseable* CUITreeBrowser::GetFirstNode()
{
    return BrowseableFromTreeNode(rootNodes);
}

CBrowseable* CUITreeBrowser::GetCurrentNode()
{
    return BrowseableFromTreeNode(selectedNode);
}

void CUITreeBrowser::InsertNode(CUITreeBrowseable* node, CUITreeBrowseable* relative, unsigned int placement)
{
    if (!node)
        return;

    SetNodeMarkers(this, node, 0);
    node->nodeFlags = node->HasStoredChildBrowseables() ? BrowseableHasChildren : 0;

    CBrowseable* anchor = relative;
    // An unknown placement leaves the position as it was: the original keeps it where the node argument lies.
    int position = reinterpret_cast<int>(node);
    switch (placement)
    {
    case PlaceFirst:
        position = TreeInsertFirst;
        break;
    case PlaceAsLastChild:
        if (anchor && anchor->GetFirstChildBrowseable())
        {
            anchor = anchor->GetFirstChildBrowseable();
            while (anchor->GetNextSiblingBrowseable())
                anchor = anchor->GetNextSiblingBrowseable();
            position = TreeInsertAfter;
            break;
        }
        // an empty parent: the node becomes its first child
    case PlaceAsFirstChild:
        if (anchor && !(anchor->nodeFlags & BrowseableExpanded))
            anchor->nodeFlags |= BrowseableHasChildren;
        position = TreeInsertAsChild;
        break;
    case PlaceAfter:
        position = TreeInsertAfter;
        break;
    }

    CCommonTreeBox* tree = this;
    tree->InsertNode(GetTreeNode(node), GetTreeNode(anchor), static_cast<short>(position));
}

void CUITreeBrowser::RemoveNode(CUITreeBrowseable* node)
{
    if (!ContainsNode(GetTreeNode(node)))
        return;

    if (node->nodeFlags & BrowseableExpanded)
        node->Deselect();

    if (DetachNode(GetTreeNode(AsTreeBrowseable(node))))
        return;

    if (node->nodeFlags & BrowseablePropertyDialogOpen)
    {
        node->ClosePropertyDialog();
        node->nodeFlags &= ~BrowseablePropertyDialogOpen;
    }

    SetNodeMarkers(0, node, 0);
    CBrowseable* parent = node->GetParentBrowseable();
    if (!parent)
        return;

    CUITreeBrowseable* treeParent = static_cast<CUITreeBrowseable*>(parent->CastTo(kTreeBrowseableClassName));
    if (treeParent && !treeParent->HasStoredChildBrowseables())
        treeParent->nodeFlags &= ~(BrowseableExpanded | BrowseableHasChildren);
}

void CUITreeBrowser::GetNodePath(unsigned int** path, CBrowseable* node)
{
    // The top-level nodes have no parent of their own, so they hang under a temporary root while the path is written.
    CUITreeBrowseable root(nullptr, nullptr, nullptr, 0, 1);
    CBrowseable* first = GetFirstNode();
    root.treeLinks.firstChild = first ? &first->treeLinks : nullptr;

    for (CBrowseable* sibling = first; sibling; sibling = sibling->GetNextSiblingBrowseable())
        sibling->treeLinks.parent = &root.treeLinks;

    node->WriteObjectPath(path, nullptr, reinterpret_cast<unsigned int>(node));

    for (CBrowseable* sibling = first; sibling; sibling = sibling->GetNextSiblingBrowseable())
        sibling->treeLinks.parent = nullptr;
}

CBrowseable* CUITreeBrowser::FindNodeByPath(const unsigned int* path, int expand)
{
    CUITreeBrowseable treeRoot(nullptr, 0, 0, 0, 1);
    CBrowseable* firstNode = GetFirstNode();
    treeRoot.treeLinks.firstChild = firstNode ? &firstNode->treeLinks : nullptr;

    // An empty path names the temporary root itself: the result is dangling and only good as a non-null answer.
    CBrowseable* root = &treeRoot;
    unsigned int childNumber = *path;
    if (childNumber == 0)
        return root;

    if (expand && !root->HasChildBrowseables())
        root->Select();

    CBrowseable* child = root->GetFirstChildBrowseable();
    for (unsigned int position = 1; child && position < childNumber; ++position)
        child = child->GetNextSiblingBrowseable();

    return child ? child->ResolveObjectPath(path + 1, expand) : nullptr;
}

const char* CUITreeBrowser::InitializeTree(IndexedResourceReader* font, void* roots, CBitmap* expansionImage,
    int imageTint, short rowHeight, short indentWidth, short animationFrameCount, int unused,
    CUIScroll* verticalScroll, CUIScroll* horizontalScroll, short contentLeftInset)
{
    const char* error = CCommonTreeBox::InitializeTree(font, roots, expansionImage, imageTint, rowHeight, indentWidth,
        animationFrameCount, unused, verticalScroll, horizontalScroll, contentLeftInset);
    SetNodeMarkers(this, nullptr, 1);
    return error;
}

void CUITreeBrowser::ExpandNode(void* node, int deferred, int redraw)
{
    CBrowseable* browseable = BrowseableFromTreeNode(node);
    if (!deferred && browseable && !browseable->HasChildBrowseables())
        browseable->Select();
    CCommonTreeBox::ExpandNode(node, deferred, redraw);
}

void CUITreeBrowser::CollapseNode(void* node, int deferred, int redraw)
{
    CBrowseable* browseable = BrowseableFromTreeNode(node);
    if (!deferred && browseable)
        browseable->Deselect();
    CCommonTreeBox::CollapseNode(node, deferred, redraw);
}

void CUITreeBrowser::SelectNode(void* node)
{
    CBrowseable* previous = GetCurrentNode();
    CUITree::SelectNode(node);
    if (previous)
        previous->ClosePropertyDialog();
    if (node)
    {
        CVXToolWnd* toolBefore = g_currentEditorTool;
        BrowseableFromTreeNode(static_cast<UITreeNode*>(node))->CreatePropertyDialog();
        if (static_cast<CBrowser*>(this) == g_editorToolsTree && g_currentEditorTool == toolBefore)
            CVXToolWnd::RefreshSelectedToolInterface();
    }
}

void CBrowser::SelectNodeSilently(BrowseableTreeLinks* node)
{
    static_cast<ExplorerBrowserControl*>(this)->CUITree::SelectNode(node);
}

void CUITreeBrowser::SetNodeMarkers(CBrowser* marker, CBrowseable* node, int recursive)
{
    if (!node)
    {
        node = BrowseableFromTreeNode(rootNodes);
        if (!node)
            return;
    }

    node->marker = marker;
    if (!recursive)
        return;

    // The node and every later sibling get the marker, each with its whole subtree.
    for (;;)
    {
        if (CBrowseable* child = node->GetFirstChildBrowseable())
            SetNodeMarkers(marker, child, 1);
        node = node->GetNextSiblingBrowseable();
        if (!node)
            return;
        node->marker = marker;
    }
}

void CUITreeBrowser::Draw(void* renderer, Rect16* bounds)
{
    CCommonTreeBox::Draw(renderer, bounds);
}

void __stdcall BuildBrowseableNameChain(char* output)
{
    stl::string path;
    for (CBrowseable* node = g_editorToolsTree->GetCurrentNode(); node;
         node = static_cast<const CBrowseable*>(node)->GetParentBrowseable())
    {
        CUITreeBrowseable* browseable =
            static_cast<CUITreeBrowseable*>(node->CastTo(kTreeBrowseableClassName));
        if (!path.empty())
        {
            path.insert(0, kDirectorySlashSuffix);
        }
        path.insert(0, browseable->text);
    }
    strcpy(output, path.c_str());
}

void CUITreeBrowser::HandleInputMessage(unsigned int message, unsigned int argument)
{
    if (message == kNodeToggleMessage)
    {
        const Point16* position = reinterpret_cast<const Point16*>(argument);
        CBrowseable* node = BrowseableFromTreeNode(static_cast<UITreeNode*>(GetNodeAtPoint(position->x, position->y)));
        if (node && node->GetFirstChildBrowseable())
        {
            CUITreeBrowser* browser = static_cast<CUITreeBrowser*>(node->GetBrowseToken());
            if (node->nodeFlags & kNodeExpandedFlag)
                browser->CollapseNode(node->GetTreeNode(), 1, 1);
            else
                browser->ExpandNode(node->GetTreeNode(), 1, 1);
        }
    }
    CUITree::HandleInputMessage(message, argument);
}

void ReleaseTreeBrowserResources(CUIControl* control)
{
    CUITreeBrowser* browser = static_cast<CUITreeBrowser*>(control);
    if (browser->font)
    {
        g_resourceManager->ReleaseResource(BrowserFontResource, &browser->font);
    }
    if (browser->expandCollapseImage)
    {
        g_resourceManager->ReleaseResource(BrowserImageResource, &browser->expandCollapseImage);
    }
}

CWindow* CreateConfiguredExplorerTreeBrowser(InterfaceDialog* dialog, Rect16 bounds, CBrowser** browser,
    const char* configuration, CUITreeBrowseable* root)
{
    static const char* const arguments[] = {kExplorerDialogLoadArguments, nullptr};
    ExplorerTreeResources resources;
    resources.configuration = configuration;
    dialog->LoadFromFile(resources.configuration, nullptr, nullptr, reinterpret_cast<unsigned int>(arguments));
    CUIControl* placeholder = static_cast<CUIControl*>(dialog->FindChildById(ExplorerTreeControlId));
    const bool hasPlaceholder = placeholder != nullptr;
    g_resourceManager->AcquireResource(ExplorerBitmapResource, "EditorRes/TreeArrows.bmp", &resources.expansionImage, -1);
    g_resourceManager->AcquireResource(ExplorerFontResource, "fonts/tahoma13b.apf", &resources.font, -1);
    CUITreeBrowser* tree = new CUITreeBrowser(dialog, placeholder->bounds, ExplorerTreeFlags, 0, 0);
    *browser = tree;
    CopyExplorerPlaceholderLayout(tree, placeholder);
    tree->textSourceColor = 0;
    tree->selectionBackgroundSourceColor = ExplorerSelectionColor;
    tree->InitializeTree(resources.font, root ? &root->treeLinks : nullptr, resources.expansionImage, 0, ExplorerInitialRowHeight,
        ExplorerIndentWidth, ExplorerExpansionFrames, 0, nullptr, nullptr, 0);
    tree->cleanupCallback = ReleaseTreeBrowserResources;
    tree->rowHeight = ExplorerRowHeight;
    tree->textOffsetX = ExplorerTextOffsetX;
    tree->textOffsetY = ExplorerTextOffsetY;
    tree->contentLeftInset = ExplorerContentLeftInset;
    tree->indentWidth += ExplorerExtraIndent;
    tree->imageTint = -1;
    if (hasPlaceholder)
    {
        delete placeholder;
    }
    dialog->Initialize();
    dialog->SetBounds(&bounds, 1, 1);
    return dialog;
}
