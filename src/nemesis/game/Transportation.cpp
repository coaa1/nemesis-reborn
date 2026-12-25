#include "game/Transportation.h"

#include "base/Geometry.h"
#include "engine/Environment.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "game/TownHall.h"
#include "world/RandomMapGenerator.h"

#include "stl/map.h"
#include "stl/string.h"

namespace
{
enum
{
    kNoInn = -1,
    kInnPathCapacity = 1024
};

enum
{
    kInitialInnState = 3
};

enum InnState
{
    kFirstInnState = 1,
    kLastInnState = 3
};

const int kMinimumInnState = 1;
const int kMaximumInnState = 3;

int ClampInnState(int state)
{
    if (state < kMinimumInnState)
    {
        return kMinimumInnState;
    }
    if (state > kMaximumInnState)
    {
        return kMaximumInnState;
    }
    return state;
}
}

int QueryInnsEnvironmentEntry()
{
    return g_environment->GetInt("/Inns/");
}

stl::string GetInnKeyById(int innId)
{
    char innPath[kInnPathCapacity];
    sprintf(innPath, "/Inns/%d", innId);
    if (!g_environment->GetInt(innPath))
    {
        return stl::string(kEmptyTextLiteral);
    }
    return stl::string(innPath) + kDirectorySlashSuffix;
}

stl::string FindInnKey(stl::string mapFolder, stl::string name)
{
    const int innCount = g_environment->GetInt("/Inns/");
    for (int innId = 0; innId < innCount; ++innId)
    {
        char innPath[kInnPathCapacity];
        sprintf(innPath, "/Inns/%d", innId);
        if (!g_environment->GetInt(innPath))
        {
            continue;
        }

        const stl::string innKey = stl::string(innPath) + kDirectorySlashSuffix;
        if (mapFolder == g_environment->GetString(innKey + kInnMapFolderProperty)
            && name == g_environment->GetString(innKey + kInnNameProperty))
        {
            return innKey;
        }
    }
    return stl::string(kEmptyTextLiteral);
}

stl::string GetObjectInnKey(void* object)
{
    const CVXTownHall* inn = static_cast<const CVXTownHall*>(object);
    if (inn->innId == kNoInn)
    {
        return stl::string(kEmptyTextLiteral);
    }
    return GetInnKeyById(inn->innId);
}

void RemoveInn(stl::string prefix, CVXTownHall* inn)
{
    stl::string innPath = prefix;
    innPath.erase(innPath.size() - 1);
    g_environment->SetInt(innPath, 0);

    g_environment->entries.erase(prefix + kInnMapFolderProperty);
    g_environment->entries.erase(prefix + kInnNameProperty);
    g_environment->entries.erase(prefix + kInnDisplayNameProperty);
    g_environment->entries.erase(prefix + kInnStateProperty);
    g_environment->entries.erase(prefix + kCoordinateXText);
    g_environment->entries.erase(prefix + kCoordinateYText);
    if (inn)
    {
        inn->innId = kNoInn;
    }
}

stl::string RegisterInn(void* object)
{
    const int innCount = g_environment->GetInt("/Inns/");
    char innPath[kInnPathCapacity];
    int innId = 0;
    for (; innId < innCount; ++innId)
    {
        sprintf(innPath, "/Inns/%d", innId);
        if (!g_environment->GetInt(innPath))
        {
            break;
        }
    }
    if (innId == innCount)
    {
        g_environment->SetInt("/Inns/", innCount + 1);
    }

    sprintf(innPath, "/Inns/%d", innId);
    const stl::string innKey = stl::string(innPath) + kDirectorySlashSuffix;
    g_environment->SetInt(innPath, 1);
    g_environment->SetString(innKey + kInnMapFolderProperty, g_game->name);
    g_environment->SetString(innKey + kInnNameProperty, kEmptyTextLiteral);
    g_environment->SetString(innKey + kInnDisplayNameProperty, kEmptyTextLiteral);
    g_environment->SetInt(innKey + kInnStateProperty, kInitialInnState);
    g_environment->SetInt(innKey + kCoordinateXText, 0);
    g_environment->SetInt(innKey + kCoordinateYText, 0);

    CVXTownHall* inn = static_cast<CVXTownHall*>(object);
    inn->innId = innId;
    return stl::string(innKey);
}

Point16 GetInnPosition(stl::string prefix)
{
    const short x = static_cast<short>(g_environment->GetInt(prefix + kCoordinateXText));
    const short y = static_cast<short>(g_environment->GetInt(prefix + kCoordinateYText));
    return Point16(x, y);
}

void SetInnPosition(stl::string prefix, Point16 position)
{
    g_environment->SetInt(prefix + kCoordinateXText, position.x);
    g_environment->SetInt(prefix + kCoordinateYText, position.y);
}

stl::string GetInnName(stl::string prefix)
{
    return g_environment->GetString(prefix + kInnNameProperty);
}

void SetInnName(stl::string prefix, stl::string name)
{
    g_environment->SetString(prefix + kInnNameProperty, name);

    // An inn without a display name shows its name.
    if (GetInnDisplayName(prefix) == kEmptyTextLiteral)
    {
        SetInnDisplayName(prefix, name);
    }
}

stl::string GetInnDisplayName(stl::string prefix)
{
    return g_environment->GetString(prefix + kInnDisplayNameProperty);
}

// Compiler gap: not proven equal to the original (different: 49 of 59 trials agree. First difference: return value: original 0x44, rebuilt 0x0). The game runs the original machine code for this function.
void SetInnDisplayName(stl::string prefix, stl::string text)
{
    g_environment->SetString(prefix + "display_name", text);
}

stl::string GetInnMapFolder(stl::string prefix)
{
    return g_environment->GetString(prefix + kInnMapFolderProperty);
}

stl::string GetInnMapName(stl::string prefix)
{
    const stl::string mapFolder = g_environment->GetString(prefix + kInnMapFolderProperty);
    const stl::map<stl::string, stl::string>::iterator mapEntry = g_game->mapNames.find(mapFolder);
    if (mapEntry == g_game->mapNames.end())
    {
        return kEmptyTextLiteral;
    }
    return mapEntry->second;
}

int GetInnState(stl::string prefix)
{
    const int state = g_environment->GetInt(prefix + kInnStateProperty);
    if (state < kFirstInnState)
    {
        return kFirstInnState;
    }
    return state > kLastInnState ? kLastInnState : state;
}

void SetInnState(stl::string prefix, int state)
{
    g_environment->SetInt(prefix + "state", ClampInnState(state));
}

TransportationInn::~TransportationInn()
{
}

TransportationInn::TransportationInn()
{
}

TransportationInn::TransportationInn(const TransportationInn& source)
    : x(source.x), y(source.y), state(source.state), name(source.name), displayName(source.displayName),
      mapFolder(source.mapFolder), mapName(source.mapName)
{
}

TransportationInn* TransportationInn::Assign(const TransportationInn* source)
{
    x = source->x;
    y = source->y;
    state = source->state;
    name = source->name;
    displayName = source->displayName;
    mapFolder = source->mapFolder;
    mapName = source->mapName;
    return this;
}
