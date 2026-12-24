#pragma once
#include "stl/hash_map.h"
#include "resource/XmlParser.h"

struct HashKey48;
class XmlTagHandler;

#pragma pack(push, 2)
// Packed composite key containing a thirty-two-bit and sixteen-bit component.
struct HashKey48
{
    bool operator==(const HashKey48& other) const
    {
        return modifiers == other.modifiers && key == other.key;
    }
    explicit operator unsigned int() const
    {
        return modifiers ^ (static_cast<unsigned int>(key) << 8);
    }

    unsigned int modifiers;
    unsigned short key;
};

// Polymorphic XML shortcut handler containing loaded state and key-to-action hash table.
class ActionShortcutTable : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    unsigned int FindActionForKeyEvent(unsigned int message, unsigned int wParam, unsigned int lParam);
    void Load(const char* filename);
    void Clear();
    ActionShortcutTable() : XmlTagHandler(), loaded(0), bindings(100)
    {
    }
    ~ActionShortcutTable()
    {
        loaded = 0;
        bindings.clear();
    }

    int loaded;
    stl::hash_map<HashKey48, unsigned int> bindings;
};

// Packed shortcut lookup key containing modifier flags and a sixteen-bit key.
struct ShortcutKey
{
    bool operator==(const ShortcutKey& other) const
    {
        return modifiers == other.modifiers && key == other.key;
    }
    explicit operator unsigned int() const
    {
        return modifiers + key;
    }

    unsigned int modifiers;
    unsigned short key;
};
#pragma pack(pop)

void InitializeActionShortcuts();
void DestroyActionShortcuts();
int ParseShortcutAction(const char* text);
unsigned short ParseShortcutKeyName(const char* name);

extern const char* const kInvalidShortcutKeyError;
extern const char* const kDuplicateShortcutError;
extern const char* const kUnrecognizedShortcutActionError;
extern unsigned int g_actionShortcutClearedState;
extern void** g_actionShortcutBucketsBegin;
extern void** g_actionShortcutBucketsEnd;
extern void** g_actionShortcutBucketsCapacityEnd;
extern unsigned int g_actionShortcutEntryCount;
