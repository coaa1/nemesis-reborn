#pragma once
#include "stl/deque.h"
#include "stl/map.h"
#include "stl/string.h"
#include "base/Geometry.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/TranslationTable.h"
#include "resource/XmlParser.h"

class CVXPersistStream;
class CVXPersistent;
class MapNote;
class MapNoteData;
class Point32;
class TranslationTable;
class XmlTagHandler;

#pragma pack(push, 2)
class MapNoteData : public CVXPersistent
{
public:
    virtual ~MapNoteData();
    virtual void Persist(CVXPersistStream* stream);
    MapNoteData(const MapNoteData& source);
    MapNoteData() : CVXPersistent(), text(), icon(), mapName()
    {
    }
    MapNoteData* Assign(const MapNoteData* source)
    {
        text = source->text;
        icon = source->icon;
        location = source->location;
        mapName = source->mapName;
        noteId = source->noteId;
        return this;
    }

    stl::string text;
    stl::string icon;
    Point32 location;
    stl::string mapName;
    int noteId;
};

class ActiveNoteCollection : public CVXPersistent
{
public:
    virtual ~ActiveNoteCollection();
    virtual void Persist(CVXPersistStream* stream);
    ActiveNoteCollection();
    int GiveNote(stl::string name, bool silent);
    int RemoveNote(stl::string name);

    stl::map<stl::string, MapNoteData> notes;
};

class MapNote : public MapNoteData
{
public:
    virtual ~MapNote() {}
    MapNote(const MapNote& source);
    MapNote() : MapNoteData(), id() {}

    stl::string id;
};

// Provisional XML note parser holding destination containers and insertion state.
class MapNoteXmlParser : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    MapNoteXmlParser(void* target, bool sequence) : XmlTagHandler(), destination(static_cast<stl::map<stl::string, MapNoteData>*>(target)), noteSequence(nullptr), useSequence(sequence ? 1 : 0), initialState(1)
    {
    }

    stl::map<stl::string, MapNoteData>* destination;
    stl::deque<MapNote>* noteSequence;
    int useSequence;
    unsigned int initialState;
};

// Owns string-keyed note values, a note deque, and optional translations.
class MapNoteCollection
{
public:
    MapNoteCollection();
    ~MapNoteCollection();
    const char* SaveXml(const char* filename, int useSequence);
    const char* SaveTranslationTable(const char* filename);
    const char* LoadXml(const char* filename, int useSequence, int gameData);
    int LoadTranslations(const char* path, char direct);

    stl::map<stl::string, MapNoteData> definitions;
    stl::deque<MapNote> notes;
    TranslationTable* translations;
};
#pragma pack(pop)

MapNoteData* FindNoteDefinition(stl::string name);

extern const char kNoteTag[5];
extern const char kNotesTag[6];
extern TranslationTable* g_noteLoadTranslations;
