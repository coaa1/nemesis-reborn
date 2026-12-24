#pragma once
#include "stl/string.h"



#pragma pack(push, 2)
// An XML attribute name and value.
struct TranslationXmlAttribute
{

    const char* name;
    const char* value;
};
#pragma pack(pop)

void ExportGameTranslationTables(char* name);
void ExportDirectoryTranslationTables(const char* sourceDirectory, const char* outputDirectory);
void ExportConversationSoundTranslationTables(stl::string sourceDirectory, stl::string destinationDirectory, const char* soundDirectory);
void ExportMapNoteTranslationTable(stl::string sourceDirectory, stl::string destinationDirectory);
void ExportItemTranslationTemplate(stl::string sourcePath, stl::string destinationPath);
const char* ExportObjectNameTranslationTemplate(stl::string sourceDirectory, stl::string destinationDirectory);

extern const char kLocalDirectory[7];
extern const char kMapsDirectory[6];
extern const char g_mapNotesFileName[10];
