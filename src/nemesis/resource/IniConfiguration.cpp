#include "resource/IniConfiguration.h"

#include "base/IntrusiveHashTable.h"
#include "base/Memory.h"
#include "base/PtrPool.h"
#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "base/TextParsing.h"
#include "game/NamedQuery.h"
#include "resource/File.h"
#include "resource/HPFileSystem.h"
#include "resource/IndexedHandlePool.h"
#include "ui/GameControlLoader.h"
#include "world/MapFileCodec.h"

namespace
{
unsigned int HashIniName(const char* text)
{
    unsigned int hash = 0;
    unsigned int window = 0;
    for (; *text; ++text)
    {
        int character = static_cast<signed char>(*text);
        if (character >= 'a' && character <= 'z')
            character -= 'a' - 'A';
        window = (window << 8) + static_cast<unsigned int>(character);
        hash += window;
    }
    while (window)
    {
        window <<= 8;
        hash += window;
    }
    return hash;
}

bool ConsumeIniComma(const char*& cursor)
{
    while (*cursor >= '0' && *cursor <= '9')
        ++cursor;
    char separator = *cursor++;
    if (separator == ',')
        return true;
    while (*cursor)
    {
        separator = *cursor++;
        if (separator == ',')
            return true;
    }
    return false;
}

const char* IniEntryValue(const IniRecord* record, const char* name)
{
    unsigned int length = 0;
    while (name[length])
        ++length;
    return record->keyText + length + 1;
}

const unsigned int kIniReadBufferSize = 4097;
const unsigned int kIniMaximumLineLength = 1023;
const int kIniFileOpenMode = 0xc1;

bool IsIniWhitespace(char character)
{
    return character == ' ' || character == '\t';
}

struct IniTrimmedText
{
    char* first;
    char* end;
};

IniTrimmedText TrimIniText(char* line, unsigned int begin, unsigned int end, bool terminateBlankEnd)
{
    int first = static_cast<int>(begin);
    int last = static_cast<int>(end) - 1;
    while (first < last && IsIniWhitespace(line[first]))
        ++first;
    while (first < last && IsIniWhitespace(line[last]))
        --last;

    if (IsIniWhitespace(line[first]))
    {
        line[first] = 0;
        if (terminateBlankEnd)
            line[last + 1] = 0;
        return {line + first, line + first};
    }

    line[last + 1] = 0;
    return {line + first, line + last + 1};
}

void FreeUnindexedIniEntries(IniSectionKey* firstSection, CPtrPool* allocator)
{
    for (IniSectionKey* section = firstSection; section; section = section->previous)
    {
        for (IniEntry* entry = section->lastEntry; entry;)
        {
            IniEntry* next = entry->previous;
            if (!entry->text[0])
                allocator->Free(entry);
            entry = next;
        }
    }
}

enum
{
    IniOutputFileMode = 30,
    IniSectionTextAllocationOverhead = 26,
    IniEntryTextAllocationOverhead = 21,
    IniDecimalRadix = 10,
    IniHexadecimalRadix = 16
};

IniSectionKey* LookupIniSection(IntrusiveHashTable* index, const char* name)
{
    IniSectionKey key;
    key.name = name;
    return static_cast<IniSectionKey*>(index->Find(&key, nullptr));
}

IniEntry* LookupIniEntry(IntrusiveHashTable* index, IniSectionKey* section, const char* name)
{
    IniEntry key;
    key.section = section;
    key.name = name;
    return static_cast<IniEntry*>(index->Find(&key, nullptr));
}

const char* IniEntryValue(const IniEntry* entry, const char* name)
{
    return entry->text + strlen(name) + 1;
}

const char* IniEntryComment(const IniEntry* entry)
{
    const char* value = entry->text + strlen(entry->text) + 1;
    return value + strlen(value) + 1;
}

void UnlinkIniEntry(IniEntry* entry)
{
    if (entry->previous)
        entry->previous->next = entry->next;
    else
        entry->section->firstEntry = entry->next;

    if (entry->next)
        entry->next->previous = entry->previous;
    else
        entry->section->lastEntry = entry->previous;
}

const char* LookupIniValue(IntrusiveHashTable* sections, IntrusiveHashTable* entries,
                                 const char* sectionName, const char* entryName)
{
    IniSectionKey* section = LookupIniSection(sections, sectionName);
    if (!section)
        return nullptr;
    IniEntry* entry = LookupIniEntry(entries, section, entryName);
    return entry ? IniEntryValue(entry, entryName) : nullptr;
}

int ParseIniColorComponent(const char*& cursor)
{
    while (*cursor == '\t' || *cursor == ' ')
        ++cursor;
    return ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(cursor));
}

