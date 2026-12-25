#pragma once
#include "stl/algorithm.h"
#include "stl/memory.h"
#include "stl/string.h"
#include "game/Item.h"
#include "graphics/Bitmap.h"
#include "resource/TranslationTable.h"
#include "resource/XmlParser.h"

class ItemDefinition;
struct ItemScripts;
class SharedBitmap;
class TranslationTable;

#pragma pack(push, 2)
// Item definition containing strings, a shared bitmap, defaults, and nine script strings.
class ItemDefinition
{
public:
    ItemDefinition();
    ItemDefinition* Assign(const ItemDefinition* source);
    ~ItemDefinition()
    {
        ReleaseSharedBitmap(imageBitmap);
    }

    stl::string id;
    stl::string image;
    stl::string sound;
    SharedBitmap* imageBitmap;
    stl::string description;
    int level;
    int healthBonus;
    int maxAttackBonus;
    int minAttackBonus;
    int meleeDefenseBonus;
    int rangedDefenseBonus;
    int levelBonus;
    int experienceBonus;
    int initialUses;
    int retainedWhenDropped;
    unsigned int auxiliaryValue;
    unsigned int absentFromOtherLibrary;
    unsigned int index;
    ItemScripts scripts;
    unsigned int flags;
    TranslationTable* trailingValue;
};

// Polymorphic item XML loader owning definitions, parsing state, and translations.
class ItemDefinitionLibrary : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    ItemDefinitionLibrary();
    ~ItemDefinitionLibrary();
    const char* ExportTranslationTemplate(const char* filename);
    void* LoadXml(const char* filename);
    const char* SaveXml(const char* filename);
    void MarkDefinitionsAbsentFrom(ItemDefinitionLibrary* other);
    unsigned int GetLastDefinitionIndex();
    ItemDefinition* FindById(const char* id);
    int FindIndexById(const char* id);
    ItemDefinition* GetDefinition(int index);
    int GetDefinitionCount() const
    {
        return static_cast<int>(definitionsEnd - definitionsBegin);
    }
    void AddDefinition(ItemDefinition* definition)
    {
        if (definitionsEnd != definitionsCapacityEnd)
        {
            *definitionsEnd++ = definition;
            return;
        }

        const unsigned int count = definitionsEnd - definitionsBegin;
        const unsigned int capacity = count + stl::max(count, 1u);
        stl::allocator<ItemDefinition*> allocator;
        ItemDefinition** grown = allocator.allocate(capacity);
        ItemDefinition** grownEnd = stl::copy(definitionsBegin, definitionsEnd, grown);
        *grownEnd++ = definition;
        allocator.deallocate(definitionsBegin, definitionsCapacityEnd - definitionsBegin);
        definitionsBegin = grown;
        definitionsEnd = grownEnd;
        definitionsCapacityEnd = grown + capacity;
    }
    void GrowDefinitions()
    {
        const unsigned int count = definitionsEnd - definitionsBegin;
        const unsigned int capacity = count + stl::max(count, 1u);
        stl::allocator<ItemDefinition*> allocator;
        ItemDefinition** grown = allocator.allocate(capacity);
        definitionsEnd = stl::copy(definitionsBegin, definitionsEnd, grown);
        allocator.deallocate(definitionsBegin, definitionsCapacityEnd - definitionsBegin);
        definitionsBegin = grown;
        definitionsCapacityEnd = grown + capacity;
    }

    ItemDefinition** definitionsBegin;
    ItemDefinition** definitionsEnd;
    ItemDefinition** definitionsCapacityEnd;
    int insideItem;
    int insideBonus;
    unsigned int nextDefinitionIndex;
    ItemDefinition* currentDefinition;
    TranslationTable* translations;
};
#pragma pack(pop)

extern const char kItemsTag[6];
extern const char kCustomItemsFilename[16];
