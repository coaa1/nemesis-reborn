#pragma once
#include "stl/string.h"
#include "stl/vector.h"
#include "resource/XmlParser.h"

class HelpDatabase;
struct HelpEntry;
struct HelpTopic;

#pragma pack(push, 2)
// Help topic containing name offset, hierarchy indices, entries, and flags.
struct HelpTopic
{

    int idTextOffset;
    int parentTopic;
    int nextSibling;
    int firstChild;
    int firstEntry;
    unsigned int flags;
};

// Help entry containing text, image, link, next index, spacing, and flags.
struct HelpEntry
{

    int textOffset;
    int imageTextOffset;
    int linkTextOffset;
    int nextEntry;
    int verticalSpacing;
    unsigned int flags;
};

#pragma pack(push, 1)
// Packed help XML database owning topics, entries, shared text, and defaults.
class HelpDatabase
{
public:
    HelpDatabase(const char* filename);
    HelpTopic* GetTopic(int topicIndex);
    int StoreText(const char* text, int length, bool normalizeWhitespace);
    unsigned int FindTopicByPath(int parentTopic, const char* path);

    stl::vector<HelpTopic> topics;
    stl::vector<HelpEntry> entries;
    stl::string textStorage;
    int firstRootTopic;
    bool parseFailed;
    char language[128];
    unsigned char alignment;   // alignment byte of the original's 2-byte packing
    int defaultVerticalSpacing;
};
#pragma pack(pop)

// Polymorphic help XML callback context tracking nested topic and entry chains.
class HelpXmlParser : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    HelpXmlParser(HelpDatabase* owner) : database(owner), pendingTopicHead(0)
    {
    }

    HelpDatabase* database;
    stl::vector<int> topicStack;
    int pendingTopicHead;
    stl::vector<int> entryHeadStack;
};
#pragma pack(pop)
