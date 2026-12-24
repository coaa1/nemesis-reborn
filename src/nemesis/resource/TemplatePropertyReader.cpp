#include "resource/TemplatePropertyReader.h"

#include "base/StringUtilities.h"
#include "base/Strings.h"
#include "base/TextParsing.h"
#include "game/NamedQuery.h"
#include "resource/CompressedFile.h"
#include "resource/HPFileSystem.h"
#include "resource/IndexedHandlePool.h"
#include "resource/IniConfiguration.h"
#include "ui/ControlDefinitionLoader.h"
#include "ui/Dialog.h"
#include "ui/GameControlLoader.h"
#include "ui/Window.h"

namespace
{
enum
{
    PropertyTextCapacity = 512,
    DefinitionResourceType = 7,
    ColorComponentLimit = 256
};

class ScopedPropertyReader : public TemplatePropertyReader
{
public:
    explicit ScopedPropertyReader(IniFile* database)
        : TemplatePropertyReader(database)
    {
    }

    ~ScopedPropertyReader()
    {
        g_resourceManager->ReleaseResource(DefinitionResourceType, &parameterResource);
        g_resourceManager->ReleaseResource(DefinitionResourceType, &templateResource);
    }
};

char* ReadDelimitedPropertyToken(char* text, char* token)
{
    while (*text == ' ' || *text == '\t')
        ++text;
    while (*text && *text != ',' && *text != ';')
        *token++ = *text++;
    if (*text == ',' || *text == ';')
        ++text;
    while (*text == ' ' || *text == '\t')
        ++text;
    *token = '\0';
    return text;
}

const ControlDefinitionHandler* FindPropertyHandler(
    const ControlDefinitionHandler* handlers, const char* typeName)
{
    for (; handlers->name; ++handlers)
    {
        if (CompareStringsIgnoreAsciiCase(
                reinterpret_cast<const unsigned char*>(handlers->name),
                reinterpret_cast<const unsigned char*>(typeName)) == 0)
            return handlers;
    }
    return nullptr;
}

enum
{
    IniResourceType = 7,
    NumberTextCapacity = 12
};

const unsigned int UnspecifiedResourceSize = static_cast<unsigned int>(-1);

IniRecord* RecordFromWord(unsigned int recordWord)
{
    return reinterpret_cast<IniRecord*>(recordWord);
}

char* SkipBlanks(char* text)
{
    while (*text == ' ' || *text == '\t')
        ++text;
    return text;
}

// Splits "database, section" in two; the returned section is empty when the reference names no database.
char* SplitTemplateReference(char* reference, char* databaseName)
{
    char* cursor = SkipBlanks(reference);
    while (*cursor && *cursor != ',' && *cursor != ';')
        *databaseName++ = *cursor++;
    *databaseName = '\0';
    if (*cursor)
        ++cursor;
    return SkipBlanks(cursor);
}

const char* ResolveTemplate(IniFile* database, char* reference, IniFile*& templateDatabase,
    const char*& templateSection)
{
    char databaseName[PropertyTextCapacity];
    const char* sectionName = SplitTemplateReference(reference, databaseName);
    if (*sectionName)
    {
        const char* error = g_resourceManager->AcquireResource(
            IniResourceType, databaseName, &templateDatabase, UnspecifiedResourceSize);
        if (error)
            return error;
        database = templateDatabase;
    }
    else
    {
        sectionName = reference;
    }

    IniSectionKey* found = database->GetConfiguration()->FindSection(sectionName);
    if (!found)
        return g_iniKeyNotFoundError;
    templateSection = GetOptionalRecordTrailingMember(found);
    return nullptr;
}

// Replaces the text from opening through closing, both markers included.
const char* ReplaceMarkedText(char* opening, char* closing, const char* replacement, int& remainingCapacity)
{
    const int oldLength = closing - opening + 1;
    const int newLength = strlen(replacement);
    remainingCapacity += newLength - oldLength;
    if (remainingCapacity < 0)
        return g_pathTooLongError;
    if (newLength != oldLength)
        memmove(opening + newLength, closing + 1, strlen(closing + 1) + 1);
    memcpy(opening, replacement, newLength);
    return nullptr;
}

const ControlDefinitionHandler* FindHandler(const ControlDefinitionHandler* handlers, const char* typeName)
{
    for (const ControlDefinitionHandler* handler = handlers; handler->name; ++handler)
    {
        if (CompareStringsIgnoreAsciiCase(reinterpret_cast<const unsigned char*>(handler->name),
                reinterpret_cast<const unsigned char*>(typeName)) == 0)
            return handler;
    }
    return nullptr;
}

const char* CreateControl(CWindow** control, CWindow* parent, TemplatePropertyReader* reader,
    const ControlDefinitionHandler* handlers)
{
    if (!reader->database || !reader->section || !handlers)
        return g_invalidCompressionArgumentError;

    char typeName[PropertyTextCapacity];
    if (reader->ReadString("Type", typeName, PropertyTextCapacity))
        return g_iniKeyNotFoundError;

    const ControlDefinitionHandler* handler = FindHandler(handlers, typeName);
    if (!handler)
        return g_iniKeyNotFoundError;
    reader->handler = handler;
    return handler->create(control, parent, reader);
}

enum class ExpressionProperty
{
    Left, Top, Right, Bottom, Width, Height, Id
};

struct PropertyRectangle
{
    short left;
    short top;
    short right;
    short bottom;
};

void SkipExpressionSpaces(const char*& text)
{
    while (*text == ' ' || *text == '\t')
    {
        ++text;
    }
}

void ReadFirstRectangleToken(const char*& text, char* token)
{
    SkipExpressionSpaces(text);
    while (*text != ',' && *text != ';' && *text != '\0')
    {
        *token++ = *text++;
    }
    if (*text == ',' || *text == ';')
    {
        ++text;
    }
    SkipExpressionSpaces(text);
    *token = '\0';
}

bool ParsePropertyRectangle(const char* text, PropertyRectangle& rectangle, bool usesSize)
{
    const char* coordinates = text;
    char token[512];
    ReadFirstRectangleToken(coordinates, token);
    bool valid = sscanf(token, "0x%hx", &rectangle.left) > 0 ||
                 sscanf(token, "%hd", &rectangle.left) > 0;
    char* nextCoordinate = const_cast<char*>(coordinates);
    ParseDelimitedToken(nextCoordinate, token, &nextCoordinate);
    coordinates = nextCoordinate;
    valid = valid && (sscanf(token, "0x%hx", &rectangle.top) > 0 ||
                      sscanf(token, "%hd", &rectangle.top) > 0);
    nextCoordinate = const_cast<char*>(coordinates);
    ParseDelimitedToken(nextCoordinate, token, &nextCoordinate);
    coordinates = nextCoordinate;
    if (!valid || !ParseShort(token, &rectangle.right) || !ParseShort(coordinates, &rectangle.bottom))
    {
        return false;
    }
    if (usesSize)
    {
        rectangle.right = static_cast<short>(rectangle.right + rectangle.left - 1);
        rectangle.bottom = static_cast<short>(rectangle.bottom + rectangle.top - 1);
    }
    return true;
}

bool ReadPropertyRectangle(IniFile* database, const char* section, PropertyRectangle& rectangle)
{
    const char* keys[] = { ";Rect", ";RectWH", "Rect", "RectWH" };
    for (int index = 0; index < 4; ++index)
    {
        const char* coordinates = database->GetConfiguration()->GetString(section, keys[index]);
        if (coordinates && ParsePropertyRectangle(coordinates, rectangle, index % 2 != 0))
        {
            return true;
        }
    }
    return false;
}

bool ReadExpressionProperty(const char*& text, ExpressionProperty& property)
{
    struct PropertyName
    {
        const char* name;
        unsigned int length;
        ExpressionProperty property;
    };
    const PropertyName names[] =
    {
        { "left", 4, ExpressionProperty::Left },
        { "top", 3, ExpressionProperty::Top },
        { "right", 5, ExpressionProperty::Right },
        { "bottom", 6, ExpressionProperty::Bottom },
        { "width", 5, ExpressionProperty::Width },
        { "height", 6, ExpressionProperty::Height },
        { "id", 2, ExpressionProperty::Id }
    };
    for (const PropertyName& candidate : names)
    {
        if (CompareBytesIgnoreCase(reinterpret_cast<const unsigned char*>(text),
                                   reinterpret_cast<const unsigned char*>(candidate.name), candidate.length) == 0)
        {
            property = candidate.property;
            text += candidate.length;
            return true;
        }
    }
    return false;
}

const int UNLIMITED_CAPACITY = 0x7fffffff;
const int MAX_RECORDED_KEY_LENGTH = 512;

// Expanded values are stored next to their source under the key prefixed with the comment character.
const char EXPANDED_KEY_PREFIX = ';';

void LogExpandedProperty(const char* section, const char* key, const char* value)
{
    if (g_lastLoggedPropertySection != section)
    {
        g_lastLoggedPropertySection = section;
        FormatSharedString("\n[%s]\n", section);
    }
    FormatSharedString("%s = %s\n", key, value);
}
}