const unsigned int kIniTupleBufferCapacity = 128;

IniSectionKey* FindIniSectionInline(IniConfiguration* configuration, const char* sectionName)
{
    IniSectionKey key;
    key.name = sectionName;
    return static_cast<IniSectionKey*>(configuration->sectionIndex->Find(&key, nullptr));
}

const char* CopyIniEntryValue(IniConfiguration* configuration, IniSectionKey* section,
    const char* valueName, char* destination)
{
    if (!section)
        return g_iniKeyNotFoundError;

    IniEntry key;
    key.section = section;
    key.name = valueName;
    IniEntry* entry = static_cast<IniEntry*>(configuration->entryIndex->Find(&key, nullptr));
    if (!entry)
        return g_iniKeyNotFoundError;

    const char* value = entry->text + strlen(valueName) + 1;
    if (!value)
        return g_iniKeyNotFoundError;

    strcpy(destination, value);
    return nullptr;
}
}

unsigned short CompareIniSectionNames(const IniSectionKey* left, const IniSectionKey* right)
{
    return CompareStringsIgnoreAsciiCase(
        reinterpret_cast<const unsigned char*>(left->name),
        reinterpret_cast<const unsigned char*>(right->name));
}

unsigned short CompareIniEntryKeys(const IniEntryKey* left, const IniEntryKey* right)
{
    if (left->section != right->section)
        return 1;
    return CompareStringsIgnoreAsciiCase(
        reinterpret_cast<const unsigned char*>(left->name),
        reinterpret_cast<const unsigned char*>(right->name));
}

unsigned int HashIniSectionName(const IniSectionKey* section, unsigned int bucketCount)
{
    return HashIniName(section->name) % bucketCount;
}

unsigned int HashIniEntryKey(const IniEntryKey* entry, unsigned int bucketCount)
{
    return (HashIniName(entry->section->name) + HashIniName(entry->name)) % bucketCount;
}

void ReleaseIniRecord(void* record, CPtrPool* allocator)
{
    allocator->Free(record);
}

IniFile::IniFile(unsigned int sectionIndexArgument, unsigned int entryIndexArgument,
                 CPtrPool* recordAllocator, unsigned int ownsRecordAllocator)
    : allocator(recordAllocator), ownsAllocator(ownsRecordAllocator)
{
    sectionIndex = new IntrusiveHashTable(sectionIndexArgument, HashIniSectionName,
                                         CompareIniSectionNames, ReleaseIniRecord, 0, 0);
    entryIndex = new IntrusiveHashTable(entryIndexArgument, HashIniEntryKey,
                                       CompareIniEntryKeys, ReleaseIniRecord, 0, 0);
    sectionIndex->context = reinterpret_cast<unsigned int>(recordAllocator);
    entryIndex->context = reinterpret_cast<unsigned int>(recordAllocator);
    firstSection = nullptr;
    lastSection = nullptr;
}

IniFile::~IniFile()
{
    FreeUnindexedIniEntries(firstSection, allocator);
    sectionIndex->Clear();
    entryIndex->Clear();
    firstSection = nullptr;
    lastSection = nullptr;
    delete entryIndex;
    delete sectionIndex;
    if (ownsAllocator)
        delete allocator;
}

