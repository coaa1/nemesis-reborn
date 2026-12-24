#include "resource/TranslationTable.h"

#include "base/Logger.h"
#include "base/Strings.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "platform/LocalDateTime.h"
#include "resource/File.h"
#include "resource/XmlParser.h"
#include "world/MapFileCodec.h"

#include "stl/algorithm.h"
#include "stl/hash_map.h"
#include "stl/map.h"
#include "stl/memory.h"
#include "stl/string.h"

namespace
{
const unsigned int InitialTranslationBuckets = 100;
const unsigned int TranslationXmlBufferCapacity = 2048;
typedef stl::hash_map<stl::string, stl::string> TranslationDictionary;

Logger* GetTranslationLogger()
{
    if (!g_logger)
    {
        g_logger = new Logger;
    }
    return g_logger;
}

void ReportDuplicateTranslationKey()
{
    if (GetTranslationLogger()->reportInvalidThread)
    {
        LogFormatted(GetTranslationLogger(), "\r\n ");
        LogFormattedWithContinuationPrefix(GetTranslationLogger(), "KeyTextIsAlreadyInTheTable");
    }
}

const unsigned int kXmlBufferCapacity = 0x800;
const unsigned int kTranslationsLoadedStatus = 3;

enum
{
    TranslationLogOpenMode = 15,
    TranslationLogBufferCapacity = 2048,
    TranslationsLoadedStatus = 3,
    DateYearBase = 1900
};

struct TranslationLogFile
{
    CFile* file;

    explicit TranslationLogFile(CFile* openedFile) : file(openedFile)
    {
    }

    TranslationLogFile(const TranslationLogFile&) = delete;
    TranslationLogFile& operator=(const TranslationLogFile&) = delete;

    ~TranslationLogFile()
    {
        delete file;
    }
};

void FormatTranslationLogAttribute(char* buffer, const char* name, const stl::string& value)
{
    sprintf(buffer, "%s", value.c_str());
    sprintf(buffer, "%s=\"%s\"", name, EscapeXmlText(buffer).c_str());
}

const char* WriteTranslationLogLineBreak(CFile& file, char* buffer)
{
    sprintf(buffer, "\r\n");
    return file.Write(buffer, strlen(buffer), nullptr);
}

const char* WriteTranslationLogIndent(CFile& file, char* buffer, unsigned int tabCount)
{
    stl::fill_n(buffer, tabCount, '\t');
    return file.Write(buffer, tabCount, nullptr);
}

const char* WriteTranslationLogEntry(CFile& file, const stl::string& text, const stl::string& date)
{
    char buffer[TranslationLogBufferCapacity];
    stl::string entryName(g_translationEntryTag);
    const char* error = WriteTranslationLogIndent(file, buffer, 2);
    if (error)
    {
        return error;
    }
    int length = sprintf(buffer, "<%s", g_translationEntryTag);
    error = file.Write(buffer, length, nullptr);
    if (error)
    {
        return error;
    }
    error = WriteTranslationLogLineBreak(file, buffer);
    if (error)
    {
        return error;
    }
    error = WriteTranslationLogIndent(file, buffer, 3);
    if (error)
    {
        return error;
    }
    FormatTranslationLogAttribute(buffer, "date", date);
    error = file.Write(buffer, strlen(buffer), nullptr);
    if (error)
    {
        return error;
    }
    error = WriteTranslationLogLineBreak(file, buffer);
    if (error)
    {
        return error;
    }
    error = WriteTranslationLogIndent(file, buffer, 3);
    if (error)
    {
        return error;
    }
    FormatTranslationLogAttribute(buffer, "text", text);
    error = file.Write(buffer, strlen(buffer), nullptr);
    if (error)
    {
        return error;
    }
    length = sprintf(buffer, "/>\r\n", g_translationEntryTag);
    return file.Write(buffer, length, nullptr);
}

typedef stl::hash_map<stl::string, stl::string> TranslationMap;

bool IsNumber(const stl::string& text)
{
    for (unsigned int i = 0; i < text.size(); ++i)
    {
        if (!isdigit(text[i]))
        {
            return false;
        }
    }
    return true;
}

TranslationMap::iterator FindNormalized(TranslationMap& normalizedTranslations, const stl::string& text)
{
    return normalizedTranslations.find(TranslationTable::CanonicalizeTranslationKey(text));
}

enum
{
    TranslationDateLogXmlBufferCapacity = 4096,
    TranslationFormatInvalidParameter = 2,
    TranslationDateYearBase = 1900
};
}

