#pragma once
#include "base/Object.h"
#include "graphics/Bitmap.h"

struct BrowseableTreeLinks;
class CBitmap;
class CBrowser;
struct UITreeNode;

#pragma pack(push, 2)
// A tree node with child and sibling links, expansion flags, cached counts, text and bitmap.
struct UITreeNode
{

    UITreeNode* parent;
    UITreeNode* firstChild;
    UITreeNode* nextSibling;
    unsigned int flags;
    unsigned int visibleDescendantCount;
    CBrowser* marker;
    unsigned int browseData;
    const unsigned char* text;
    CBitmap* image;
};

// The leading links of a browseable's embedded tree node.
struct BrowseableTreeLinks
{

    BrowseableTreeLinks* parent;
    BrowseableTreeLinks* firstChild;
    UITreeNode* nextSibling;
};

class CBrowseable : public CObject
{
public:
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    virtual ~CBrowseable()
    {
    }
    virtual CBrowser* GetBrowseToken() = 0;
    virtual CBrowseable* GetParentBrowseable() const = 0;
    virtual CBrowseable* GetFirstChildBrowseable() = 0;
    virtual CBrowseable* GetNextSiblingBrowseable() = 0;
    virtual int HasChildBrowseables();
    virtual int HasStoredChildBrowseables();
    virtual void Select();
    virtual void Deselect();
    virtual void CreatePropertyDialog();
    virtual void ClosePropertyDialog();
    virtual int WriteObjectPath(unsigned int** cursor, CBrowseable* target, unsigned int rootValue);
    virtual CBrowseable* ResolveObjectPath(const unsigned int* path, int prepare);
    virtual void Refresh();
    CBrowseable* GetParentBrowseable() { return GetParentBrowseable(0); }
    CBrowseable* GetParentBrowseable(int prepare)
    {
        return static_cast<const CBrowseable*>(this)->GetParentBrowseable();
    }
    UITreeNode* GetTreeNode()
    {
        return reinterpret_cast<UITreeNode*>(&treeLinks);
    }

    BrowseableTreeLinks treeLinks;
    unsigned int nodeFlags;
    unsigned int visibleDescendantCount;
    CBrowser* marker;
    unsigned int browseData;
};
#pragma pack(pop)

extern const char* g_treeBrowseableClassName;