TemplatePropertyReader::TemplatePropertyReader(
    IniFile* source, const char* parameterSection, const char* templateSection)
    : TemplatePropertyReader(source)
{
    SelectEntry(parameterSection);
    SelectSection(templateSection);
}

void TemplatePropertyReader::ReleaseResources()
{
    g_resourceManager->ReleaseResource(DefinitionResourceType, &parameterResource);
    g_resourceManager->ReleaseResource(DefinitionResourceType, &templateResource);
}

const char* TemplatePropertyReader::SelectEntry(const char* name)
{
    if (!database)
        return g_variantSelectionError;

    entry = nullptr;
    templateEntry = nullptr;
    g_resourceManager->ReleaseResource(IniResourceType, &templateResource);
    if (!name || !*name)
        return nullptr;

    IniSectionKey* found = database->GetConfiguration()->FindSection(name);
    if (!found)
        return g_iniKeyNotFoundError;
    entry = GetOptionalRecordTrailingMember(found);

    const char* reference = database->GetConfiguration()->GetString(entry, "Template");
    if (!reference || !*reference)
        return nullptr;

    char expandedReference[PropertyTextCapacity];
    strcpy(expandedReference, reference);
    const char* error = ExpandPropertyText(expandedReference, PropertyTextCapacity);
    if (error)
        return error;
    return ResolveTemplate(database, expandedReference, templateResource, templateEntry);
}

