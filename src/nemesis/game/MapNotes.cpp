#include "game/MapNotes.h"

#include "base/Geometry.h"
#include "base/TextParsing.h"
#include "editor/ConversationEditor.h"
#include "editor/NoteProperties.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptMap.h"
#include "graphics/VXImage.h"
#include "platform/DirectoryEnumerator.h"
#include "resource/File.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/TranslationTable.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "ui/GameConsole.h"
#include "ui/GameMenu.h"
#include "ui/MapNoteMarker.h"
#include "ui/NotesWindow.h"
#include "ui/NotificationManager.h"
#include "world/MapFileCodec.h"

#include "stl/algorithm.h"
#include "stl/memory.h"
#include "stl/string.h"

namespace
{
const int kUnspecifiedNoteCoordinate = -1;

void CopyMapNoteForSequence(MapNoteData& destination, const MapNoteData& source)
{
    destination.text = source.text;
    destination.icon = source.icon;
    destination.mapName = source.mapName;
    destination.location = source.location;
}

void AssignMapNoteString(stl::string& destination, const stl::string& source)
{
    if (&destination != &source)
    {
        destination.assign(source.begin(), source.end());
    }
}

void AssignMapNoteXmlString(stl::string& destination, const stl::string& decoded)
{
    destination.assign(decoded.c_str());
}

void CopyMapNoteForSequence(MapNote& destination, const MapNoteData& source)
{
    destination.text.assign(source.text.begin(), source.text.end());
    destination.icon.assign(source.icon.begin(), source.icon.end());
    destination.mapName.assign(source.mapName.begin(), source.mapName.end());
    destination.location = source.location;
}

constexpr int kNoteExplorationRadius = 300;
constexpr unsigned int kMarkerNotification = 0x29007600;
constexpr unsigned int kMarkerNotificationDelay = 100;

void CopyNoteDefinition(MapNoteData& destination, const MapNoteData& source)
{
    destination.CVXPersistent::operator=(source);
    destination.text = source.text;
    destination.icon = source.icon;
    destination.location = source.location;
    destination.mapName = source.mapName;
    destination.noteId = source.noteId;
}

enum
{
    MapNoteFileWriteMode = 15,
    MapNoteXmlBufferSize = 2048,
    MapNoteIndent = 2,
    MapNoteAttributeIndent = 3
};

enum
{
    MapNoteRootIndent = 1
};

struct MapNoteXmlWriter
{
    CFile* file;
    const char* error;
    char buffer[MapNoteXmlBufferSize];

    explicit MapNoteXmlWriter(const char* filename) : file(nullptr), error(nullptr)
    {
        file = g_openFile(filename, MapNoteFileWriteMode, &error);
    }

    ~MapNoteXmlWriter()
    {
        delete file;
    }

    bool WriteBytes(unsigned int count)
    {
        error = file->Write(buffer, count, nullptr);
        return error == nullptr;
    }

    bool WriteText()
    {
        return WriteBytes(strlen(buffer));
    }

    bool WriteTabs(unsigned int count)
    {
        stl::fill_n(buffer, count, '\t');
        return WriteBytes(count);
    }

    bool WriteTag(const char* format, const char* tag)
    {
        return WriteBytes(sprintf(buffer, format, tag, 0));
    }

    bool WriteLineBreak()
    {
        sprintf(buffer, "\r\n");
        return WriteText();
    }

    template<class Value>
    bool WriteAttribute(const char* key, const char* format, Value value)
    {
        sprintf(buffer, format, value);
        {
            stl::string escaped = EscapeXmlText(buffer);
            sprintf(buffer, "%s=\"%s\"", key, escaped.c_str());
        }
        return WriteText();
    }

