#pragma once
#include "stl/map.h"
#include "stl/string.h"
#include "game/Query.h"
#include "resource/File.h"
#include "resource/XmlParser.h"
#include "world/MapObject.h"
#include "world/World.h"

class CFile;
class CVXGroupQuery;
class CVXMapObj;
class MapFileCodec;
struct MapLoadParameters;
class MapMetadata;
class World;

#pragma pack(push, 2)
// Provisional polymorphic map-grid and object XML codec with parsing state.
class MapFileCodec : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    const char* ExportCoarseTerrainGrid(const char* filename);
    const char* ExportTerrainCoverageGrid(const char* filename);
    const char* LoadPassabilityGrid(const char* filename);
    const char* LoadTerrainGrid(CFile* stream);
    const char* SaveMapGrids(const char* baseName);
    const char* LoadMapGrids(const char* baseName);
    const char* ExportMapObjectsXml(CFile* stream);
    const char* ExportMapObjectsXmlToFile(const char* filename);
    MapFileCodec(World* world) : map(world), currentObjectNumber(0)
    {
    }
    ~MapFileCodec()
    {
    }

    World* map;
    int nextObjectNumber;
    stl::map<CVXMapObj*, unsigned int> objectNumbers;
    stl::map<unsigned int, CVXMapObj*> pendingObjects;
    CVXGroupQuery* currentObjectNumber;
    stl::string currentText;
};

// Spatial export visitor containing filter, stream, status, settlement selector, and codec.
class MapObjectExportContext
{
public:
    int ExportScriptObject(CVXMapObj* object);

    unsigned int objectFlagMask;
    CFile* stream;
    int status;
    int settlementId;
    MapFileCodec* codec;
};

// An owning file handle.
struct FileHandle
{
    explicit FileHandle(CFile* file) : stream(file)
    {
    }
    ~FileHandle()
    {
        delete stream;
    }

    CFile* stream;
};
#pragma pack(pop)

const char* LoadCurrentMap(MapLoadParameters* parameters, int loadObjects, int initialize);
const char* LoadCurrentMapAfterXmlParse(const char* xmlSource, MapMetadata* parameters, int loadObjects, int initialize);

extern const int kTerrainResourceVirtualBaseOffset;
extern CFile* (__cdecl*g_openFile)(const char*, int, const char**);
extern char g_scriptObjectTag[10];