TranslationTable::TranslationTable()
    : loadFailed(false), translations(InitialTranslationBuckets), normalizedTranslations(InitialTranslationBuckets)
{
    missingTranslationListener = nullptr;
}

// Compiler gap: not proven equal to the original (different: 0 of 15 trials agree. First difference: memory at this+0x10 or 0x10040010: original leaves 0x10000000, rebuilt leaves 0x10100000). The game runs the original machine code for this function.
TranslationTable::TranslationTable(const char* filename)
    : loadFailed(0),
      translations(InitialTranslationBuckets, TranslationDictionary::hasher{}, TranslationDictionary::key_equal{},
          TranslationDictionary::allocator_type{}),
      normalizedTranslations(InitialTranslationBuckets, TranslationDictionary::hasher{},
          TranslationDictionary::key_equal{}, TranslationDictionary::allocator_type{})
{
    missingTranslationListener = new TranslationDateLog(filename);
}

TranslationTable::~TranslationTable()
{
    delete missingTranslationListener;
    missingTranslationListener = nullptr;
}

int TranslationTable::LoadForLanguage(const char* filename, const char* language)
{
    languageAttribute = language;
    XmlParseContext context(this, g_memoryPointerPool, 0);
    void* parseResult = context.ParseFile(filename, kXmlBufferCapacity);
    loadFailed = parseResult == nullptr;
    if (loadFailed)
    {
        return 0;
    }

    translations.clear();
    translationStatus = kTranslationsLoadedStatus;
    return reinterpret_cast<int>(parseResult);
}

int TranslationTable::LoadResultTranslations(const char* filename)
{
    languageAttribute = g_translationResultAttribute;
    XmlParseContext context(this, g_memoryPointerPool, 0);
    void* parseResult = context.ParseFile(filename, TranslationXmlBufferCapacity);
    loadFailed = parseResult == nullptr;
    if (loadFailed)
    {
        return 0;
    }
    translations.clear();
    translationStatus = TranslationsLoadedStatus;
    return reinterpret_cast<int>(parseResult);
}

void TranslationTable::ClearTranslations()
{
    translations.clear();
    loadFailed = false;
}

char* TranslationTable::TranslateInPlace(char* buffer, unsigned int bufferSize, const char* suffix)
{
    translationStatus = 0;
    if (!*buffer)
    {
        return buffer;
    }

    stl::string input(buffer);
    stl::string suffixText(suffix);
    const stl::string translated = TranslateNoteText(input, suffixText);
    if (translated.size() <= bufferSize - 1)
    {
        strcpy(buffer, translated.c_str());
    }
    return buffer;
}

stl::string TranslationTable::TranslateNoteText(stl::string input, stl::string suffix)
{
    translationStatus = 0;
    if (IsNumber(input))
    {
        return input;
    }

    stl::string untranslated = input;
    if (!suffix.empty())
    {
        input += kTranslationSuffixSeparator + suffix;
    }
    if (!loadFailed)
    {
        return untranslated;
    }

    TranslationMap::iterator entry = translations.find(input);
    bool found = entry != translations.end();
    if (!found)
    {
        entry = FindNormalized(normalizedTranslations, input);
        found = entry != normalizedTranslations.end();
    }
    if (!found)
    {
        entry = translations.find(untranslated);
        found = entry != translations.end();
    }
    if (!found)
    {
        entry = FindNormalized(normalizedTranslations, untranslated);
        found = entry != normalizedTranslations.end();
    }

    if (found && entry->second != kEmptyTextLiteral)
    {
        return entry->second;
    }
    if (missingTranslationListener)
    {
        missingTranslationListener->RecordTranslation(input);
    }
    return untranslated;
}