    bool WriteNote(const stl::string& id, const MapNoteData& data)
    {
        stl::string noteTag(kNoteTag, kNoteTag + strlen(kNoteTag));
        return WriteTabs(MapNoteIndent)
            && WriteTag("<%s", kNoteTag)
            && WriteLineBreak()
            && WriteTabs(MapNoteAttributeIndent)
            && WriteAttribute("id", "%s", id.c_str())
            && WriteLineBreak()
            && WriteTabs(MapNoteAttributeIndent)
            && WriteAttribute("text", "%s", data.text.c_str())
            && WriteLineBreak()
            && WriteTabs(MapNoteAttributeIndent)
            && WriteAttribute("icon", "%s", data.icon.c_str())
            && WriteLineBreak()
            && WriteTabs(MapNoteAttributeIndent)
            && WriteAttribute("map", "%s", data.mapName.c_str())
            && WriteLineBreak()
            && WriteTabs(MapNoteAttributeIndent)
            && WriteAttribute("locationx", "%d", data.location.x)
            && WriteLineBreak()
            && WriteTabs(MapNoteAttributeIndent)
            && WriteAttribute("locationy", "%d", data.location.y)
            && WriteTag("/>\r\n", kNoteTag);
    }
};

const unsigned int kNotesReadBufferCapacity = 4096;
}

void MapNoteData::Persist(CVXPersistStream* stream)
{
    stream->SerializeString(&text, "text");
    stream->SerializeString(&icon, "icon");
    stream->SerializeString(&mapName, "mapname");
    stream->SerializeIntPair(&location.x, "location");
    stream->SerializeInt(&noteId, "key");
}

const char* MapNoteXmlParser::ParseTag(unsigned int unused, void* element)
{
    MapNoteData note;
    note.noteId = 0;
    stl::string id;
    const XmlElement& node = *static_cast<const XmlElement*>(element);
    if (stricmp(node.name, kNoteTag) != 0)
    {
        return nullptr;
    }

    note.location = Point32(kUnspecifiedNoteCoordinate, kUnspecifiedNoteCoordinate);
    for (unsigned int index = 0; index < node.attributeCount;)
    {
        bool advance = true;
        if (stricmp(node.attributes[index].name, "text") == 0)
        {
            {
                AssignMapNoteXmlString(note.text, UnescapeXmlText(node.attributes[index].value));
            }
            if (g_noteLoadTranslations)
            {
                AssignMapNoteString(note.text, g_noteLoadTranslations->TranslateNoteText(note.text, stl::string(kEmptyTextLiteral)));
            }
            if (++index >= node.attributeCount)
            {
                break;
            }
            advance = false;
        }
        if (stricmp(node.attributes[index].name, "id") == 0)
        {
            AssignMapNoteXmlString(id, UnescapeXmlText(node.attributes[index].value));
            if (++index >= node.attributeCount)
            {
                break;
            }
            advance = false;
        }
        if (stricmp(node.attributes[index].name, "map") == 0)
        {
            AssignMapNoteXmlString(note.mapName, UnescapeXmlText(node.attributes[index].value));
            if (++index >= node.attributeCount)
            {
                break;
            }
            advance = false;
        }
        if (stricmp(node.attributes[index].name, "icon") == 0)
        {
            AssignMapNoteXmlString(note.icon, UnescapeXmlText(node.attributes[index].value));
            if (++index >= node.attributeCount)
            {
                break;
            }
            advance = false;
        }
        if (stricmp(node.attributes[index].name, "locationx") == 0)
        {
            note.location.x = ParseDecimalTextInteger(
                reinterpret_cast<const unsigned char*>(UnescapeXmlText(node.attributes[index].value).c_str()));
            if (++index >= node.attributeCount)
            {
                break;
            }
            advance = false;
        }
        if (stricmp(node.attributes[index].name, "locationy") == 0)
        {
            note.location.y = ParseDecimalTextInteger(
                reinterpret_cast<const unsigned char*>(UnescapeXmlText(node.attributes[index].value).c_str()));
            if (++index >= node.attributeCount)
            {
                break;
            }
            advance = false;
        }
        if (advance)
        {
            ++index;
        }
    }

    if (useSequence)
    {
        MapNote entry;
        CopyMapNoteForSequence(entry, note);
        entry.id.assign(id.begin(), id.end());
        entry.noteId = initialState++;
        noteSequence->push_back(entry);
    }
    else
    {
        (*destination)[id].Assign(&note);
    }
    return nullptr;
}