const char* TemplatePropertyReader::SelectSection(const char* name)
{
    if (!database || !name)
        return g_variantSelectionError;

    IniSectionKey* found = database->GetConfiguration()->FindSection(name);
    if (!found)
        return g_iniKeyNotFoundError;
    section = GetOptionalRecordTrailingMember(found);
    resourceState = nullptr;
    g_resourceManager->ReleaseResource(IniResourceType, &parameterResource);

    char reference[PropertyTextCapacity];
    if (ReadString("Template", reference, PropertyTextCapacity) || !*reference)
        return nullptr;
    return ResolveTemplate(database, reference, parameterResource, resourceState);
}

const char* TemplatePropertyReader::ExpandPropertyText(char* buffer, int capacity)
{
    g_propertyExpansionEncountered = 0;
    int remainingCapacity = capacity - strlen(buffer);
    char* cursor = buffer;
    while (*cursor)
    {
        if (*cursor != '%')
        {
            ++cursor;
            continue;
        }

        g_propertyExpansionEncountered = 1;
        char* key = cursor + 1;
        if (*key == '%')
        {
            memmove(key, key + 1, strlen(key + 1) + 1);
            cursor = key;
            continue;
        }

        char* closing = strchr(key, '%');
        if (!closing)
            return nullptr;
        *closing = '\0';

        const char* replacement = database->GetConfiguration()->GetString(entry, key);
        if (!replacement && templateEntry)
        {
            IniFile* templateDatabase = templateResource ? templateResource : database;
            replacement = templateDatabase->GetConfiguration()->GetString(templateEntry, key);
        }
        // The cursor stays in place, so references inside the replacement are expanded too.
        const char* error = ReplaceMarkedText(cursor, closing, replacement ? replacement : "", remainingCapacity);
        if (error)
            return error;
    }

    remainingCapacity = capacity - strlen(buffer);
    cursor = buffer;
    while (*cursor)
    {
        char* opening = strchr(cursor, '#');
        if (!opening)
            return nullptr;

        g_propertyExpansionEncountered = 1;
        char* expression = opening + 1;
        if (*expression == '#')
        {
            // Copies from the scan position, so "##" collapses correctly only when the scan starts on it.
            memmove(expression, cursor + 2, strlen(opening + 2) + 1);
            cursor = expression;
            continue;
        }

        char* closing = strchr(expression, '#');
        if (!closing)
            return nullptr;
        *closing = '\0';

        unsigned int value;
        const char* error = EvaluateIntegerExpression(expression, &value);
        if (error)
            return error;

        char number[NumberTextCapacity];
        FormatLong(value, number);
        error = ReplaceMarkedText(opening, closing, number, remainingCapacity);
        if (error)
            return error;
        cursor = opening + strlen(number);
    }
    return nullptr;
}

