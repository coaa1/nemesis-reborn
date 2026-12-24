#pragma once

class CFile;
class FSPtrPool;
struct MapSymbol;

#pragma pack(push, 2)
// A linker-map symbol with its section, relative offset, address, name and module.
struct MapSymbol
{

    MapSymbol* next;
    unsigned int section;
    unsigned int sectionOffset;
    unsigned int address;
    char name[128];
    char module[64];
};
#pragma pack(pop)

const char* ReadMapSymbols(CFile* file, unsigned int* offset);
const char* LoadMapFileSymbols(const char* filename);
int CompareMapSymbolAddresses(const void* left, const void* right);
MapSymbol* FindMapSymbolForAddress(unsigned int address);
void SimplifyDecoratedSymbolName(const char* name, char* output, short capacity);
const char* FormatAddressWithSymbol(unsigned int address, MapSymbol* symbol, char* output);
void ReleaseMapSymbolResources();

extern char g_mapSymbolLineBuffer[10240];
extern MapSymbol* g_mapSymbols;
extern FSPtrPool* g_mapSymbolPool;
extern unsigned int g_mapSymbolCount;
extern MapSymbol** g_mapSymbolIndex;