char* TranslateFormat(TranslationTable* table, char* output, const char* key, ...)
{
    table->translationStatus = 0;
    stl::string format = table->TranslateNoteText(stl::string(key), stl::string(kEmptyTextLiteral));
    if (table->translationStatus)
    {
        CopyString(output, format.c_str());
        return output;
    }

    va_list arguments;
    va_start(arguments, key);
    unsigned int position = 0;
    unsigned int written = 0;
    while (format[position])
    {
        char character = format[position++];
        if (character != '%')
        {
            output[written++] = character;
            continue;
        }

        character = format[position++];
        if (character == '%')
        {
            output[written++] = '%';
            continue;
        }

        bool decimal;
        switch (character)
        {
        case 'D':
        case 'd':
            decimal = true;
            break;
        case 'S':
        case 's':
            decimal = false;
            break;
        default:
            table->translationStatus = TranslationFormatInvalidParameter;
            sprintf(output, "Bad parameter at pos %d", position);
            va_end(arguments);
            return output;
        }

        unsigned int index = 0;
        bool hasDigits = false;
        while (format[position] >= '0' && format[position] <= '9')
        {
            index = index * 10 + format[position++] - '0';
            hasDigits = true;
        }

        if (!hasDigits || !index)
        {
            table->translationStatus = TranslationFormatInvalidParameter;
            sprintf(output, "Bad parameter at pos %d", position);
            va_end(arguments);
            return output;
        }

        va_list selected = arguments;
        for (unsigned int skipped = 1; skipped < index; ++skipped)
        {
            va_arg(selected, unsigned int);
        }

        if (decimal)
        {
            written += sprintf(output + written, "%d", va_arg(selected, int));
        }
        else
        {
            const char* argument = va_arg(selected, const char*);
            written += sprintf(output + written, "%s",
                table->TranslateNoteText(stl::string(argument), stl::string(kEmptyTextLiteral)).c_str());
        }
        va_end(selected);
    }
    va_end(arguments);

    output[written] = '\0';
    if (table->translations.find(stl::string(output)) != table->translations.end())
    {
        table->TranslateInPlace(output, static_cast<unsigned int>(-1), kEmptyTextLiteral);
    }
    return output;
}