const char* TemplatePropertyReader::EvaluateIntegerExpression(const char* text, unsigned int* result)
{
    unsigned int value = 0;
    unsigned int previous = 0;
    char operation = '\0';
    for (;;)
    {
        SkipExpressionSpaces(text);
        if (!*text)
        {
            break;
        }
        if (isdigit(*text))
        {
            value = 0;
            if (*text == '0' && (text[1] == 'x' || text[1] == 'X'))
            {
                text += 2;
                while (isxdigit(*text))
                {
                    if (isdigit(*text))
                    {
                        value = value * 16u + *text - '0';
                    }
                    else if (*text >= 'a' && *text <= 'f')
                    {
                        value = value * 16u + *text - 'a' + 10u;
                    }
                    else
                    {
                        value = value * 16u + *text - 'A' + 10u;
                    }
                    ++text;
                }
            }
            else
            {
                while (isdigit(*text))
                {
                    value = value * 10u + *text++ - '0';
                }
            }
        }
        else
        {
            ExpressionProperty property;
            if (!ReadExpressionProperty(text, property))
            {
                return g_iniInvalidIntegerError;
            }
            SkipExpressionSpaces(text);
            if (*text != '(')
            {
                return g_iniInvalidIntegerError;
            }
            ++text;
            SkipExpressionSpaces(text);
            char referencedSection[512];
            char* sectionEnd = referencedSection;
            while (*text && *text != ')')
            {
                *sectionEnd++ = *text++;
            }
            if (!*text || sectionEnd == referencedSection)
            {
                return g_iniInvalidIntegerError;
            }
            ++text;
            *sectionEnd = '\0';
            if (property == ExpressionProperty::Id)
            {
                int identifier = static_cast<int>(value);
                if (database->GetConfiguration()->ReadInteger(referencedSection, ";id", &identifier) &&
                    database->GetConfiguration()->ReadInteger(referencedSection, "id", &identifier))
                {
                    if (g_logExpandedProperties)
                    {
                        FormatSharedString("Id not fount in section [%s]\n", referencedSection);
                    }
                    return g_iniInvalidIntegerError;
                }
                value = static_cast<unsigned int>(identifier);
            }
            else
            {
                PropertyRectangle rectangle;
                if (!ReadPropertyRectangle(database, referencedSection, rectangle))
                {
                    if (g_logExpandedProperties)
                    {
                        FormatSharedString("Constant rect not found in section [%s]\n", referencedSection);
                    }
                    return g_iniInvalidIntegerError;
                }
                switch (property)
                {
                case ExpressionProperty::Left: value = rectangle.left; break;
                case ExpressionProperty::Top: value = rectangle.top; break;
                case ExpressionProperty::Right: value = rectangle.right; break;
                case ExpressionProperty::Bottom: value = rectangle.bottom; break;
                case ExpressionProperty::Width:
                    value = static_cast<short>(rectangle.right - rectangle.left + 1);
                    break;
                case ExpressionProperty::Height:
                    value = static_cast<short>(rectangle.bottom - rectangle.top + 1);
                    break;
                default: break;
                }
            }
        }
        switch (operation)
        {
        case '+': value = previous + value; break;
        case '-': value = previous - value; break;
        case '*': value = previous * value; break;
        case '/': value = value ? static_cast<int>(previous) / static_cast<int>(value) : 0; break;
        case '%': value = value ? static_cast<int>(previous) % static_cast<int>(value) : 0; break;
        case '|': value = previous | value; break;
        case '&': value = previous & value; break;
        }
        SkipExpressionSpaces(text);
        operation = *text;
        if (!operation || !strchr("+-*/%|&", operation))
        {
            break;
        }
        previous = value;
        ++text;
    }
    if (*text)
    {
        return g_iniInvalidIntegerError;
    }
    *result = value;
    return nullptr;
}

