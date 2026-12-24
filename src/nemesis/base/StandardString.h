#pragma once
#include "stl/string.h"



void DestroyNonameString();

extern unsigned char g_pairedStringArrayDestructionFlags;
extern unsigned char g_singleStringArrayDestructionFlags;
extern stl::string g_decorNames[256];
extern unsigned int g_maxDecorType;
extern stl::string g_globalLogPath;
extern char* g_debugCopyDirectoryEnd;
extern char* g_emptyStringAfterTestFilenameAllocationEnd;
extern stl::string g_gameSpyServiceName;
extern char* g_serviceCommandSuffixEnd;
extern char* g_emptyStringBetweenEmptyBuffersAllocationEnd;
extern stl::string g_batchRunLogPath;
extern char* g_emptyStringBeforeAppendBufferAllocationEnd;
extern char* g_appendBufferAllocationEnd;
extern char* g_comparisonReferenceStringAllocationEnd;
