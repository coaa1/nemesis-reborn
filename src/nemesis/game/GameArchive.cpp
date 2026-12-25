#include "game/Game.h"

#include "game/AdventureGame.h"
#include "game/GameSettings.h"
#include "game/ScriptEnvironment.h"
#include "resource/PersistStream.h"

#include "stl/string.h"

namespace
{
// @exceptions
const int kGameArchiveMagic = 0x76787367;

enum GameArchiveType
{
    kAdventureArchive = 1,
    kSessionArchive = 2
};
}

__forceinline TVXGameAdvSettings::TVXGameAdvSettings()
    : TVXGameSettings(DEFAULT_SYNC_SEED, DEFAULT_NORMAL_SEED)
{
}

int CVXGame::SaveGameXML(char* path)
{
    CVXPersistStreamSaveXML stream;
    try
    {
        stream.Open(path);
        SerializeGameState(&stream);
        stream.Close();
    }
    catch (const char* error)
    {
        return reinterpret_cast<int>(error);
    }
    return 0;
}

const char* CVXGame::SaveGameArchive(const char* filename)
{
    CVXPersistStreamSave stream;
    try
    {
        stream.Open(filename);
        SerializeGameState(&stream);
        stream.Close();
    }
    catch (const char* error)
    {
        return error;
    }
    return nullptr;
}

const char* CVXGame::ImportGameSettingsFromArchive(const char* filename)
{
    if (activeMapState)
    {
        EndGame();
    }
    CVXPersistStreamLoad stream;
    try
    {
        stream.Open(filename);
        SerializeGameState(&stream);
        stream.Close();
    }
    catch (const char* error)
    {
        return error;
    }
    return nullptr;
}

stl::string LoadGameArchiveMetadata(const char* filename)
{
    stl::string text;
    CVXPersistStreamLoad stream;
    stream.Open(filename);

    int magic;
    stream.SerializeInt(&magic, "magic");
    if (magic != kGameArchiveMagic)
    {
        return stl::string(kEmptyTextLiteral);
    }

    stream.SerializeInt(&g_persistenceVersion, "version");
    int gameType;
    stream.SerializeInt(&gameType, "gametype");
    if (gameType != kAdventureArchive && gameType != kSessionArchive)
    {
        return stl::string(kEmptyTextLiteral);
    }

    TVXGameSettings* settings;
    if (gameType == kAdventureArchive)
    {
        settings = new TVXGameAdvSettings;
    }
    else
    {
        settings = new SessionGameConfiguration(false);
    }
    settings->Persist(&stream);
    text = settings->text;
    delete settings;
    return stl::string(text);
}