const char* TemplatePropertyReader::ReadString(const char* key, char* output, int capacity)
{
    output[0] = '\0';
    if (!database || !section)
        return g_variantSelectionError;

    const char* value = database->GetConfiguration()->GetString(section, key);
    if (!value && resourceState)
    {
        // The inherited section lives in the same file unless a separate one was given.
        IniFile* inheritedSource = parameterResource ? parameterResource : database;
        value = inheritedSource->GetConfiguration()->GetString(resourceState, key);
    }
    if (!value)
        return g_iniKeyNotFoundError;

    if (!capacity)
        capacity = UNLIMITED_CAPACITY;

    strcpy(output, value);
    if (const char* error = ExpandPropertyText(output, capacity))
        return error;

    if (g_propertyExpansionEncountered)
    {
        char expandedKey[MAX_RECORDED_KEY_LENGTH];
        expandedKey[0] = EXPANDED_KEY_PREFIX;
        CopyString(expandedKey + 1, key);
        database->GetConfiguration()->SetString(section, expandedKey, output);
        if (g_logExpandedProperties)
            LogExpandedProperty(section, key, output);
    }
    return nullptr;
}

int ReadUnsignedLongProperty(TemplatePropertyReader* reader, const char* name, unsigned long* result)
{
    unsigned long value;
    char text[PropertyTextCapacity];
    if (reader->ReadString(name, text, sizeof(text)))
        return 0;
    if (sscanf(text, "0x%lx", &value) <= 0 && sscanf(text, "%lu", &value) == 0)
        return 0;
    *result = value;
    return 1;
}

int ReadLongProperty(TemplatePropertyReader* reader, const char* name, long* result)
{
    long value;
    char text[PropertyTextCapacity];
    if (reader->ReadString(name, text, sizeof(text)))
        return 0;
    if (sscanf(text, "0x%lx", &value) <= 0 && sscanf(text, "%ld", &value) <= 0)
        return 0;
    *result = value;
    return 1;
}

int ReadShortProperty(TemplatePropertyReader* reader, const char* name, short* result)
{
    short value;
    char text[PropertyTextCapacity];
    if (reader->ReadString(name, text, sizeof(text)))
        return 0;
    if (sscanf(text, "0x%hx", &value) <= 0 && sscanf(text, "%hd", &value) <= 0)
        return 0;
    *result = value;
    return 1;
}

