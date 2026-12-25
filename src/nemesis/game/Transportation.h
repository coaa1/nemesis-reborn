#pragma once
#include "stl/string.h"
#include "base/Geometry.h"

class CVXTownHall;
class Point16;

#pragma pack(push, 2)
// Map coordinates and inn state stored together in position records.
struct InnPosition
{

    int x;
    int y;
    unsigned int state;
};

// Inn entry containing position, state, name, display name, and map strings.
class TransportationInn
{
public:
    ~TransportationInn();
    TransportationInn();
    TransportationInn(const TransportationInn& source);
    TransportationInn* Assign(const TransportationInn* source);

    int x;
    int y;
    int state;
    stl::string name;
    stl::string displayName;
    stl::string mapFolder;
    stl::string mapName;
};
#pragma pack(pop)

int QueryInnsEnvironmentEntry();
stl::string GetInnKeyById(int innId);
stl::string FindInnKey(stl::string mapFolder, stl::string name);
stl::string GetObjectInnKey(void* object);
void RemoveInn(stl::string prefix, CVXTownHall* inn);
stl::string RegisterInn(void* object);
Point16 GetInnPosition(stl::string prefix);
void SetInnPosition(stl::string prefix, Point16 position);
stl::string GetInnName(stl::string prefix);
void SetInnName(stl::string prefix, stl::string name);
stl::string GetInnDisplayName(stl::string prefix);
void SetInnDisplayName(stl::string prefix, stl::string text);
stl::string GetInnMapFolder(stl::string prefix);
stl::string GetInnMapName(stl::string prefix);
int GetInnState(stl::string prefix);
void SetInnState(stl::string prefix, int state);

extern const char kCoordinateYText[2];
extern const char kCoordinateXText[2];
extern const char kInnStateProperty[6];
extern const char kInnDisplayNameProperty[13];
extern const char kInnMapFolderProperty[11];