// Compiler gap: not proven equal to the original (different: 202 of 227 trials agree. First difference: memory at 0x10004708: original leaves 0x10004710, rebuilt leaves 0x10004718). The game runs the original machine code for this function.
const char* TranslationTable::ParseTag(unsigned int unused, void* node)
{
    const XmlElement* element = static_cast<const XmlElement*>(node);
    if (stricmp(element->name, "translationtableentry") != 0)
    {
        return nullptr;
    }

    stl::string key("");
    stl::string alias("");
    stl::string translation("");
    for (unsigned int index = 0; index < element->attributeCount;)
    {
        bool advance = true;
        if (stricmp(element->attributes[index].name, "text") == 0)
        {
            key.assign(UnescapeXmlText(element->attributes[index].value).c_str());
            if (++index >= element->attributeCount)
            {
                break;
            }
            advance = false;
        }
        if (stricmp(element->attributes[index].name, languageAttribute) == 0)
        {
            translation.assign(UnescapeXmlText(element->attributes[index].value).c_str());
            if (++index >= element->attributeCount)
            {
                break;
            }
            advance = false;
        }
        if (stricmp(element->attributes[index].name, "justtext") == 0)
        {
            alias.assign(UnescapeXmlText(element->attributes[index].value).c_str());
            if (++index >= element->attributeCount)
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

    if (translations.find(key) != translations.end())
    {
        ReportDuplicateTranslationKey();
    }
    translations[key] = translation;
    normalizedTranslations[CanonicalizeTranslationKey(key)] = translation;
    if (!alias.empty())
    {
        translations[alias] = translation;
        normalizedTranslations[CanonicalizeTranslationKey(alias)] = translation;
    }
    return nullptr;
}

stl::string __stdcall TranslationTable::CanonicalizeTranslationKey(stl::string input)
{
    stl::string normalized;
    normalized.reserve(input.size());
    unsigned int index = 0;
    if (!input.empty())
    {
        do
        {
            normalized.push_back(static_cast<char>(tolower(static_cast<signed char>(input[index]))));
            ++index;
        } while (index < input.size());
    }
    return stl::string(normalized.begin(), normalized.end());
}

// Compiler gap: not proven equal to the original (different: 198 of 269 trials agree. First difference: memory at 0x120: original leaves 0x00000013, rebuilt leaves 0x00000000). The game runs the original machine code for this function.
TranslationDateLog::TranslationDateLog(const char* filename)
    : datesByText(stl::less<stl::string>())
{
    strcpy(this->filename, filename);
    XmlParseContext context(this, g_memoryPointerPool, 0);
    context.ParseFile(this->filename, TranslationDateLogXmlBufferCapacity);
}

// Compiler gap: not proven equal to the original (different: 205 of 207 trials agree. First difference: original: return ; rebuilt: still running (a loop the original does not have, such as clearing a buffer it). The game runs the original machine code for this function.
const char* TranslationDateLog::ParseTag(unsigned int unused, void* node)
{
    const XmlElement& entry = *static_cast<const XmlElement*>(node);
    stl::string text("");
    stl::string date("");
    if (_stricmp(entry.name, "translationtableentry"))
    {
        return nullptr;
    }

    for (unsigned int index = 0; index < entry.attributeCount; )
    {
        bool advanced = false;
        if (!_stricmp(entry.attributes[index].name, "text"))
        {
            text.assign(UnescapeXmlText(entry.attributes[index].value).c_str());
            advanced = true;
            if (++index >= entry.attributeCount)
            {
                break;
            }
        }

        if (!_stricmp(entry.attributes[index].name, "date"))
        {
            date.assign(UnescapeXmlText(entry.attributes[index].value).c_str());
            advanced = true;
            if (++index >= entry.attributeCount)
            {
                break;
            }
        }

        if (!advanced)
        {
            ++index;
        }
    }

    stl::map<stl::string, stl::string>::iterator position = datesByText.lower_bound(text);
    if (position == datesByText.end() || text < position->first)
    {
        stl::string empty("");
        const stl::map<stl::string, stl::string>::value_type entry(text, empty);
        position = datesByText.insert(position, entry);
    }
    const stl::string& parsedDate = date;
    if (&parsedDate != &position->second)
    {
        position->second.assign(parsedDate);
    }
    return nullptr;
}

const char* TranslationDateLog::Save()
{
    const char* error = nullptr;
    TranslationLogFile output(g_openFile(filename, TranslationLogOpenMode, &error));
    if (error)
    {
        return error;
    }

    stl::string tableName(g_translationTableTag);
    char buffer[TranslationLogBufferCapacity];
    error = WriteTranslationLogIndent(*output.file, buffer, 1);
    if (error)
    {
        return error;
    }
    int length = sprintf(buffer, "<%s>\r\n", g_translationTableTag);
    error = output.file->Write(buffer, length, nullptr);
    if (error)
    {
        return error;
    }

    for (const auto& entry : datesByText)
    {
        error = WriteTranslationLogEntry(*output.file, entry.first, entry.second);
        if (error)
        {
            return error;
        }
    }

    error = WriteTranslationLogIndent(*output.file, buffer, 1);
    if (error)
    {
        return error;
    }
    length = sprintf(buffer, "</%s>\r\n", g_translationTableTag);
    return output.file->Write(buffer, length, nullptr);
}

TranslationDateLog::~TranslationDateLog()
{
    Save();
}

// Compiler gap: not proven equal to the original (different: 70 of 102 trials agree. First difference: call #1 to 0070ab57: stack argument 5 is 0x176e in the original, 0x76c in the rebuilt). The game runs the original machine code for this function.
void TranslationDateLog::RecordTranslation(stl::string text)
{
    unsigned short year;
    unsigned short month;
    unsigned short day;
    GetCurrentDate(&year, &month, &day);
    char date[2048];
    sprintf(date, "%02d/%02d/%d", static_cast<int>(static_cast<short>(day)),
        static_cast<int>(static_cast<short>(month)), static_cast<int>(static_cast<short>(year)) + TranslationDateYearBase);
    stl::map<stl::string, stl::string>::iterator position = datesByText.lower_bound(text);
    if (position == datesByText.end() || text < position->first)
    {
        stl::string empty("");
        position = datesByText.insert(position,
            stl::map<stl::string, stl::string>::value_type(text, empty));
    }
    position->second = date;
}
