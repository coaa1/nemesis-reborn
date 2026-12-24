#include "ui/HelpDatabase.h"

#include "base/StringUtilities.h"
#include "base/TextParsing.h"
#include "game/PlayerProfile.h"
#include "resource/File.h"
#include "resource/XmlParser.h"
#include "world/MapFileCodec.h"

#include "stl/algorithm.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
enum
{
    HelpTopicVerticalCenter = 2,
    HelpTopicHorizontalCenter = 4,
    HelpDefaultVerticalSpacing = 10,
    HelpXmlBufferCapacity = 2048,
    HelpFileReadMode = 1,
    HelpInitialRootTopic = 1,
    HelpIdeographicSpace = 0x3000
};

HelpTopic* LookupHelpTopic(HelpDatabase& database, int topicIndex)
{
    if (topicIndex <= 0 || topicIndex > static_cast<int>(database.topics.size()))
        return nullptr;
    return &database.topics[topicIndex - 1];
}

void ReversePendingHelpTopics(HelpXmlParser& parser)
{
    int previousTopic = 0;
    for (int currentTopic = parser.pendingTopicHead; currentTopic != 0;)
    {
        HelpTopic* topic = LookupHelpTopic(*parser.database, currentTopic);
        int nextTopic = topic->nextSibling;
        topic->nextSibling = previousTopic;
        previousTopic = currentTopic;
        currentTopic = nextTopic;
    }
}

unsigned short ReadHelpCharacter(const char* text)
{
    unsigned short character = 0;
    if (!DecodeUtf8ToUcs2(&character, 1, reinterpret_cast<const unsigned char*>(text), 1))
        return 0;
    return character;
}

const char* AdvanceHelpCharacter(const char* text, int direction)
{
    return AdvanceUtf8Characters(const_cast<char*>(text), direction);
}

bool IsHelpSpace(unsigned short character)
{
    return character == ' ' || character == HelpIdeographicSpace;
}

bool IsHelpLineBreak(unsigned short character)
{
    return character == '\r' || character == '\n';
}

enum HelpFlags
{
    HelpLargeFont = 1,
    HelpVerticalCenter = 2,
    HelpHorizontalCenter = 4,
    HelpImage3 = 8
};

class AttributeReader
{
public:
    explicit AttributeReader(const XmlElement& element) : element(element), index(0), consumed(false), takenValue(nullptr)
    {
    }

    bool HasMore() const
    {
        return index < element.attributeCount;
    }

    bool Take(const char* name)
    {
        if (!HasMore() || _stricmp(element.attributes[index].name, name) != 0)
            return false;
        takenValue = element.attributes[index].value;
        ++index;
        consumed = true;
        return true;
    }

    const char* GetTakenValue() const
    {
        return takenValue;
    }

    void SkipUnknown()
    {
        if (!consumed)
            ++index;
        consumed = false;
    }

private:
    const XmlElement& element;
    unsigned int index;
    bool consumed;
    const char* takenValue;
};

template<class Record>
static Record* FindHelpRecord(stl::vector<Record>& records, int id)
{
    return id > 0 && id <= static_cast<int>(records.size()) ? &records[id - 1] : nullptr;
}

template<class Record>
static int ReverseChain(stl::vector<Record>& records, int head, int Record::* nextLink)
{
    int previous = 0;
    while (head != 0)
    {
        Record* record = FindHelpRecord(records, head);
        const int next = record->*nextLink;
        record->*nextLink = previous;
        previous = head;
        head = next;
    }
    return previous;
}

int ReadHelpDecimal(const stl::string& value)
{
    return ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(value.c_str()));
}
}

HelpDatabase::HelpDatabase(const char* filename)
    : firstRootTopic(HelpInitialRootTopic), parseFailed(false),
      defaultVerticalSpacing(HelpDefaultVerticalSpacing)
{
    stl::fill(language, language + sizeof(language), '\0');
    const char* error;
    CFile* file = g_openFile(filename, HelpFileReadMode, &error);
    if (!file)
        return;

    HelpXmlParser handler(this);
    {
        XmlParseContext parser(&handler, g_memoryPointerPool, 0);
        void* parseStatus = parser.ParseStream(file, HelpXmlBufferCapacity);
        delete file;
        if (!parseStatus)
            parseFailed = true;
    }

    ReversePendingHelpTopics(handler);
}

