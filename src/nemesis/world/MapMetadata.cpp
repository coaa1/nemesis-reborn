#include "world/MapMetadata.h"

#include "base/Logger.h"
#include "base/Memory.h"
#include "base/Strings.h"
#include "base/TextParsing.h"
#include "editor/ConversationEditor.h"
#include "engine/ScriptRegistry.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "game/Transportation.h"
#include "platform/DirectoryEnumerator.h"
#include "resource/File.h"
#include "resource/HPFileSystem.h"
#include "resource/IndexedHandlePool.h"
#include "resource/XmlParser.h"
#include "ui/GameControlLoader.h"
#include "world/MapFileCodec.h"

#include "stl/map.h"
#include "stl/string.h"

namespace
{
const unsigned int kMapXmlBufferCapacity = 2048;
const int kCreateForWriting = 15;
const unsigned int kXmlBufferSize = 2048;

// Writes indented XML tags to a file; after the first failure every further call does nothing.
class XmlTagWriter
{
public:
    explicit XmlTagWriter(CFile& outputFile) : file(outputFile), error(nullptr), depth(1)
    {
    }

    void BeginTag(const char* tag)
    {
        WriteIndent(depth);
        if (error)
            return;
        WriteBuffer(sprintf(buffer, "<%s", tag));
    }

    void WriteAttribute(const char* attribute, const stl::string& value)
    {
        if (!BeginAttribute())
            return;
        sprintf(buffer, "%s", value.c_str());
        EndAttribute(attribute);
    }

    void WriteAttribute(const char* attribute, int value)
    {
        if (!BeginAttribute())
            return;
        sprintf(buffer, "%d", value);
        EndAttribute(attribute);
    }

    void BeginChildren()
    {
        if (error)
            return;
        WriteBuffer(sprintf(buffer, ">\r\n"));
        ++depth;
    }

    void EndEmptyTag()
    {
        if (error)
            return;
        WriteBuffer(sprintf(buffer, "/>\r\n"));
    }

    void EndChildren(const char* tag)
    {
        --depth;
        WriteIndent(depth);
        if (error)
            return;
        WriteBuffer(sprintf(buffer, "</%s>\r\n", tag));
    }

    const char* GetError() const
    {
        return error;
    }

private:
    void WriteBuffer(unsigned int length)
    {
        error = file.Write(buffer, length, nullptr);
    }

    void WriteIndent(unsigned int tabCount)
    {
        if (error)
            return;
        memset(buffer, '\t', tabCount);
        WriteBuffer(tabCount);
    }

    // Every attribute stands on its own line, one level deeper than its tag.
    bool BeginAttribute()
    {
        if (error)
            return false;
        sprintf(buffer, "\r\n");
        WriteBuffer(strlen(buffer));
        WriteIndent(depth + 1);
        return !error;
    }

    // Expects the unescaped value in the buffer.
    void EndAttribute(const char* attribute)
    {
        sprintf(buffer, "%s=\"%s\"", attribute, EscapeXmlText(buffer).c_str());
        WriteBuffer(strlen(buffer));
    }

