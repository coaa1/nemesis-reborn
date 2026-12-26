#include "editor/TranslationExport.h"

#include "editor/BuildingImportDialog.h"
#include "editor/ConversationEditor.h"
#include "editor/ScriptObjectNameCollector.h"
#include "engine/Conversation.h"
#include "game/ItemDefinitionLibrary.h"
#include "game/MapNotes.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "graphics/VXImage.h"
#include "platform/DirectoryEnumerator.h"
#include "resource/File.h"
#include "resource/FileService.h"
#include "resource/NativeFile.h"
#include "resource/TranslationTable.h"
#include "resource/XmlParser.h"
#include "ui/GameConsole.h"
#include "world/MapFileCodec.h"

#include "stl/algorithm.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
enum
{
    CreateFileForWriting = 0x0f,
    TranslationTemplateBufferCapacity = 2048,
    TableIndent = 1,
    EntryIndent = 2,
    AttributeIndent = 3
};

__declspec(noinline) void CollectObjectNames(
    ScriptObjectNameCollector& collector, const stl::string& path)
{
    collector.LoadXml(GetTranslatedStringData(path));
}

const char* WriteTemplateText(CFile* output, char* buffer, const char* text)
{
    strcpy(buffer, text);
    return output->Write(buffer, static_cast<unsigned int>(strlen(buffer)), nullptr);
}

const char* WriteTemplateIndent(CFile* output, char* buffer, unsigned int indentation)
{
    stl::fill_n(buffer, indentation, '\t');
    return output->Write(buffer, indentation, nullptr);
}

const char* WriteTemplateTag(
    CFile* output, char* buffer, const char* format, const char* tag)
{
    const int length = sprintf(buffer, format, tag, 0);
    return output->Write(buffer, length, nullptr);
}

const char* WriteEscapedTemplateAttribute(CFile* output, char* buffer, const char* name)
{
    {
        const stl::string escaped = EscapeXmlText(buffer);
        sprintf(buffer, "%s=\"%s\"", name, escaped.c_str());
    }
    return output->Write(buffer, static_cast<unsigned int>(strlen(buffer)), nullptr);
}

const char* WriteTemplateAttribute(CFile* output, char* buffer, const char* name, const char* value)
{
    sprintf(buffer, "%s", value);
    return WriteEscapedTemplateAttribute(output, buffer, name);
}

const char* WriteEmptyTemplateResult(CFile* output, char* buffer)
{
    {
        const stl::string empty(kEmptyTextLiteral);
        sprintf(buffer, "%s", empty.c_str());
    }
    return WriteEscapedTemplateAttribute(output, buffer, g_translationResultAttribute);
}

const char* WriteTranslationTemplate(CFile* output, const stl::vector<stl::string>& names)
{
    const stl::string tableTag(g_translationTableTag);
    char buffer[TranslationTemplateBufferCapacity];
    const char* error = WriteTemplateIndent(output, buffer, TableIndent);
    if (error)
    {
        return error;
    }
    error = WriteTemplateTag(output, buffer, "<%s>\r\n", g_translationTableTag);
    if (error)
    {
        return error;
    }
    for (unsigned int nameIndex = 0; nameIndex < names.size(); ++nameIndex)
    {
        const stl::string entryTag(g_translationEntryTag);
        error = WriteTemplateIndent(output, buffer, EntryIndent);
        if (error)
        {
            return error;
        }
        error = WriteTemplateTag(output, buffer, "<%s", g_translationEntryTag);
        if (error)
        {
            return error;
        }
        error = WriteTemplateText(output, buffer, "\r\n");
        if (error)
        {
            return error;
        }
        error = WriteTemplateIndent(output, buffer, AttributeIndent);
        if (error)
        {
            return error;
        }
        error = WriteTemplateAttribute(output, buffer, "text", names[nameIndex].c_str());
        if (error)
        {
            return error;
        }
        error = WriteTemplateText(output, buffer, "\r\n");
        if (error)
        {
            return error;
        }
        error = WriteTemplateIndent(output, buffer, AttributeIndent);
        if (error)
        {
            return error;
        }
        error = WriteEmptyTemplateResult(output, buffer);
        if (error)
        {
            return error;
        }
        error = WriteTemplateTag(output, buffer, "/>\r\n", g_translationEntryTag);
        if (error)
        {
            return error;
        }
    }
    error = WriteTemplateIndent(output, buffer, TableIndent);
    if (error)
    {
        return error;
    }
    return WriteTemplateTag(output, buffer, "</%s>\r\n", g_translationTableTag);
}

const unsigned int kNoConversationParameter = static_cast<unsigned int>(-1);

stl::string BuildTranslationExportPath(const stl::string& directory, const char* filename)
{
    stl::string combined;
    combined.reserve(directory.size() + strlen(filename));
    combined.append(directory);
    combined.append(filename);
    return stl::string(combined);
}
}

const char* ScriptObjectNameCollector::EndTag(unsigned int unused, void* element)
{
    return nullptr;
}