int ReadRgbColorProperty(TemplatePropertyReader* reader, const char* name, void* output)
{
    RGBQUAD* color = static_cast<RGBQUAD*>(output);
    char token[PropertyTextCapacity];
    char text[PropertyTextCapacity];
    unsigned short red, green, blue;
    if (reader->ReadString(name, text, sizeof(text)))
        return 0;

    color->rgbReserved = 0;
    char* remaining = ReadDelimitedPropertyToken(text, token);
    bool redValid = (sscanf(token, "0x%hx", &red) > 0 || sscanf(token, "%hu", &red) != 0) &&
        red < ColorComponentLimit;
    if (redValid)
        color->rgbRed = static_cast<unsigned char>(red);
    remaining = ReadDelimitedPropertyToken(remaining, token);
    if (!redValid)
        return 0;
    if (sscanf(token, "0x%hx", &green) <= 0 && sscanf(token, "%hu", &green) == 0)
        return 0;
    if (green >= ColorComponentLimit)
        return 0;
    color->rgbGreen = static_cast<unsigned char>(green);
    if (sscanf(remaining, "0x%hx", &blue) <= 0 && sscanf(remaining, "%hu", &blue) == 0)
        return 0;
    if (blue >= ColorComponentLimit)
        return 0;
    color->rgbBlue = static_cast<unsigned char>(blue);
    return 1;
}

int ReadPropertyId(TemplatePropertyReader* reader, const char* name, unsigned long* result)
{
    char text[PropertyTextCapacity];
    unsigned long value;
    if (reader->ReadString(name, text, sizeof(text)))
        return 0;
    if (sscanf(text, "0x%lx", &value) > 0 || sscanf(text, "%lu", &value) != 0)
    {
        *result = value;
        return 1;
    }

    ScopedPropertyReader nested(reader->database);
    nested.SelectEntry(reader->entry);
    nested.SelectSection(text);

    char idText[PropertyTextCapacity];
    if (nested.ReadString("Id", idText, sizeof(idText)))
        return 0;
    if (sscanf(idText, "0x%lx", &value) <= 0 && sscanf(idText, "%lu", &value) == 0)
        return 0;
    *result = value;
    return 1;
}

const char* DispatchPropertyTypeHandler(
    CWindow** control, CUIDialog* parent, TemplatePropertyReader* reader,
    const ControlDefinitionHandler* handlers)
{
    if (!reader->database || !reader->section || !handlers)
        return g_invalidCompressionArgumentError;
    char typeName[PropertyTextCapacity];
    if (reader->ReadString("Type", typeName, sizeof(typeName)))
        return g_iniKeyNotFoundError;
    const ControlDefinitionHandler* handler = FindPropertyHandler(handlers, typeName);
    if (!handler)
        return g_iniKeyNotFoundError;
    reader->handler = handler;
    return handler->create(control, parent, reader);
}

const char* ProcessPropertyEntries(CWindow* parent, TemplatePropertyReader* reader, const char* sectionName,
    void (*callback)(CWindow*, TemplatePropertyReader*, const char*), const ControlDefinitionHandler* handlers)
{
    const char* lastError = nullptr;
    IniConfiguration* configuration = reader->database->GetConfiguration();
    for (IniRecord* record = RecordFromWord(configuration->FindSectionResultWord(sectionName)); record;
        record = RecordFromWord(ReadOptionalRecordLeadingWord(record)))
    {
        if (!*GetOptionalRecordKeyMember(record) || reader->SelectSection(GetOptionalRecordKeyMember(record)))
            continue;

        CWindow* control = nullptr;
        const char* error = CreateControl(&control, parent, reader, handlers);
        if (callback)
            callback(control, reader, error);
        if (error)
            lastError = error;
    }
    return lastError;
}
