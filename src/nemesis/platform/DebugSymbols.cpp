#include "platform/DebugSymbols.h"

#include "base/Algorithms.h"
#include "base/Memory.h"
#include "base/PtrPool.h"
#include "base/Strings.h"
#include "base/TextParsing.h"
#include "engine/ScriptCompiler.h"
#include "resource/File.h"
#include "resource/HPFileSystem.h"
#include "ui/GameControlLoader.h"
#include "world/MapFileCodec.h"

namespace
{
const unsigned int kLessAddressMask = 0xffffu;
const unsigned int kSymbolsPerPoolBlock = 1000;
const unsigned int kDefaultPoolAllocation = static_cast<unsigned int>(-1);
const unsigned int kMapAddressSuffixLength = 5;

const char* ReadMapSymbolLine(CFile* file, unsigned int& offset)
{
    unsigned int bytesRead = 0;
    const char* error = file->ReadAt(
        g_mapSymbolLineBuffer, offset, sizeof(g_mapSymbolLineBuffer) - 1, &bytesRead);
    if (error)
        return error;

    const unsigned int endOffset = offset + bytesRead;
    char* lineEnd = g_mapSymbolLineBuffer;
    while (*lineEnd != '\n' && *lineEnd != '\r' && offset < endOffset)
    {
        ++lineEnd;
        ++offset;
    }
    if (offset < endOffset)
    {
        const unsigned int nextOffset = offset + 1;
        if (nextOffset < endOffset &&
            static_cast<signed char>(lineEnd[1]) + static_cast<signed char>(*lineEnd) == '\r' + '\n')
            offset = nextOffset;
        ++offset;
    }
    *lineEnd = '\0';
    return nullptr;
}

bool CopyMapToken(char*& cursor, char* destination, unsigned int capacity)
{
    while (*cursor == ' ' || *cursor == '\t')
        ++cursor;
    if (!*cursor)
        return false;

    while (*cursor && *cursor != ' ' && capacity > 1)
    {
        *destination++ = *cursor++;
        --capacity;
    }
    *destination = '\0';
    while (*cursor && *cursor != ' ' && *cursor != '\t')
        ++cursor;
    return true;
}

const unsigned int kMapReadCapacity = sizeof(g_mapSymbolLineBuffer) - 1;
const unsigned int kCodeSymbolSection = 1;
const int kScopeCapacityReserve = 10;
const int kScopeSeparatorLength = 2;
const unsigned int kMapFileOpenFlags = 0x41;

const char* ReadMapFileLine(CFile* file, unsigned int& position)
{
    unsigned int bytesRead = 0;
    const char* error = file->ReadAt(g_mapSymbolLineBuffer, position, kMapReadCapacity, &bytesRead);
    if (error)
        return error;

    const unsigned int endPosition = position + bytesRead;
    char* lineEnd = g_mapSymbolLineBuffer;
    while (*lineEnd != '\n' && *lineEnd != '\r' && position < endPosition)
    {
        ++lineEnd;
        ++position;
    }
    if (position < endPosition)
    {
        if (position + 1 < endPosition &&
            static_cast<signed char>(lineEnd[1]) + static_cast<signed char>(*lineEnd) == '\n' + '\r')
            ++position;
        ++position;
    }
    *lineEnd = '\0';
    return nullptr;
}

short CompareMapText(const char* left, const char* right, unsigned int length)
{
    return CompareBytesIgnoreCase(reinterpret_cast<const unsigned char*>(left),
                                  reinterpret_cast<const unsigned char*>(right), length);
}
}

const char* ReadMapSymbols(CFile* file, unsigned int* offset)
{
    if (!g_mapSymbolPool)
    {
        g_mapSymbolPool = new FSPtrPool();
        if (!g_mapSymbolPool)
            return nullptr;
        g_mapSymbolPool->SetBlockGeometry(sizeof(MapSymbol), kSymbolsPerPoolBlock);
    }

    bool firstLine = true;
    for (;;)
    {
        const char* error = ReadMapSymbolLine(file, *offset);
        if (error)
            return error;
        if (firstLine)
        {
            firstLine = false;
            continue;
        }
        if (!g_mapSymbolLineBuffer[0])
            return nullptr;

        char* cursor = g_mapSymbolLineBuffer;
        unsigned int section;
        if (!ParseHexUnsigned(&cursor, &section))
            return g_variantSelectionError;

        MapSymbol* symbol = static_cast<MapSymbol*>(g_mapSymbolPool->Allocate(kDefaultPoolAllocation));
        symbol->section = section;
        while (*cursor == ' ' || *cursor == '\t')
            ++cursor;
        const short separatorLength = static_cast<short>(strlen(kSymbolAndTranslationKeySeparator));
        if (CompareBytesIgnoreCase(cursor, kSymbolAndTranslationKeySeparator, separatorLength) != 0)
            return g_variantSelectionError;
        cursor += separatorLength;
        if (!ParseHexUnsigned(&cursor, &symbol->sectionOffset))
            return g_variantSelectionError;
        if (!CopyMapToken(cursor, symbol->name, sizeof(symbol->name)))
            return g_variantSelectionError;
        if (!ParseHexUnsigned(&cursor, &symbol->address))
            return g_variantSelectionError;
        if (strlen(cursor) < kMapAddressSuffixLength)
            return g_variantSelectionError;
        cursor += kMapAddressSuffixLength;
        if (!CopyMapToken(cursor, symbol->module, sizeof(symbol->module)))
            return g_variantSelectionError;

        symbol->next = g_mapSymbols;
        g_mapSymbols = symbol;
    }
}

