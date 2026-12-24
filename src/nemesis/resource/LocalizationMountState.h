#pragma once
#include "stl/string.h"
#include "stl/vector.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "resource/TranslationTable.h"

class CVXPersistStream;
class TranslationTable;

#pragma pack(push, 2)
class LocalizationMountState : public CVXPersistent
{
public:
    virtual ~LocalizationMountState() {}
    virtual void Persist(CVXPersistStream* stream);
    LocalizationMountState();
    bool SetLanguagePathAndReloadTranslations(const char* languagePath);
    bool MountLocalGameAndMapFolders(const char* mapName);
    TranslationTable* CreateTranslationsWhenEnabled(const char* filename);
    stl::string* GetSelectedLanguage()
    {
        return &languageFolder;
    }

    stl::vector<stl::string> languages;
    unsigned int selectedLanguageIndex;
    bool localTranslationsEnabled;
    stl::string languageFolder;
};
#pragma pack(pop)

void InitializeLocalizationMountSingleton();
void DestroyLocalizationMountSingleton();
void UnmountLocalGameData();

extern const int* g_localizationMountVirtualBaseTable;
extern stl::string* g_localizationLanguageStringsBegin;
extern stl::string* g_localizationLanguageStringsEnd;
extern stl::string* g_localizationLanguageStringsCapacityEnd;
extern char* g_localizationPathStorageBegin;
extern char* g_localizationPathStorageCapacityEnd;
