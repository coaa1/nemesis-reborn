#pragma once
#include "stl/deque.h"
#include "stl/string.h"
#include "engine/ScriptObjectList.h"

class CVXCmd;
class CVXMapObj;
class CVXPersistStream;
class ScriptObjectList;

void InitializeScriptObjectStoreBin();
void PersistScriptObjectStoreBin(CVXPersistStream* archive);
void DestroyStoreBinObjects();
CVXMapObj* FindStoreBinObject(CVXMapObj* reference, stl::string name);
void DumpStoreBinContents();
unsigned char DestroyDequeObjects(stl::deque<CVXCmd*>::iterator first, stl::deque<CVXCmd*>::iterator last, unsigned char result);
void PersistObjectDeque(CVXPersistStream* stream, stl::deque<CVXCmd*>* objects, const char* tag, const char* objectTag);

extern ScriptObjectList g_scriptObjectStoreBin;
extern const int* g_scriptObjectStoreBinVirtualBaseTable;
extern stl::deque<unsigned short> g_scriptObjectStoreBin_8c6b30;
extern unsigned short* g_storeBinBeginBlockStart;
extern unsigned short* g_storeBinBeginBlockEnd;
extern unsigned short** g_storeBinBeginMapEntry;
extern unsigned short* g_storeBinEndCursor;
extern unsigned short* g_storeBinEndBlockStart;
extern unsigned short* g_storeBinEndBlockEnd;
extern unsigned short** g_storeBinEndMapEntry;
extern unsigned short** g_storeBinAllocationMap;
extern unsigned int g_storeBinAllocationMapCapacity;
