#pragma once
#include "stl/hash_map.h"
#include "stl/map.h"
#include "stl/string.h"
#include "platform/CRuntime.h"
#include "resource/XmlParser.h"

class TranslationDateLog;
class TranslationTable;

#pragma pack(push, 2)
// Polymorphic XML text-date log with filename and ordered map; minimum observed size.
class TranslationDateLog : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    TranslationDateLog(const char* filename);
    const char* Save();
    ~TranslationDateLog();
    void RecordTranslation(stl::string text);

    char filename[256];
    stl::map<stl::string, stl::string> datesByText;
};

// Provisional polymorphic XML translation table owning exact and normalized dictionaries and an optional missing-translation listener.
class TranslationTable : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    TranslationTable();
    TranslationTable(const char* filename);
    ~TranslationTable();
    int LoadForLanguage(const char* filename, const char* language);
    int LoadResultTranslations(const char* filename);
    void ClearTranslations();
    char* TranslateInPlace(char* buffer, unsigned int bufferSize, const char* suffix);
    stl::string TranslateNoteText(stl::string input, stl::string suffix);
    static stl::string __stdcall CanonicalizeTranslationKey(stl::string input);

    TranslationDateLog* missingTranslationListener;
    int loadFailed;
    unsigned int translationStatus;
    stl::hash_map<stl::string, stl::string> translations;
    stl::hash_map<stl::string, stl::string> normalizedTranslations;
    const char* languageAttribute;
};

// Text found by a lookup in the game string mapping.
struct GameStringMappingResult
{

    stl::string text;
};
#pragma pack(pop)

char* TranslateFormat(TranslationTable* table, char* output, const char* key, ...);

extern const char g_translationResultAttribute[7];
extern const char kTranslationSuffixSeparator[2];
extern const char g_translationEntryTag[22];
extern const char g_translationTableTag[17];