int IniFile::ReadLine(char* line, char** key, char** value, char** comment)
{
    char character;
    do
    {
        if (bufferPosition >= bufferedByteCount)
        {
            sourceStream->Read(readBuffer, kIniReadBufferSize, &bufferedByteCount);
            bufferPosition = 0;
        }
        character = readBuffer[bufferPosition++];
    }
    while (bufferedByteCount && (character == '\r' || character == '\n'));

    if (!bufferedByteCount)
    {
        readBuffer[0] = 0;
        *comment = readBuffer;
        *value = readBuffer;
        *key = readBuffer;
        return 0;
    }

    line[0] = character;
    unsigned int length = 0;
    do
    {
        ++length;
        if (bufferPosition >= bufferedByteCount)
        {
            sourceStream->Read(readBuffer, kIniReadBufferSize, &bufferedByteCount);
            bufferPosition = 0;
        }
        character = readBuffer[bufferPosition++];
        line[length] = character;
    }
    while (bufferedByteCount && length < kIniMaximumLineLength && character != '\n' && character != '\r');
    line[length] = 0;

    unsigned int commentPosition = 0;
    while (commentPosition < length && line[commentPosition] != ';')
        ++commentPosition;
    *comment = line + commentPosition + (commentPosition < length ? 1 : 0);

    unsigned int equalsPosition = 0;
    while (equalsPosition < commentPosition && line[equalsPosition] != '=')
        ++equalsPosition;

    if (equalsPosition == commentPosition)
    {
        IniTrimmedText name = TrimIniText(line, 0, commentPosition, false);
        *key = name.first;
        *value = name.end;
        return bufferedByteCount != 0;
    }

    *key = TrimIniText(line, 0, equalsPosition, true).first;
    *value = TrimIniText(line, equalsPosition + 1, commentPosition, true).first;
    return bufferedByteCount != 0;
}

const char* IniFile::LoadFromFile(const char* filename)
{
    const char* error = filename;
    CFile* file = g_openFile(filename, kIniFileOpenMode, &error);
    if (!file)
        return error;
    error = LoadFromStream(file);
    delete file;
    return error;
}

const char* IniFile::LoadFromStream(CFile* source)
{
    FreeUnindexedIniEntries(firstSection, allocator);
    sectionIndex->Clear();
    entryIndex->Clear();
    firstSection = nullptr;
    lastSection = nullptr;

    if (!source)
        return g_invalidCompressionArgumentError;

    readBuffer = static_cast<char*>(GetMemoryPool()->Allocate(kIniReadBufferSize));
    sourceStream = source;
    bufferPosition = 0;
    bufferedByteCount = 0;

    char line[kIniMaximumLineLength + 1];
    char* name;
    char* value;
    char* comment;
    int more;
    unsigned int nameLength;
    do
    {
        more = ReadLine(line, &name, &value, &comment);
        nameLength = strlen(name);
        if (!more)
            break;
    }
    while (name[0] != '[' || name[nameLength - 1] != ']');

    if (more)
    {
        for (;;)
        {
            if (nameLength || comment[0])
            {
                if (name[0] == '[' && name[nameLength - 1] == ']')
                {
                    unsigned int commentLength = strlen(comment);
                    IniSectionKey* section = static_cast<IniSectionKey*>(
                        allocator->Allocate(nameLength + commentLength + sizeof(IniSectionKey) - 1));
                    section->previous = nullptr;
                    section->lastEntry = nullptr;
                    section->firstEntry = nullptr;
                    section->next = lastSection;
                    section->name = section->text;
                    memcpy(section->text, name + 1, nameLength - 2);
                    section->text[nameLength - 2] = 0;
                    memcpy(section->text + nameLength - 1, comment, commentLength + 1);

                    if (lastSection)
                        lastSection->previous = section;
                    else
                        firstSection = section;
                    lastSection = section;
                    sectionIndex->Insert(section);
                }
                else
                {
                    unsigned int valueLength = strlen(value);
                    unsigned int commentLength = strlen(comment);
                    IniEntry* entry = static_cast<IniEntry*>(
                        allocator->Allocate(nameLength + valueLength + commentLength + sizeof(IniEntry)));
                    entry->previous = nullptr;
                    entry->next = lastSection->firstEntry;
                    entry->section = lastSection;
                    entry->name = entry->text;
                    memcpy(entry->text, name, nameLength + 1);
                    memcpy(entry->text + nameLength + 1, value, valueLength + 1);
                    memcpy(entry->text + nameLength + valueLength + 2, comment, commentLength + 1);

                    if (lastSection->firstEntry)
                        lastSection->firstEntry->previous = entry;
                    else
                        lastSection->lastEntry = entry;
                    lastSection->firstEntry = entry;
                    if (name[0])
                        entryIndex->Insert(entry);
                }
            }

            if (!more)
                break;
            more = ReadLine(line, &name, &value, &comment);
            nameLength = strlen(name);
        }
    }

    if (readBuffer)
    {
        GetMemoryPool()->Free(readBuffer);
        readBuffer = nullptr;
    }
    return nullptr;
}