    CFile& file;
    const char* error;
    unsigned int depth;
    char buffer[kXmlBufferSize];
};

// Every tag function holds a copy of its tag name for as long as the tag is open.
const char* WriteNumberPairTag(XmlTagWriter& writer, const char* tag, const char* firstAttribute, int first,
    const char* secondAttribute, int second)
{
    const stl::string openTag(tag);
    writer.BeginTag(tag);
    writer.WriteAttribute(firstAttribute, first);
    writer.WriteAttribute(secondAttribute, second);
    writer.EndEmptyTag();
    return writer.GetError();
}

const char* WriteArtTag(XmlTagWriter& writer, const stl::string& exploredArt)
{
    const stl::string openTag(kMapArtTag);
    writer.BeginTag(kMapArtTag);
    writer.WriteAttribute("explored", exploredArt);
    writer.EndEmptyTag();
    return writer.GetError();
}

const char* WriteMapTag(CFile& file, const MapMetadata& metadata)
{
    const stl::string openTag(kMapTag);
    XmlTagWriter writer(file);
    writer.BeginTag(kMapTag);
    writer.WriteAttribute("name", metadata.name);
    writer.WriteAttribute("displayname", metadata.displayName);
    writer.WriteAttribute("descr", metadata.description);
    writer.BeginChildren();
    if (writer.GetError())
        return writer.GetError();

    if (const char* error = WriteNumberPairTag(writer, kMapSizeTag, kCoordinateXText, metadata.width,
            kCoordinateYText, metadata.height))
        return error;
    if (const char* error = WriteArtTag(writer, metadata.exploredArt))
        return error;
    if (const char* error = WriteNumberPairTag(writer, kMapExplorationTag, "NoFog", metadata.noFog,
            "NoExplore", metadata.noExplore))
        return error;
    if (const char* error = WriteNumberPairTag(writer, kMapStartPointTag, kCoordinateXText, metadata.startX,
            kCoordinateYText, metadata.startY))
        return error;

    writer.EndChildren(kMapTag);
    return writer.GetError();
}

bool IsAttribute(const XmlElement& tag, unsigned int index, const char* name)
{
    return index < tag.attributeCount && _stricmp(tag.attributes[index].name, name) == 0;
}

__forceinline int ParseInteger(const char* escapedText)
{
    return ParseDecimalTextInteger(reinterpret_cast<const unsigned char*>(UnescapeXmlText(escapedText).c_str()));
}
}

const char* ReadMapNameFromXml(const char* filename, stl::string* destination)
{
    MapMetadataReader* reader = new MapMetadataReader;
    if (!reader)
    {
        return g_outOfMemoryError;
    }

    XmlParseContext* parser = new XmlParseContext(reader, g_memoryPointerPool, 0);
    if (!parser)
    {
        delete reader;
        return g_variantSelectionError;
    }
    const char* error = static_cast<const char*>(parser->ParseFile(filename, kMapXmlBufferCapacity));
    *destination = reader->name;
    delete parser;
    delete reader;
    return error;
}

const char* MapMetadataReader::ParseTag(unsigned int unused, void* node)
{
    const XmlElement& element = *static_cast<const XmlElement*>(node);
    if (_stricmp(element.name, kMapTag) != 0)
        return nullptr;

    unsigned int index = 0;
    while (index < element.attributeCount)
    {
        bool consumed = false;
        if (_stricmp(element.attributes[index].name, "name") == 0)
        {
            name = UnescapeXmlText(element.attributes[index].value).c_str();
            if (++index >= element.attributeCount)
                return nullptr;
            consumed = true;
        }
        if (_stricmp(element.attributes[index].name, "descr") == 0)
        {
            description = UnescapeXmlText(element.attributes[index].value).c_str();
            if (++index >= element.attributeCount)
                return nullptr;
            consumed = true;
        }
        if (!consumed)
            ++index;
    }
    return nullptr;
}

