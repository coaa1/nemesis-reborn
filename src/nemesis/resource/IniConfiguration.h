#pragma once
#include "base/IntrusiveHashTable.h"
#include "base/PtrPool.h"
#include "platform/CRuntime.h"
#include "resource/File.h"
#include "resource/IndexedHandlePool.h"

class CFile;
class CPtrPool;
struct IniColor;
class IniConfiguration;
struct IniEntry;
class IniFile;
struct IniRecord;
struct IniSectionKey;
class IntrusiveHashTable;

#pragma pack(push, 2)
// Section index search key containing a name pointer.
struct IniSectionKey
{

    IniSectionKey* hashNext;
    IniSectionKey* previous;
    IniSectionKey* next;
    IniEntry* lastEntry;
    IniEntry* firstEntry;
    const char* name;
    char text[4];
};

// An indexed INI entry with section ownership, ordered links, and trailing key, value, and comment text.
struct IniEntry
{

    IniEntry* hashNext;
    IniEntry* previous;
    IniEntry* next;
    IniSectionKey* section;
    const char* name;
    char text[4];
};

// INI configuration owning section and entry indexes, ordered nodes, and allocator.
class IniConfiguration
{
public:
    const char* SaveToFile(const char* filename);
    void Clear();
    const char* InsertEntry(const char* sectionName, const char* entryName, const char* value, const char* comment, IniEntry* previousEntry);
    const char* RemoveSection(const char* sectionName);
    IniSectionKey* FindSection(const char* sectionName);
    IniSectionKey* InsertSection(const char* sectionName, IniSectionKey* previousSection);
    const char* GetString(const char* sectionName, const char* entryName);
    const char* ReadString(const char* sectionName, const char* entryName, char* destination, unsigned int capacity);
    const char* ReadInteger(const char* sectionName, const char* entryName, int* value);
    const char* SetString(const char* sectionName, const char* entryName, const char* value);
    const char* SetInteger(const char* sectionName, const char* entryName, unsigned int value);
    unsigned int FindSectionResultWord(const char* sectionName);
    const char* Write(CFile* output)
    {
        if (!output)
            return g_invalidCompressionArgumentError;
        char buffer[1036];
        for (IniSectionKey* section = firstSection; section; section = section->previous)
        {
            const char* name = section->text;
            const char* comment = name + strlen(name) + 1;
            if (*comment)
                sprintf(buffer, "[%s] ;%s\r\n", name, comment);
            else
                sprintf(buffer, "[%s]\r\n", name);
            output->Write(buffer, strlen(buffer), nullptr);
            for (IniEntry* entry = section->lastEntry; entry; entry = entry->previous)
            {
                const char* key = entry->text;
                const char* value = key + strlen(key) + 1;
                const char* entryComment = value + strlen(value) + 1;
                if (!*key)
                    sprintf(buffer, ";%s\r\n", entryComment);
                else if (!*entryComment)
                    sprintf(buffer, "%s=%s\r\n", key, value);
                else
                    sprintf(buffer, "%s=%s ;%s\r\n", key, value, entryComment);
                output->Write(buffer, strlen(buffer), nullptr);
            }
            output->Write("\r\n", 2, nullptr);
        }
        return nullptr;
    }
    IniFile* GetFile()
    {
        return reinterpret_cast<IniFile*>(this);
    }

    void** virtualTable;
    IntrusiveHashTable* sectionIndex;
    IntrusiveHashTable* entryIndex;
    IniSectionKey* firstSection;
    IniSectionKey* lastSection;
    CPtrPool* nodeAllocator;
};

// Buffered INI parser owning section and entry indices with allocator-backed records.
class IniFile
{
public:
    virtual int ReadLine(char* line, char** key, char** value, char** comment);
    IniFile(unsigned int sectionIndexArgument, unsigned int entryIndexArgument, CPtrPool* recordAllocator, unsigned int ownsRecordAllocator);
    ~IniFile();
    const char* LoadFromFile(const char* filename);
    const char* LoadFromStream(CFile* source);
    IniFile() {}
    IniConfiguration* GetConfiguration()
    {
        return reinterpret_cast<IniConfiguration*>(this);
    }

    IntrusiveHashTable* sectionIndex;
    IntrusiveHashTable* entryIndex;
    IniSectionKey* firstSection;
    IniSectionKey* lastSection;
    CPtrPool* allocator;
    unsigned int ownsAllocator;
    char* readBuffer;
    unsigned int bufferedByteCount;
    unsigned int bufferPosition;
    CFile* sourceStream;
};

// Entry index search key containing a section record and name pointer.
struct IniEntryKey
{

    unsigned char reserved[12];   // left uninitialised in the stack key built by 00414150 and others; the hash 00413460 and compare 004133e0 read only section and name
    const IniSectionKey* section;
    const char* name;
};

// Indexed INI record with linked metadata and inline key and value text.
struct IniRecord
{

    IniEntry* hashNext;
    unsigned int leadingWord;
    IniEntry* next;
    unsigned int resultWord;
    const char* name;
    char keyText[4];
    unsigned int trailingWord;
};
#pragma pack(pop)

short CompareIniSectionNames(const void* left, const void* right);
short CompareIniEntryKeys(const void* left, const void* right);
unsigned int HashIniSectionName(const void* section, unsigned int bucketCount);
unsigned int HashIniEntryKey(const void* entry, unsigned int bucketCount);
void ReleaseIniRecord(void* record, unsigned int allocator);
unsigned int __stdcall ReadOptionalRecordLeadingWord(const IniRecord* record);
unsigned int __stdcall ReadOptionalRecordResultWord(const IniRecord* record);
char* __stdcall GetOptionalRecordTrailingMember(IniSectionKey* section);
char* __stdcall GetOptionalRecordKeyMember(IniRecord* record);
char* __stdcall GetIniValueText(IniRecord* record);
const char* ReadIniColor(IniConfiguration* configuration, const char* sectionName, const char* valueName, IniColor* color);
const char* ReadIniUnsignedShortPair(IniConfiguration* configuration, const char* sectionName, const char* valueName, unsigned short* result);

extern const char kSectionHeaderOpening[3];
extern const char kSectionHeaderOpening[3];