MapNoteData::~MapNoteData()
{
}

MapNoteCollection::MapNoteCollection()
    : definitions(stl::less<stl::string>()), translations(nullptr)
{
}

MapNoteCollection::~MapNoteCollection()
{
    delete translations;
    translations = nullptr;
}

const char* MapNoteCollection::SaveXml(const char* filename, int useSequence)
{
    MapNoteXmlWriter writer(filename);
    if (writer.error)
    {
        return writer.error;
    }
    stl::string rootTag(kNotesTag, kNotesTag + strlen(kNotesTag));
    if (!writer.WriteTabs(MapNoteRootIndent) || !writer.WriteTag("<%s>\r\n", kNotesTag))
    {
        return writer.error;
    }

    if (useSequence)
    {
        for (auto note = notes.begin(); note != notes.end(); ++note)
        {
            if (!writer.WriteNote(note->id, *note))
            {
                return writer.error;
            }
        }
    }
    else
    {
        for (auto definition = definitions.begin(); definition != definitions.end(); ++definition)
        {
            if (!writer.WriteNote(definition->first, definition->second))
            {
                return writer.error;
            }
        }
    }

    if (!writer.WriteTabs(MapNoteRootIndent))
    {
        return writer.error;
    }
    writer.WriteTag("</%s>\r\n", kNotesTag);
    return writer.error;
}

const char* MapNoteCollection::LoadXml(const char* filename, int useSequence, int gameData)
{
    if (useSequence)
    {
        notes.clear();
        MapNoteXmlParser handler(&notes, true);
        XmlParseContext parser(&handler, g_memoryPointerPool, 0);
        return static_cast<const char*>(parser.ParseFile(filename, kNotesReadBufferCapacity));
    }

    g_noteLoadTranslations = g_localizationMountState.CreateTranslationsWhenEnabled(
        gameData ? "LocalGameData/Notes.xml" : "LocalMapData/Notes.xml");
    definitions.clear();
    MapNoteXmlParser handler(&definitions, false);
    XmlParseContext parser(&handler, g_memoryPointerPool, 0);
    const char* error = static_cast<const char*>(parser.ParseFile(filename, kNotesReadBufferCapacity));
    delete g_noteLoadTranslations;
    g_noteLoadTranslations = nullptr;
    return error;
}

int MapNoteCollection::LoadTranslations(const char* path, char direct)
{
    delete translations;
    translations = nullptr;
    translations = new TranslationTable(kEmptyTextLiteral);
    if (direct)
        return translations->LoadResultTranslations(path);

    DialogFileSearch entry;
    for (const char* error = g_findFirst(&entry, path); !error; error = g_findNext(&entry))
    {
        if (entry.attributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            const stl::string filename = stl::string(path) + entry.filename + kDirectorySlashSuffix + "Notes.xml";
            translations->LoadResultTranslations(filename.c_str());
        }
    }
    return 0;
}

MapNoteData::MapNoteData(const MapNoteData& source)
    : CVXPersistent(), text(source.text), icon(source.icon), location(source.location),
      mapName(source.mapName), noteId(source.noteId)
{
}

MapNote::MapNote(const MapNote& source) : MapNoteData(source), id(source.id)
{
}

ActiveNoteCollection::ActiveNoteCollection() : notes(stl::less<stl::string>())
{
}