const char* IniConfiguration::SaveToFile(const char* filename)
{
    const char* error = filename;
    CFile* output = g_openFile(filename, IniOutputFileMode, &error);
    if (!output)
        return error;
    error = Write(output);
    delete output;
    return error;
}

void IniConfiguration::Clear()
{
    for (IniSectionKey* section = firstSection; section; section = section->previous)
    {
        IniEntry* entry = section->lastEntry;
        while (entry)
        {
            IniEntry* current = entry;
            entry = entry->previous;
            if (!current->text[0])
                nodeAllocator->Free(current);
        }
    }
    sectionIndex->Clear();
    entryIndex->Clear();
    firstSection = nullptr;
    lastSection = nullptr;
}

const char* IniConfiguration::InsertEntry(const char* sectionName, const char* entryName,
                                        const char* value, const char* comment, IniEntry* previousEntry)
{
    IniSectionKey* section = LookupIniSection(sectionIndex, sectionName);
    if (!section)
        section = InsertSection(sectionName, nullptr);
    const unsigned int nameSize = strlen(entryName) + 1;
    const unsigned int valueSize = strlen(value) + 1;
    const unsigned int commentSize = comment ? strlen(comment) + 1 : 1;
    IniEntry* entry = static_cast<IniEntry*>(
        nodeAllocator->Allocate(nameSize + valueSize + commentSize + IniEntryTextAllocationOverhead));
    entry->section = section;
    entry->name = entry->text;
    memcpy(entry->text, entryName, nameSize);
    memcpy(entry->text + nameSize, value, valueSize);
    if (comment)
        memcpy(entry->text + nameSize + valueSize, comment, commentSize);
    else
        entry->text[nameSize + valueSize] = '\0';
    if (entry->text[0])
        entryIndex->Insert(entry);
    entry->previous = previousEntry;
    if (previousEntry)
    {
        entry->next = previousEntry->next;
        previousEntry->next = entry;
    }
    else
    {
        entry->next = section->firstEntry;
        section->firstEntry = entry;
    }
    if (entry->next)
        entry->next->previous = entry;
    else
        section->lastEntry = entry;
    return nullptr;
}

const char* IniConfiguration::RemoveSection(const char* sectionName)
{
    IniSectionKey* section = LookupIniSection(sectionIndex, sectionName);
    if (!section)
        return g_iniKeyNotFoundError;
    while (section->lastEntry)
    {
        IniEntry* entry = section->lastEntry;
        UnlinkIniEntry(entry);
        if (entry->text[0])
            entryIndex->Remove(entry);
        else
            nodeAllocator->Free(entry);
    }
    if (!section->lastEntry)
    {
        if (section->previous)
            section->previous->next = section->next;
        else
            lastSection = section->next;
        if (section->next)
            section->next->previous = section->previous;
        else
            firstSection = section->previous;
        sectionIndex->Remove(section);
    }
    return nullptr;
}