const char* HelpXmlParser::ParseTag(unsigned int unused, void* node)
{
    const XmlElement& element = *static_cast<const XmlElement*>(node);
    if (_stricmp(element.name, "help") == 0)
    {
        for (unsigned int index = 0; index < element.attributeCount;)
        {
            bool consumed = false;
            if (_stricmp(element.attributes[index].name, "language") == 0)
            {
                strncpy(database->language, UnescapeXmlText(element.attributes[index].value).c_str(),
                        sizeof(database->language) - 1);
                database->language[sizeof(database->language) - 1] = '\0';
                if (++index >= element.attributeCount)
                    return nullptr;
                consumed = true;
            }
            if (_stricmp(element.attributes[index].name, "vspacing") == 0)
            {
                database->defaultVerticalSpacing = ReadHelpDecimal(UnescapeXmlText(element.attributes[index].value));
                if (++index >= element.attributeCount)
                    return nullptr;
                consumed = true;
            }
            if (!consumed)
                ++index;
        }
        return nullptr;
    }
    if (_stricmp(element.name, "topic") != 0)
        return nullptr;

    HelpTopic topic = {};
    for (unsigned int index = 0; index < element.attributeCount;)
    {
        bool consumed = false;
        if (_stricmp(element.attributes[index].name, "id") == 0)
        {
            topic.idTextOffset = database->StoreText(UnescapeXmlText(element.attributes[index].value).c_str(), -1, false);
            if (++index >= element.attributeCount)
                break;
            consumed = true;
        }
        if (_stricmp(element.attributes[index].name, "vcenter") == 0)
        {
            if (ReadHelpDecimal(UnescapeXmlText(element.attributes[index].value)) == 1)
                topic.flags |= HelpVerticalCenter;
            else
                topic.flags &= ~HelpVerticalCenter;
            if (++index >= element.attributeCount)
                break;
            consumed = true;
        }
        if (_stricmp(element.attributes[index].name, "hcenter") == 0)
        {
            if (ReadHelpDecimal(UnescapeXmlText(element.attributes[index].value)) == 1)
                topic.flags |= HelpHorizontalCenter;
            else
                topic.flags &= ~HelpHorizontalCenter;
            if (++index >= element.attributeCount)
                break;
            consumed = true;
        }
        if (!consumed)
            ++index;
    }
    if (topicStack.size() > 0)
        topic.parentTopic = topicStack.back();
    topic.nextSibling = pendingTopicHead;
    pendingTopicHead = 0;
    const int topicIndex = database->topics.size() + 1;
    database->topics.push_back(topic);
    topicStack.push_back(topicIndex);
    entryHeadStack.push_back(0);
    return nullptr;
}

const char* HelpXmlParser::EndTag(unsigned int unused, void* element)
{
    const XmlElement& closedElement = *static_cast<const XmlElement*>(element);
    if (_stricmp(closedElement.name, "topic") == 0)
    {
        HelpTopic* topic = FindHelpRecord(database->topics, topicStack.back());
        if (pendingTopicHead != 0)
            topic->firstChild = ReverseChain(database->topics, pendingTopicHead, &HelpTopic::nextSibling);
        topic->firstEntry = ReverseChain(database->entries, entryHeadStack.back(), &HelpEntry::nextEntry);

        if (topicStack.size() > 0)
            pendingTopicHead = topicStack.back();
        topicStack.pop_back();
        entryHeadStack.pop_back();
        return nullptr;
    }

    if (_stricmp(closedElement.name, "entry") != 0)
        return nullptr;

    HelpEntry entry = {};
    entry.verticalSpacing = database->defaultVerticalSpacing;
    if (topicStack.size() > 0)
    {
        if (const HelpTopic* topic = FindHelpRecord(database->topics, topicStack.back()))
            entry.flags = topic->flags;
    }

    for (AttributeReader attributes(closedElement); attributes.HasMore(); attributes.SkipUnknown())
    {
        if (attributes.Take("image"))
        {
            entry.imageTextOffset = database->StoreText(UnescapeXmlText(attributes.GetTakenValue()).c_str(), -1, false);
        }
        if (attributes.Take("image3"))
        {
            entry.imageTextOffset = database->StoreText(UnescapeXmlText(attributes.GetTakenValue()).c_str(), -1, false);
            entry.flags |= HelpImage3;
        }
        if (attributes.Take("link"))
        {
            entry.linkTextOffset = database->StoreText(UnescapeXmlText(attributes.GetTakenValue()).c_str(), -1, false);
        }
        if (attributes.Take("vcenter"))
        {
            if (ReadHelpDecimal(UnescapeXmlText(attributes.GetTakenValue())) == 1)
                entry.flags |= HelpVerticalCenter;
            else
                entry.flags &= ~HelpVerticalCenter;
        }
        if (attributes.Take("hcenter"))
        {
            if (ReadHelpDecimal(UnescapeXmlText(attributes.GetTakenValue())) == 1)
                entry.flags |= HelpHorizontalCenter;
            else
                entry.flags &= ~HelpHorizontalCenter;
        }
        if (attributes.Take("font"))
        {
            if (_stricmp(UnescapeXmlText(attributes.GetTakenValue()).c_str(), "large") == 0)
                entry.flags |= HelpLargeFont;
            else
                entry.flags &= ~HelpLargeFont;
        }
        if (attributes.Take("vspacing"))
        {
            entry.verticalSpacing = ReadHelpDecimal(UnescapeXmlText(attributes.GetTakenValue()));
        }
    }

    entry.textOffset =
        database->StoreText(reinterpret_cast<const char*>(closedElement.text), closedElement.textSize, true);
    entry.nextEntry = entryHeadStack.back();
    const int entryIndex = database->entries.size() + 1;
    database->entries.push_back(entry);
    entryHeadStack.back() = entryIndex;
    return nullptr;
}