void ExportGameTranslationTables(char* name)
{
    stl::string mapDirectory = g_game->archiveName.c_str();
    if (mapDirectory.back() != '/')
    {
        mapDirectory += kDirectorySlashSuffix;
    }
    const stl::string outputDirectory =
        stl::string(kLocalDirectory) + mapDirectory + stl::string(name) + stl::string(kDirectorySlashSuffix);
    DeleteDirectoryContents(outputDirectory.c_str(), true, true);
    CreateDirectories(outputDirectory.c_str());
    ExportDirectoryTranslationTables("CurrentGame/", outputDirectory.c_str());
    if (g_game && g_game->console)
    {
        PrintConsoleFormatted(g_game->console, "Game translation tables are written to '%s'",
            outputDirectory.c_str());
    }
}

void ExportDirectoryTranslationTables(const char* sourceDirectory, const char* outputDirectory)
{
    const stl::string sourceRoot = sourceDirectory;
    const stl::string outputRoot = outputDirectory;
    g_createDirectory(outputRoot.c_str(), "conversations");
    g_createDirectory(outputRoot.c_str(), "maps");
    ExportConversationSoundTranslationTables(sourceRoot + "conversations/", outputRoot + "conversations/",
        "LocalGameData/conversations/");
    ExportMapNoteTranslationTable(sourceRoot, outputRoot);

    DialogFileSearch search;
    const char* error = g_findFirst(&search, (sourceRoot + kMapsDirectory).c_str());
    if (error)
    {
        return;
    }

    do
    {
        if (search.attributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            const stl::string mapDirectory =
                stl::string(kMapsDirectory) + stl::string(search.filename) + stl::string(kDirectorySlashSuffix);

            g_createDirectory((outputRoot + kMapsDirectory).c_str(), search.filename);
            g_createDirectory((outputRoot + mapDirectory).c_str(), "conversations");
            ExportConversationSoundTranslationTables(sourceRoot + mapDirectory + "conversations/",
                outputRoot + mapDirectory + "conversations/", "LocalMapData/conversations/");
            ExportMapNoteTranslationTable(sourceRoot + mapDirectory, outputRoot + mapDirectory);
            ExportItemTranslationTemplate(sourceRoot + "ItemsCustom.xml", outputRoot + "ItemsCustom.xml");
            ExportObjectNameTranslationTemplate(sourceRoot + mapDirectory, outputRoot + mapDirectory);
        }

        error = g_findNext(&search);
        if (error)
        {
            if (error != g_errorNoMoreFiles)
            {
                g_findClose(&search);
            }
            break;
        }
    } while (error != g_errorNoMoreFiles);
}

void ExportConversationSoundTranslationTables(
    stl::string sourceDirectory, stl::string destinationDirectory, const char* soundDirectory)
{
    ConversationData conversation;
    DialogFileSearch search;
    if (g_findFirst(&search, sourceDirectory.c_str()))
    {
        return;
    }

    for (;;)
    {
        const unsigned int filenameLength = strlen(search.filename);
        const unsigned int suffixLength = sizeof(".conv.xml") - 1;
        if (filenameLength > suffixLength &&
            _stricmp(search.filename + filenameLength - suffixLength, ".conv.xml") == 0)
        {
            {
                const stl::string sourcePath = BuildTranslationExportPath(sourceDirectory, search.filename);
                conversation.Load(sourcePath.c_str(), 0, 0, kNoConversationParameter);
            }
            const stl::string destinationPath = BuildTranslationExportPath(destinationDirectory, search.filename);
            conversation.ExportSoundTranslationTable(destinationPath.c_str(), soundDirectory);
        }

        const char* error = g_findNext(&search);
        if (error)
        {
            if (error != g_errorNoMoreFiles)
            {
                g_findClose(&search);
            }
            break;
        }
        if (!g_errorNoMoreFiles)
        {
            break;
        }
    }
}

void ExportMapNoteTranslationTable(stl::string sourceDirectory, stl::string destinationDirectory)
{
    MapNoteCollection notes;
    if (notes.LoadXml((sourceDirectory + g_mapNotesFileName).c_str(), 0, 0))
    {
        return;
    }
    notes.SaveTranslationTable((destinationDirectory + g_mapNotesFileName).c_str());
}

void ExportItemTranslationTemplate(stl::string sourcePath, stl::string destinationPath)
{
    ItemDefinitionLibrary items;
    if (!items.LoadXml(sourcePath.c_str()))
    {
        items.ExportTranslationTemplate(destinationPath.c_str());
    }
}

// Compiler gap: not proven equal to the original (different: 33 of 35 trials agree. First difference: call #0: the local passed by address starts with 0x0 in the original, 0x10783080 in the rebuilt). The game runs the original machine code for this function.
const char* ExportObjectNameTranslationTemplate(stl::string sourceDirectory, stl::string destinationDirectory)
{
    ScriptObjectNameCollector collector;
    CollectObjectNames(collector, sourceDirectory + "map.obj.xml");

    const char* error = nullptr;
    FileHandle output(g_openFile((destinationDirectory + "names.xml").c_str(), CreateFileForWriting, &error));
    if (error)
    {
        return error;
    }
    return WriteTranslationTemplate(output.stream, collector.names);
}