IniSectionKey* IniConfiguration::FindSection(const char* sectionName)
{
    IniSectionKey key;
    key.name = sectionName;
    return static_cast<IniSectionKey*>(sectionIndex->Find(&key, nullptr));
}

IniSectionKey* IniConfiguration::InsertSection(const char* sectionName, IniSectionKey* previousSection)
{
    const unsigned int nameSize = strlen(sectionName) + 1;
    IniSectionKey* section = static_cast<IniSectionKey*>(
        nodeAllocator->Allocate(nameSize + IniSectionTextAllocationOverhead));
    section->firstEntry = nullptr;
    section->lastEntry = nullptr;
    section->name = section->text;
    memcpy(section->text, sectionName, nameSize);
    section->text[nameSize] = '\0';
    sectionIndex->Insert(section);
    section->previous = previousSection;
    if (previousSection)
    {
        section->next = previousSection->next;
        previousSection->next = section;
    }
    else
    {
        section->next = lastSection;
        lastSection = section;
    }
    if (section->next)
        section->next->previous = section;
    else
        firstSection = section;
    return section;
}

const char* IniConfiguration::GetString(const char* sectionName, const char* entryName)
{
    IniSectionKey sectionKey;
    sectionKey.name = sectionName;
    IniSectionKey* section = static_cast<IniSectionKey*>(sectionIndex->Find(&sectionKey, nullptr));
    if (!section)
        return nullptr;
    IniEntry entryKey;
    entryKey.section = section;
    entryKey.name = entryName;
    IniEntry* entry = static_cast<IniEntry*>(entryIndex->Find(&entryKey, nullptr));
    return entry ? entry->text + strlen(entryName) + 1 : nullptr;
}

const char* IniConfiguration::ReadString(const char* sectionName, const char* entryName,
                                       char* destination, unsigned int capacity)
{
    const char* value = LookupIniValue(sectionIndex, entryIndex, sectionName, entryName);
    if (!value)
        return g_iniKeyNotFoundError;
    if (!destination || !capacity)
        return g_variantSelectionError;
    if (capacity == ~0u)
        strcpy(destination, value);
    else
    {
        strncpy(destination, value, capacity);
        destination[capacity - 1] = '\0';
    }
    return nullptr;
}

const char* IniConfiguration::ReadInteger(const char* sectionName, const char* entryName, int* value)
{
    const char* text = LookupIniValue(sectionIndex, entryIndex, sectionName, entryName);
    if (!text)
        return g_iniKeyNotFoundError;
    const char* end = text + StringLength(text);
    while (text < end && (*text == ' ' || *text == '\t'))
        ++text;
    while (text < end && (*end == ' ' || *end == '\t'))
        --end;
    *value = 0;
    short sign = 1;
    if (*text == '-' || *text == '+')
    {
        if (*text == '-')
            sign = -1;
        ++text;
    }
    const char* error = nullptr;
    unsigned int radix = IniDecimalRadix;
    if (*text == '0' && text[1] == 'x')
    {
        radix = IniHexadecimalRadix;
        text += 2;
    }
    for (; *text; ++text)
    {
        const signed char character = *text;
        unsigned int digit;
        if (character >= '0' && character <= '9')
            digit = character - '0';
        else if (radix == IniHexadecimalRadix && character >= 'a' && character <= 'f')
            digit = character - 'a' + 10;
        else if (radix == IniHexadecimalRadix && character >= 'A' && character <= 'F')
            digit = character - 'A' + 10;
        else
        {
            error = g_iniInvalidIntegerError;
            break;
        }
        *value = static_cast<unsigned int>(*value) * radix + digit;
    }
    *value = static_cast<unsigned int>(sign) * static_cast<unsigned int>(*value);
    return error;
}