// Compiler gap: not proven equal to the original (LoadRLEImage's out-parameter slot is uninitialised in the original and VC6 reuses the stack slot of the map iterator from notes[name], so the original passes a stale node pointer; modern MSVC places the local in the spilled this slot instead, and the slot sharing cannot be reproduced without storage aliasing). The game runs the original machine code for this function.
int ActiveNoteCollection::GiveNote(stl::string name, bool silent)
{
    MapNoteData* definition = FindNoteDefinition(name);
    if (!definition)
    {
        if (g_showScriptCompilationErrorsInConsole)
        {
            PrintConsoleFormatted(g_game->console, "'GiveNote': Note named '%s' not found!", name.c_str());
        }
        return 0;
    }

    if (notes.find(name) != notes.end())
    {
        return 0;
    }

    CopyNoteDefinition(notes[name], *definition);
    if (definition->location.x != kUnspecifiedNoteCoordinate &&
        definition->location.y != kUnspecifiedNoteCoordinate &&
        definition->mapName == g_game->mapName)
    {
        CVXImage* image;
        if (LoadRLEImage(definition->icon.c_str(), &image))
        {
            image = nullptr;
        }
        if (image)
        {
            MapNoteMarker* marker = new MapNoteMarker(name, image);
            marker->PostNotification(marker, kMarkerNotification, 0, 0, kMarkerNotificationDelay);
        }

        unsigned int playerIndex = static_cast<unsigned int>(stl::distance(g_game->players, g_game->currentPlayer));
        unsigned int playerMask = 1u << (playerIndex & 31);
        g_world->explorationMap->AddExploration(
            definition->location.x, definition->location.y, kNoteExplorationRadius, playerMask);
    }

    if (!silent)
    {
        ShowNotification("note added", "", -1, -1, -1);
        PrintConsoleFormatted(g_game->console, definition->text.c_str());
    }
    RefreshNotesWindow();
    return 0;
}

int ActiveNoteCollection::RemoveNote(stl::string name)
{
    if (notes.erase(name))
    {
        ShowNotification("note removed", "", -1, -1, -1);
        RefreshNotesWindow();
    }
    else if (g_showScriptCompilationErrorsInConsole)
    {
        PrintConsoleFormatted(g_game->console, "'RemoveNote': Note named '%s' not found!", name.c_str());
    }
    return 0;
}

MapNoteData* FindNoteDefinition(stl::string name)
{
    auto found = g_mapNoteDefinitions->definitions.find(name);
    if (found != g_mapNoteDefinitions->definitions.end())
    {
        return &found->second;
    }

    found = g_gameNoteDefinitions->definitions.find(name);
    return found == g_gameNoteDefinitions->definitions.end() ? nullptr : &found->second;
}

void ActiveNoteCollection::Persist(CVXPersistStream* stream)
{
    PersistTagScope root(stream, "notes");
    int count;
    {
        XmlTagScope properties(stream, "properties");
        if (!stream->loading)
        {
            count = static_cast<int>(notes.size());
            stream->SerializeInt(&count, "count");
        }
        else
        {
            g_gameNoteDefinitions->LoadXml("CurrentGame/Notes.xml", 0, 1);
            g_gameNoteDefinitions->LoadTranslations("LocalGameData/Notes.xml", 1);
            g_mapNoteDefinitions->LoadXml("CurrentMap/Notes.xml", 0, 0);
            g_mapNoteDefinitions->LoadTranslations("LocalGameData/Maps/", 0);
            stream->SerializeInt(&count, "count");
            notes.clear();
        }
    }

    auto next = notes.begin();
    for (unsigned int index = 0; index < static_cast<unsigned int>(count); ++index)
    {
        XmlTagScope noteScope(stream, "note");
        MapNoteData unusedNote;
        stl::string id;
        MapNoteData* value;
        if (!stream->loading)
        {
            stl::string savedId = next->first;
            stream->SerializeString(&savedId, "id");
            value = &next->second;
            ++next;
        }
        else
        {
            stream->SerializeString(&id, "id");
            value = &notes[id];
        }
        value->Persist(stream);
    }
}
