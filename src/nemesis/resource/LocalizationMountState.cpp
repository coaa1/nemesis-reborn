#include "resource/LocalizationMountState.h"

#include "base/Logger.h"
#include "editor/BuildingImportDialog.h"
#include "game/ScriptAI.h"
#include "game/ScriptUtilities.h"
#include "resource/FileService.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/TranslatedFileSystem.h"
#include "resource/TranslationTable.h"
#include "ui/BasicGame.h"
#include "ui/MultiplayerLobby.h"

#include "stl/string.h"

namespace
{
enum
{
    kNoSelectedLanguage = -1,
    kLoadingArchiveMode = 1,
    kLanguageFound = 1
};

Logger* GetLocalizationLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}
}

void InitializeLocalizationMountSingleton()
{
    new (&g_localizationMountState) LocalizationMountState;
    atexit(DestroyLocalizationMountSingleton);
}

void DestroyLocalizationMountSingleton()
{
    g_localizationMountState.languageFolder.~string();
    g_localizationMountState.languages.~vector();
    g_localizationMountState.CVXPersistent::~CVXPersistent();
}

LocalizationMountState::LocalizationMountState()
    : selectedLanguageIndex(kNoSelectedLanguage), localTranslationsEnabled(false)
{
}

bool LocalizationMountState::SetLanguagePathAndReloadTranslations(const char* languagePath)
{
    languageFolder = languagePath;
    if (g_gameLocalization)
    {
        g_gameLocalization->ClearTranslations();
    }
    else
    {
        g_gameLocalization = new TranslationTable("logs/game.loc.xml");
    }
    g_gameLocalization->LoadResultTranslations("CurrentLang/game.loc.xml");
    return true;
}

bool LocalizationMountState::MountLocalGameAndMapFolders(const char* mapName)
{
    stl::string folder;
    folder = "CurrentGame/";
    folder += "local/";
    folder += languageFolder;
    folder += "/";
    bool notesExist;
    {
        stl::string notesFilename = folder + "notes.xml";
        notesExist = g_fileExists(notesFilename.c_str()) != 0;
    }
    localTranslationsEnabled = notesExist;
    if (!localTranslationsEnabled)
    {
        return false;
    }

    delete UnregisterFileService("LocalGameData/");
    const char* error = "Unable to mount local game folder";
    if (RegisterFileServiceAlias("LocalGameData/", &folder[0]) == 0)
    {
        folder += "maps/";
        folder += mapName;
        folder += "/";
        delete UnregisterFileService("LocalMapData/");
        if (RegisterFileServiceAlias("LocalMapData/", &folder[0]) == 0)
        {
            if (g_localAdventureLocalization)
            {
                g_localAdventureLocalization->ClearTranslations();
            }
            else
            {
                g_localAdventureLocalization = new TranslationTable("");
            }
            g_localAdventureLocalization->LoadResultTranslations("LocalGameData/adventure.loc.xml");
            return true;
        }
        error = "Unable to mount local map folder";
    }

    if (GetLocalizationLogger()->reportInvalidThread)
    {
        LogFormatted(GetLocalizationLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetLocalizationLogger(), error);
    }
    return false;
}

void UnmountLocalGameData()
{
    UnregisterFileService("LocalGameData/");
    UnregisterFileService("LocalMapData/");
    if (g_localAdventureLocalization)
    {
        delete g_localAdventureLocalization;
        g_localAdventureLocalization = 0;
    }
}

TranslationTable* LocalizationMountState::CreateTranslationsWhenEnabled(const char* filename)
{
    if (!localTranslationsEnabled)
    {
        return 0;
    }

    TranslationTable* translations = new TranslationTable;
    if (translations->LoadResultTranslations(filename) == 0)
    {
        return translations;
    }
    delete translations;
    return 0;
}

void LocalizationMountState::Persist(CVXPersistStream* stream)
{
    unsigned int found = localTranslationsEnabled;
    if (stream->loading == kLoadingArchiveMode)
    {
        int discardedIndex;
        unsigned int discardedFound;
        stream->SerializeLong(&discardedIndex, "Language_index");
        stream->SerializeUnsignedInt(&discardedFound, "Language_found");
    }
    else
    {
        stream->SerializeUnsignedInt(&selectedLanguageIndex, "Language_index");
        stream->SerializeUnsignedInt(&found, "Language_found");
    }

    if (static_cast<int>(selectedLanguageIndex) >= static_cast<int>(languages.size()))
    {
        selectedLanguageIndex = 0;
    }
    localTranslationsEnabled = found == kLanguageFound;
}