const char* LoadMapFileSymbols(const char* filename)
{
    const char* error;
    CFile* file = g_openFile(filename, kMapFileOpenFlags, &error);
    if (!file)
        return error;

    unsigned int position = 0;
    for (;;)
    {
        error = ReadMapFileLine(file, position);
        if (error)
            break;
        if (CompareMapText(g_mapSymbolLineBuffer, "  Address ", 10) == 0 ||
            CompareMapText(g_mapSymbolLineBuffer, " Static symbols", 15) == 0)
        {
            error = ReadMapSymbols(file, &position);
            if (error)
                break;
        }
    }
    const char* loadError = error == g_errorReadPastEnd ? nullptr : error;
    delete file;
    return loadError;
}

int CompareMapSymbolAddresses(const void* left, const void* right)
{
    const MapSymbol* leftSymbol = *static_cast<MapSymbol* const*>(left);
    const MapSymbol* rightSymbol = *static_cast<MapSymbol* const*>(right);
    if (leftSymbol->address < rightSymbol->address)
        return static_cast<int>(leftSymbol->address | kLessAddressMask);
    return leftSymbol->address > rightSymbol->address;
}

MapSymbol* FindMapSymbolForAddress(unsigned int address)
{
    if (!g_mapSymbolIndex)
    {
        if (!g_mapSymbols)
            return nullptr;

        g_mapSymbolCount = 0;
        for (MapSymbol* symbol = g_mapSymbols; symbol; symbol = symbol->next)
            ++g_mapSymbolCount;

        g_mapSymbolIndex = static_cast<MapSymbol**>(
            GetMemoryPool()->Allocate(g_mapSymbolCount * sizeof(MapSymbol*)));
        if (!g_mapSymbolIndex)
            return nullptr;

        unsigned int index = 0;
        for (MapSymbol* symbol = g_mapSymbols; symbol; symbol = symbol->next)
            g_mapSymbolIndex[index++] = symbol;
        QuickSort(g_mapSymbolIndex, sizeof(MapSymbol*), g_mapSymbolCount, CompareMapSymbolAddresses);
    }

    MapSymbol searchSymbol;
    searchSymbol.address = address;
    MapSymbol* search = &searchSymbol;
    const unsigned int index = BinarySearchOrInsertionIndex(
        g_mapSymbolIndex, sizeof(MapSymbol*), g_mapSymbolCount, &search, CompareMapSymbolAddresses);
    if (index >= g_mapSymbolCount)
        return nullptr;
    if (g_mapSymbolIndex[index]->address == address)
        return g_mapSymbolIndex[index];
    return index ? g_mapSymbolIndex[index - 1] : nullptr;
}

void SimplifyDecoratedSymbolName(const char* name, char* output, short capacity)
{
    if (*name == '?')
        ++name;
    const char* cursor = name;
    int nameLength = 0;
    while (*cursor != '@' && *cursor)
    {
        ++cursor;
        ++nameLength;
    }
    if (*cursor == '@' && cursor[1] != '@')
    {
        const char* scope = ++cursor;
        int scopeLength = 0;
        while (*cursor != '@' && *cursor)
        {
            ++cursor;
            ++scopeLength;
        }
        const int copyLength = static_cast<short>(scopeLength);
        if (copyLength < capacity - kScopeCapacityReserve)
        {
            memcpy(output, scope, static_cast<unsigned int>(copyLength));
            output += copyLength;
            *output++ = ':';
            *output++ = ':';
            capacity = static_cast<short>(capacity - kScopeSeparatorLength - scopeLength);
        }
    }

    short copyLength = static_cast<short>(nameLength);
    if (copyLength >= capacity)
        copyLength = capacity;
    memcpy(output, name, static_cast<unsigned int>(copyLength));
    output[copyLength] = '\0';
}

const char* FormatAddressWithSymbol(unsigned int address, MapSymbol* symbol, char* output)
{
    if (!symbol || symbol->section != kCodeSymbolSection || symbol->address == address)
        return g_variantSelectionError;

    char name[sizeof(symbol->name)];
    SimplifyDecoratedSymbolName(symbol->name, name, sizeof(name));
    sprintf(output, "%08x %s+0x%04x (%s)", address, name, address - symbol->address, symbol->module);
    return nullptr;
}

void ReleaseMapSymbolResources()
{
    if (g_mapSymbolIndex)
    {
        GetMemoryPool()->Free(g_mapSymbolIndex);
        g_mapSymbolIndex = nullptr;
    }
    delete g_mapSymbolPool;
    g_mapSymbolPool = nullptr;
}