HelpTopic* HelpDatabase::GetTopic(int topicIndex)
{
    return LookupHelpTopic(*this, topicIndex);
}

int HelpDatabase::StoreText(const char* text, int length, bool normalizeWhitespace)
{
    const unsigned int textOffset = textStorage.size() + 1;
    if (length < 0)
        length = CountUtf8Characters(reinterpret_cast<const unsigned char*>(text));

    const char* end = text + length;
    const char* cursor = text;
    if (!normalizeWhitespace)
    {
        if (cursor < end)
            textStorage.append(cursor, end);
        textStorage.push_back('\0');
        return static_cast<int>(textOffset);
    }

    while (cursor < end)
    {
        unsigned short character = ReadHelpCharacter(cursor);
        if (character > ' ' && character != HelpIdeographicSpace)
            break;
        cursor = AdvanceHelpCharacter(cursor, 1);
    }
    while (cursor < end)
    {
        const char* previous = AdvanceHelpCharacter(end, -1);
        unsigned short character = ReadHelpCharacter(previous);
        if (character > ' ' && character != HelpIdeographicSpace)
            break;
        end = previous;
    }

    while (cursor < end)
    {
        const char* next = cursor;
        do
        {
            unsigned short character = ReadHelpCharacter(next);
            if (IsHelpSpace(character) || IsHelpLineBreak(character))
                break;
            next = AdvanceHelpCharacter(next, 1);
        } while (next < end);

        if (cursor < next)
            textStorage.append(cursor, next);
        if (next >= end)
            break;

        do
        {
            if (!IsHelpSpace(ReadHelpCharacter(next)))
                break;
            next = AdvanceHelpCharacter(next, 1);
        } while (next < end);

        unsigned int lineBreaks = 0;
        while (next < end)
        {
            if (!IsHelpLineBreak(ReadHelpCharacter(next)))
                break;
            ++lineBreaks;
            unsigned short first = ReadHelpCharacter(next);
            next = AdvanceHelpCharacter(next, 1);
            unsigned short second = ReadHelpCharacter(next);
            if (first + second == '\r' + '\n')
                next = AdvanceHelpCharacter(next, 1);

            for (;;)
            {
                if (!IsHelpSpace(ReadHelpCharacter(next)))
                    break;
                next = AdvanceHelpCharacter(next, 1);
            }
        }

        textStorage.append(lineBreaks ? lineBreaks : 1, lineBreaks ? '\n' : ' ');
        cursor = next;
    }

    textStorage.push_back('\0');
    return static_cast<int>(textOffset);
}

unsigned int HelpDatabase::FindTopicByPath(int parentTopic, const char* path)
{
    if (!path)
        return 0;

    int currentTopic;
    if (parentTopic == 0 || *path == '/')
    {
        currentTopic = firstRootTopic;
        if (*path == '/')
            ++path;
    }
    else
    {
        currentTopic = LookupHelpTopic(*this, parentTopic)->firstChild;
    }

    while (*path && currentTopic != 0)
    {
        HelpTopic* topic = LookupHelpTopic(*this, currentTopic);
        const char* name = topic->idTextOffset ? textStorage.c_str() + topic->idTextOffset - 1 : nullptr;
        int nextTopic = topic->nextSibling;
        if (name)
        {
            unsigned int nameLength = strlen(name);
            if (strncmp(path, name, nameLength) == 0)
            {
                path += nameLength;
                if (*path == '\0')
                    break;
                nextTopic = topic->firstChild;
                ++path;
            }
        }
        currentTopic = nextTopic;
    }
    return *path == '\0' ? static_cast<unsigned int>(currentTopic) : 0;
}