const char* IniConfiguration::SetString(const char* sectionName, const char* entryName, const char* value)
{
    IniSectionKey* section = LookupIniSection(sectionIndex, sectionName);
    if (!section)
    {
        InsertEntry(sectionName, entryName, value, nullptr, nullptr);
        return nullptr;
    }
    IniEntry* entry = LookupIniEntry(entryIndex, section, entryName);
    if (!entry)
    {
        InsertEntry(sectionName, entryName, value, nullptr, nullptr);
        return nullptr;
    }
    char comment[1024];
    strcpy(comment, IniEntryComment(entry));
    IniEntry* previous = entry->previous;
    UnlinkIniEntry(entry);
    if (entry->text[0])
        entryIndex->Remove(entry);
    else
        nodeAllocator->Free(entry);
    InsertEntry(sectionName, entryName, value, comment, previous);
    return nullptr;
}

const char* IniConfiguration::SetInteger(const char* sectionName, const char* entryName, unsigned int value)
{
    char buffer[36];
    return SetString(sectionName, entryName, FormatLong(static_cast<long>(value), buffer));
}

unsigned int __stdcall ReadOptionalRecordLeadingWord(const IniRecord* record)
{
    return record ? record->leadingWord : 0;
}

unsigned int __stdcall ReadOptionalRecordResultWord(const IniRecord* record)
{
    return record ? record->resultWord : 0;
}

unsigned int IniConfiguration::FindSectionResultWord(const char* sectionName)
{
    IniSectionKey key;
    key.name = sectionName;
    const IniRecord* record = static_cast<IniRecord*>(sectionIndex->Find(&key, nullptr));
    return record ? record->resultWord : 0;
}

unsigned int* __stdcall GetOptionalRecordTrailingMember(IniRecord* record)
{
    return record ? &record->trailingWord : nullptr;
}

char* __stdcall GetOptionalRecordKeyMember(IniRecord* record)
{
    return record ? record->keyText : nullptr;
}

char* __stdcall GetIniValueText(IniRecord* record)
{
    if (!record)
        return nullptr;
    char* cursor = record->keyText;
    while (*cursor)
        ++cursor;
    return cursor + 1;
}

const char* ReadIniColor(IniConfiguration* configuration, const char* sectionName,
    const char* valueName, IniColor* color)
{
    char valueText[kIniTupleBufferCapacity];
    IniSectionKey* section = configuration->FindSection(sectionName);
    const char* error = CopyIniEntryValue(configuration, section, valueName, valueText);
    if (error)
        return error;

    const char* cursor = valueText;
    color->red = static_cast<unsigned char>(ParseIniColorComponent(cursor));
    if (!ConsumeIniComma(cursor))
        return g_iniInvalidIntegerError;

    color->green = static_cast<unsigned char>(ParseIniColorComponent(cursor));
    if (!ConsumeIniComma(cursor))
        return g_iniInvalidIntegerError;

    color->blue = static_cast<unsigned char>(ParseIniColorComponent(cursor));
    color->reserved = 0;
    return nullptr;
}

const char* ReadIniUnsignedShortPair(IniConfiguration* configuration, const char* sectionName,
    const char* valueName, unsigned short* result)
{
    char valueText[kIniTupleBufferCapacity];
    IniSectionKey* section = FindIniSectionInline(configuration, sectionName);
    const char* error = CopyIniEntryValue(configuration, section, valueName, valueText);
    if (error)
        return error;

    const char* cursor = valueText;
    result[0] = static_cast<unsigned short>(ParseIniColorComponent(cursor));
    if (!ConsumeIniComma(cursor))
        return g_iniInvalidIntegerError;

    result[1] = static_cast<unsigned short>(ParseIniColorComponent(cursor));
    return nullptr;
}