const char* EnumerateMapNames(const char* directory, stl::map<stl::string, stl::string>* maps)
{
    const unsigned int kMapPathCapacity = 1024;
    const auto logError = [](const char* message)
    {
        const auto logger = []() -> Logger*
        {
            if (!g_logger)
            {
                g_logger = new Logger;
            }
            return g_logger;
        };
        if (logger()->reportInvalidThread)
        {
            LogFormatted(logger(), "\r\n ");
            LogFormattedWithContinuationPrefix(logger(), message);
        }
    };
    char path[kMapPathCapacity];
    const unsigned int prefixLength = StringLength(directory);
    if (prefixLength >= kMapPathCapacity)
    {
        logError("Path too long");
        return g_invalidCompressionArgumentError;
    }

    CopyMemory(path, directory, prefixLength + 1);
    DialogFileSearch search;
    for (const char* error = g_findFirst(&search, directory); !error; error = g_findNext(&search))
    {
        if (!(search.attributes & FILE_ATTRIBUTE_DIRECTORY))
        {
            continue;
        }

        const unsigned int nameLength = StringLength(search.filename);
        if (nameLength + prefixLength + sizeof("/map.xml") > kMapPathCapacity)
        {
            g_findClose(&search);
            logError("Path too long");
            return g_invalidCompressionArgumentError;
        }

        CopyMemory(path + prefixLength, search.filename, nameLength);
        path[prefixLength + nameLength] = '/';
        CopyString(path + prefixLength + nameLength + 1, "map.xml");

        stl::string mapName;
        if (ReadMapNameFromXml(path, &mapName))
        {
            logError("Error in map enumeration");
        }
        else
        {
            (*maps)[search.filename] = mapName;
        }
    }
    return nullptr;
}

const char* MapMetadata::ParseTag(unsigned int unused, void* node)
{
    const XmlElement& tag = *static_cast<const XmlElement*>(node);
    unsigned int index = 0;
    if (_stricmp(tag.name, "map") == 0)
    {
        while (index < tag.attributeCount)
        {
            const unsigned int firstUnread = index;
            if (IsAttribute(tag, index, "name"))
                name = UnescapeXmlText(tag.attributes[index++].value).c_str();
            if (IsAttribute(tag, index, "displayname"))
                displayName = UnescapeXmlText(tag.attributes[index++].value).c_str();
            if (IsAttribute(tag, index, "descr"))
                description = UnescapeXmlText(tag.attributes[index++].value).c_str();
            if (index == firstUnread)
                ++index;
        }
    }
    else if (_stricmp(tag.name, "size") == 0)
    {
        height = 0;
        width = 0;
        while (index < tag.attributeCount)
        {
            const unsigned int firstUnread = index;
            if (IsAttribute(tag, index, kCoordinateXText))
                width = ParseInteger(tag.attributes[index++].value);
            if (IsAttribute(tag, index, kCoordinateYText))
                height = ParseInteger(tag.attributes[index++].value);
            if (index == firstUnread)
                ++index;
        }
        if (!width || !height || width != height)
            return g_iniInvalidIntegerError;
    }
    else if (_stricmp(tag.name, "user_art") == 0)
    {
        while (index < tag.attributeCount)
        {
            const unsigned int firstUnread = index;
            if (IsAttribute(tag, index, "explored"))
                exploredArt = UnescapeXmlText(tag.attributes[index++].value).c_str();
            if (index == firstUnread)
                ++index;
        }
    }
    else if (_stricmp(tag.name, "expl") == 0)
    {
        while (index < tag.attributeCount)
        {
            const unsigned int firstUnread = index;
            if (IsAttribute(tag, index, "NoFog"))
                noFog = ParseInteger(tag.attributes[index++].value) != 0;
            if (IsAttribute(tag, index, "NoExplore"))
                noExplore = ParseInteger(tag.attributes[index++].value) != 0;
            if (index == firstUnread)
                ++index;
        }
    }
    else if (_stricmp(tag.name, "start_pt") == 0)
    {
        while (index < tag.attributeCount)
        {
            const unsigned int firstUnread = index;
            if (IsAttribute(tag, index, kCoordinateXText))
                startX = ParseInteger(tag.attributes[index++].value);
            if (IsAttribute(tag, index, kCoordinateYText))
                startY = ParseInteger(tag.attributes[index++].value);
            if (index == firstUnread)
                ++index;
        }
    }
    return nullptr;
}

const char* MapMetadata::WriteXmlFile(const char* path)
{
    const char* error = nullptr;
    CFile* file = g_openFile(path, kCreateForWriting, &error);
    if (!error)
        error = WriteMapTag(*file, *this);
    delete file;
    return error;
}
