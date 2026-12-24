#include "editor/MapValidation.h"

#include "base/Memory.h"
#include "base/TextLexer.h"
#include "base/TextParsing.h"
#include "editor/ConversationEditor.h"
#include "editor/ItemDefinitionEditor.h"
#include "editor/NoteProperties.h"
#include "editor/SequenceEditor.h"
#include "editor/TemplateUnitValidation.h"
#include "engine/ScriptCompiler.h"
#include "engine/ScriptRegistry.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "game/ScriptClass.h"
#include "game/ScriptEnvironment.h"
#include "game/ScriptExecution.h"
#include "game/ScriptObjectLists.h"
#include "game/ScriptQueries.h"
#include "game/Transportation.h"
#include "platform/CRuntime.h"
#include "resource/XmlParser.h"
#include "ui/BasicGame.h"
#include "ui/PropertyDialog.h"

#include "stl/algorithm.h"
#include "stl/hash_map.h"
#include "stl/list.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
bool IsScriptIdentifierStart(char character)
{
    return (character >= 'A' && character <= 'Z') ||
           (character >= 'a' && character <= 'z') ||
           character == '_';
}

const int kValidationReportSeverity = 1;

void SortAndDeduplicateNames(stl::vector<stl::string>& names)
{
    stl::sort(names.begin(), names.end());
    names.resize(stl::unique(names.begin(), names.end()) - names.begin());
}

enum ValidationMessageKind
{
    ValidationError = 0,
    ValidationRecoveryError = 1,
    ValidationProgress = 2,
    AdventureSequenceMode = 1,
    AdventureConversationMode = 0,
    AdventureNoteMode = 0
};

typedef void (*ValidationReport)(const stl::string*, const char*, int);

void CountError(int* errors)
{
    if (errors)
    {
        ++*errors;
    }
}

void ReportBadName(ValidationReport report, const stl::string& message)
{
    report(&message, kAdventureValidationFailureDiagnostic, ValidationError);
}

void ReportProgress(ValidationReport report, const stl::string& message)
{
    if (report)
    {
        report(&message, nullptr, ValidationProgress);
    }
}

void SetQuotedMessage(stl::string& message, const char* introduction, const stl::string& mapName)
{
    const stl::string closingQuote = kClosingSingleQuoteText;
    const stl::string openingText = introduction;
    const stl::string openQuotation = openingText + mapName;
    const stl::string quotation = openQuotation + closingQuote;
    message = quotation;
}

void ReportDuplicateMapNames(ValidationReport report)
{
    for (auto map = g_game->mapNames.begin(); map != g_game->mapNames.end(); ++map)
    {
        auto other = map;
        for (++other; other != g_game->mapNames.end(); ++other)
        {
            if (map->second == other->second)
            {
                const stl::string openQuotation = "There are two maps named '" + map->second;
                const stl::string message = openQuotation + "'!";
                if (report)
                {
                    ReportBadName(report, message);
                }
            }
        }
    }
}

const unsigned int kAreaXmlBufferCapacity = 0x800;

enum AreaDiagnosticCategory
{
    kTransitionDiagnostic = 0,
    kMapDiagnostic = 1
};

stl::string AreaLocation(const AreaValidationRecord& area, const MapAreaValidationRecord& map)
{
    return stl::string("[Area] area '") + area.name + "' at map '" + map.name;
}

const int kNoObjectNumber = -1;
const int kUnspecifiedGroupType = -1;
const unsigned int kTemplateObjectFlag = 0x08000000;
const unsigned int kGroupDiagnosticBufferSize = 1024;
const int kObjectReferenceDiagnosticKind = 0;
const int kGroupNameDiagnosticKind = 1;

enum MapObjectCategory
{
    TemplateObject,
    UnitObject,
    OtherScriptObject
};

class AttributeReader
{
public:
    explicit AttributeReader(const XmlElement& element) : element(element), index(0), roundStart(0)
    {
    }

    bool AtEnd() const
    {
        return index >= element.attributeCount;
    }

    bool Take(const char* name, const char*& value)
    {
        if (AtEnd() || stricmp(element.attributes[index].name, name) != 0)
        {
            return false;
        }
        value = element.attributes[index].value;
        ++index;
        return true;
    }

    void FinishRound()
    {
        if (index == roundStart)
        {
            ++index;
        }
        roundStart = index;
    }

private:
    const XmlElement& element;
    unsigned int index;
    unsigned int roundStart;
};

const unsigned char* DecimalText(const char* text)
{
    return reinterpret_cast<const unsigned char*>(text);
}

const unsigned int kMapXmlBufferCapacity = 0x800;
}

int IsValidAsciiScriptIdentifier(const char* text)
{
    if (!IsScriptIdentifierStart(*text))
    {
        return 0;
    }

    for (++text; *text != '\0'; ++text)
    {
        const char character = *text;
        if (!IsScriptIdentifierStart(character) && !(character >= '0' && character <= '9'))
        {
            return 0;
        }
    }

    return 1;
}

unsigned int ValidateMap(
    const char* mapName, const char* displayName, int keepMap, int* errors,
    void (*report)(const stl::string*, const char*, int))
{
    const stl::string savedMap(g_game->name);
    stl::string errorMessage;
    int failed = g_game->UnmountCurrentMap();
    if (!failed)
    {
        failed = g_game->SelectMap(const_cast<char*>(mapName));
    }
    if (failed)
    {
        errorMessage = stl::string(kMapChangeFailurePrefix) + stl::string(mapName)
            + stl::string(kClosingSingleQuoteText);
        if (errors)
        {
            ++*errors;
        }
        if (report)
        {
            report(&errorMessage, kMapValidationFailureDiagnosticCode, kValidationReportSeverity);
        }
        return 0;
    }

    stl::vector<stl::string> objectNames;
    stl::vector<stl::string> groupNames;
    unsigned int valid = ValidateMapGroups(displayName, errors, report, &objectNames, &groupNames) & 1;
    SortAndDeduplicateNames(objectNames);
    SortAndDeduplicateNames(groupNames);

    for (const stl::string& objectName : objectNames)
    {
        for (stl::string& groupName : groupNames)
        {
            if (objectName != groupName)
            {
                continue;
            }

            const stl::string diagnostic = "Name " + objectName
                + " used for both a group and a named object. You will not be able to access the group "
                + objectName + " from your sequence scripts.";
            if (report)
            {
                report(&diagnostic, kGroupNameValidationDiagnosticCode, kValidationReportSeverity);
            }
            groupName.clear();
        }
    }

    stl::string declarations;
    for (stl::string& objectName : objectNames)
    {
        if (IsValidAsciiScriptIdentifier(objectName.c_str()))
        {
            declarations = declarations + "NamedObj " + objectName + ";";
            continue;
        }

        const stl::string diagnostic = "Object name " + objectName + " is not a valid identifier."
            + " You will not be able to access this named object from your sequence scripts.";
        if (report)
        {
            report(&diagnostic, kInvalidScriptIdentifierDiagnosticCode, kValidationReportSeverity);
        }
        objectName.clear();
    }

    for (stl::string& groupName : groupNames)
    {
        if (groupName.empty())
        {
            continue;
        }
        if (IsValidAsciiScriptIdentifier(groupName.c_str()))
        {
            declarations = declarations + "Query " + groupName + ";";
            continue;
        }

        const stl::string diagnostic = "Group name " + groupName + " is not a valid identifier."
            + " You will not be able to access this group from your sequence scripts.";
        if (report)
        {
            report(&diagnostic, kInvalidScriptIdentifierDiagnosticCode, kValidationReportSeverity);
        }
        groupName.clear();
    }

    for (const stl::string& objectName : objectNames)
    {
        if (!objectName.empty())
        {
            declarations = declarations + objectName + "=GetNamedObj(\"" + objectName + "\");";
        }
    }
    for (const stl::string& groupName : groupNames)
    {
        if (!groupName.empty())
        {
            declarations = declarations + groupName + "=Group(\"" + groupName + "\");";
        }
    }
    declarations += kOpeningBraceToken;

    valid &= ValidateSequences(0, errors, report, declarations);
    valid &= ValidateConversations(1, errors, report);
    valid &= ValidateMapNotes(1, errors, report);
    valid &= ValidateTemplateUnitGroups(errors, report);

    failed = g_game->UnmountCurrentMap();
    if (!failed && !keepMap)
    {
        failed = g_game->SelectMap(const_cast<char*>(savedMap.c_str()));
    }
    if (failed)
    {
        errorMessage = stl::string(kMapRecoveryFailurePrefix) + stl::string(mapName)
            + stl::string(kClosingSingleQuoteText);
        if (errors)
        {
            ++*errors;
        }
        if (report)
        {
            report(&errorMessage, kMapRecoveryFailureDiagnosticCode, kValidationReportSeverity);
        }
    }
    return valid;
}

unsigned int ValidateAdventureDefinitions(int* errors, void (*report)(const stl::string*, const char*, int))
{
    if (g_editorMode != 0)
    {
        ProcessPendingDialogChanges();
        g_customItemDefinitions->SaveXml("CurrentGame/itemsCustom.xml");
    }

    unsigned int valid = ValidateSequences(AdventureSequenceMode, errors, report, stl::string(kEmptyTextLiteral));
    valid &= ValidateConversations(AdventureConversationMode, errors, report);
    valid &= ValidateMapNotes(AdventureNoteMode, errors, report);
    valid &= ValidateItemDefinitions(errors, report);
    valid &= ValidateMapAreas(errors, report);
    valid &= ValidateInnNames(errors, report);
    return valid;
}

unsigned int ValidateAdventureIntegrity(int* errors, void (*report)(const stl::string*, const char*, int))
{
    stl::string message = kAdventureIntegrityHeading;
    ReportProgress(report, message);
    if (errors)
    {
        *errors = 0;
    }
    ClearNoteKeyRegistry();
    ClearGroupNameRegistry();

    stl::string originalMap = g_game->name;
    unsigned int valid = ValidateAdventureDefinitions(errors, report);
    ReportDuplicateMapNames(report);

    for (auto map = g_game->mapNames.begin(); map != g_game->mapNames.end(); ++map)
    {
        SetQuotedMessage(message, "Testing map '", map->second);
        ReportProgress(report, message);
        valid &= ValidateMap(map->first.c_str(), map->second.c_str(), 1, errors, report);
    }

    if (g_game->SelectMap(&originalMap[0]))
    {
        valid = 0;
        SetQuotedMessage(message, kMapRecoveryFailureText, originalMap);
        CountError(errors);
        if (report)
        {
            report(&message, kMapRecoveryFailureDiagnosticCode, ValidationRecoveryError);
        }
    }

    if (report && errors)
    {
        char summary[1024];
        sprintf(summary, "    %d error(s) found", *errors);
        message = summary;
        ReportProgress(report, message);
    }
    ClearNoteKeyRegistry();
    ClearGroupNameRegistry();
    return valid;
}

int ValidateMapAreas(int* errorCount, void (*callback)(const stl::string*, const char*, int))
{
    AreaValidationXmlReader reader;
    stl::list<MapAreaValidationRecord> maps;
    MapAreaValidationRecord map;
    stl::string message;
    bool success = true;

    for (const auto& sourceMap : g_game->mapNames)
    {
        map.path = sourceMap.first;
        map.name = sourceMap.second;
        map.areas.clear();
        maps.push_front(map);

        char filename[1024];
        sprintf(filename, "CurrentGame/Maps/%s/map.obj.xml", sourceMap.first.c_str());
        reader.currentMap = &maps.front();
        reader.areaObjectNumbers.clear();
        reader.collectingScriptObjects = true;
        const char* parseError;
        {
            XmlParseContext context(&reader, g_memoryPointerPool, 0);
            parseError = static_cast<const char*>(context.ParseFile(filename, kAreaXmlBufferCapacity));
        }
        if (!parseError)
        {
            reader.collectingScriptObjects = false;
            XmlParseContext context(&reader, g_memoryPointerPool, 0);
            parseError = static_cast<const char*>(context.ParseFile(filename, kAreaXmlBufferCapacity));
        }
        if (parseError)
        {
            char diagnostic[256];
            sprintf(diagnostic, "[Area] unable to parse areas in map '%s': %s",
                sourceMap.second.c_str(), parseError);
            message = diagnostic;
            if (errorCount)
            {
                ++*errorCount;
            }
            if (callback)
            {
                callback(&message, parseError, kMapDiagnostic);
            }
            return 0;
        }
    }

    auto report = [&](const stl::string& diagnostic, const char* code, int category)
    {
        success = false;
        message = diagnostic;
        if (errorCount)
        {
            ++*errorCount;
        }
        if (callback)
        {
            callback(&message, code, category);
        }
    };

    for (const auto& sourceMap : maps)
    {
        for (const auto& area : sourceMap.areas)
        {
            bool validTargetArea = true;
            bool validTargetMap = true;
            if (IsEmptyOrSpaces(area.name.c_str()))
            {
                report(stl::string("[Area] area at map '") + sourceMap.name + "' has bad name",
                    kInvalidAreaNameDiagnosticCode, kMapDiagnostic);
            }
            if (area.targetMap.empty())
            {
                if (!area.targetArea.empty())
                {
                    report(AreaLocation(area, sourceMap) + "' has no target map but target area is present",
                        kMissingTargetMapDiagnosticCode, kTransitionDiagnostic);
                }
                continue;
            }

            if (IsEmptyOrSpaces(area.targetMap.c_str()))
            {
                validTargetMap = false;
                report(AreaLocation(area, sourceMap) + "' has bad target map name",
                    kInvalidTargetMapDiagnosticCode, kTransitionDiagnostic);
            }
            if (IsEmptyOrSpaces(area.targetArea.c_str()))
            {
                validTargetArea = false;
                report(AreaLocation(area, sourceMap) + "' has bad target area name",
                    kInvalidTargetAreaDiagnosticCode, kTransitionDiagnostic);
            }

            const MapAreaValidationRecord* targetMap = nullptr;
            auto targetMapPosition = maps.begin();
            for (; targetMapPosition != maps.end(); ++targetMapPosition)
            {
                targetMap = &*targetMapPosition;
                if (targetMap->path == area.targetMap)
                {
                    break;
                }
            }

            if (targetMapPosition == maps.end() && validTargetMap)
            {
                report(stl::string("[Area] target map '") + area.targetMap + "' for area '" + area.name
                    + "' at map '" + sourceMap.name + "' not found",
                    kUnknownTargetMapDiagnosticCode, kTransitionDiagnostic);
                continue;
            }

            auto targetAreaPosition = targetMap->areas.begin();
            for (; targetAreaPosition != targetMap->areas.end(); ++targetAreaPosition)
            {
                if (targetAreaPosition->name == area.targetArea)
                {
                    break;
                }
            }
            if (targetAreaPosition == targetMap->areas.end() && validTargetArea)
            {
                report(stl::string("[Area] target area '") + area.targetArea + "' for area '" + area.name
                    + "' at map '" + sourceMap.name + "' not found",
                    kUnknownTargetAreaDiagnosticCode, kTransitionDiagnostic);
            }
        }
    }
    return success;
}

const char* AreaValidationXmlReader::ParseTag(unsigned int unused, void* node)
{
    const XmlElement& element = *static_cast<const XmlElement*>(node);
    const char* value = nullptr;
    if (collectingScriptObjects)
    {
        if (stricmp(element.name, "scriptobj") != 0)
        {
            return nullptr;
        }

        stl::string className;
        AreaValidationRecord area;
        area.objectNumber = kNoObjectNumber;
        for (AttributeReader attributes(element); !attributes.AtEnd(); attributes.FinishRound())
        {
            if (attributes.Take("class", value))
            {
                className.assign(UnescapeXmlText(value).c_str());
            }
            if (attributes.Take("num", value))
            {
                area.objectNumber = ParseDecimalTextInteger(DecimalText(UnescapeXmlText(value).c_str()));
            }
            if (attributes.Take("nextmap", value))
            {
                area.targetMap.assign(UnescapeXmlText(value).c_str());
            }
            if (attributes.Take("targetarea", value))
            {
                area.targetArea.assign(UnescapeXmlText(value).c_str());
            }
        }

        if (className == "AdvArea")
        {
            currentMap->areas.push_back(area);
            areaObjectNumbers.insert(area.objectNumber);
        }
        return nullptr;
    }

    if (stricmp(element.name, "group") == 0)
    {
        for (AttributeReader attributes(element); !attributes.AtEnd(); attributes.FinishRound())
        {
            if (attributes.Take("name", value))
            {
                currentGroupName.assign(UnescapeXmlText(value).c_str());
            }
        }
        currentObjectNumber = kNoObjectNumber;
        return nullptr;
    }

    if (stricmp(element.name, "obj") != 0)
    {
        return nullptr;
    }

    for (AttributeReader attributes(element); !attributes.AtEnd(); attributes.FinishRound())
    {
        if (attributes.Take("num", value))
        {
            currentObjectNumber = ParseDecimalTextInteger(DecimalText(UnescapeXmlText(value).c_str()));
        }
    }

    const bool isArea = areaObjectNumbers.find(currentObjectNumber) != areaObjectNumbers.end();
    if (currentGroupName.empty() || !isArea)
    {
        return nullptr;
    }

    for (AreaValidationRecord& area : currentMap->areas)
    {
        if (area.objectNumber == currentObjectNumber)
        {
            area.name = currentGroupName;
            break;
        }
    }
    return nullptr;
}

const char* AreaValidationXmlReader::EndTag(unsigned int context, void* element)
{
    const char** name = static_cast<const char**>(element);
    if (stricmp(*name, "group") == 0)
    {
        currentGroupName.clear();
    }
    return nullptr;
}

int CompileScriptForValidation(const char* filename, const char* parameterString, unsigned int* line,
    unsigned int* column, stl::string* diagnosticText)
{
    TextLexer lexer(const_cast<char*>(filename), 0, 1);
    unsigned int compiledSize;
    void* compiledScript = g_scriptCompilerDiagnostics->CompileWithParameterString(
        &lexer, &compiledSize, g_scriptCompilationOutput, parameterString);
    if (compiledScript)
    {
        GetMemoryPool()->Free(compiledScript);
        return 1;
    }

    unsigned int errorLine;
    unsigned int errorColumn;
    lexer.TextLexer::GetTokenLocation(&errorLine, &errorColumn);
    if (line)
        *line = errorLine;
    if (column)
        *column = errorColumn;
    const char* diagnostic = g_scriptCompilerDiagnostics->diagnosticBuffer;
    while (*diagnostic != ':')
        ++diagnostic;
    *diagnosticText = diagnostic + 1;
    return 0;
}

void InitializeGroupNameRegistry()
{
    new (&g_groupNameMapNames) stl::hash_map<stl::string, stl::string>(100);
    atexit(DestroyGroupNameRegistry);
}

void DestroyGroupNameRegistry()
{
    g_groupNameMapNames.~hash_map();
}

void ClearGroupNameRegistry()
{
    g_groupNameMapNames.clear();
}

unsigned int ValidateMapGroups(const char* mapName, int* errorCount,
    void (*reportError)(stl::string*, const char*, int),
    stl::vector<stl::string>* typeZeroNames, stl::vector<stl::string>* otherNames)
{
    MapGroupValidator validator(mapName, errorCount, reportError, typeZeroNames, otherNames);
    {
        XmlParseContext parser(&validator, g_memoryPointerPool, 0);
        if (parser.ParseFile("CurrentMap/map.obj.xml", kMapXmlBufferCapacity))
        {
            return validator.valid;
        }
    }

    validator.scriptObjectPass = 0;
    {
        XmlParseContext parser(&validator, g_memoryPointerPool, 0);
        parser.ParseFile("CurrentMap/map.obj.xml", kMapXmlBufferCapacity);
    }
    return validator.valid;
}

const char* MapGroupValidator::ParseTag(unsigned int unused, void* node)
{
    const XmlElement& element = *static_cast<const XmlElement*>(node);
    stl::string message;
    if (scriptObjectPass)
    {
        if (stricmp(element.name, "scriptobj") != 0)
        {
            return nullptr;
        }
        stl::string className;
        unsigned int flags = 0;
        int objectNumber = kNoObjectNumber;
        const char* value = nullptr;
        for (AttributeReader attributes(element); !attributes.AtEnd(); attributes.FinishRound())
        {
            if (attributes.Take("class", value))
            {
                className.assign(UnescapeXmlText(value).c_str());
            }
            if (attributes.Take(kCoordinateXText, value))
            {
                ParseDecimalTextInteger(DecimalText(UnescapeXmlText(value).c_str()));
            }
            if (attributes.Take(kCoordinateYText, value))
            {
                ParseDecimalTextInteger(DecimalText(UnescapeXmlText(value).c_str()));
            }
            if (attributes.Take("num", value))
            {
                objectNumber = ParseDecimalTextInteger(DecimalText(UnescapeXmlText(value).c_str()));
            }
            if (attributes.Take("flags", value))
            {
                flags = ParseDecimalTextInteger(DecimalText(UnescapeXmlText(value).c_str()));
            }
        }
        if (objectNumber < 0)
        {
            return nullptr;
        }
        MapObjectCategory category = TemplateObject;
        if ((flags & kTemplateObjectFlag) == 0)
        {
            ScriptClassDefinition* definition = g_objectClassRegistry->FindClass(className.c_str());
            const bool isUnit = definition && definition->IsDerivedFromName("Unit");
            category = isUnit ? UnitObject : OtherScriptObject;
        }
        objectCategories[objectNumber] = category;
        return nullptr;
    }
    if (stricmp(element.name, "group") == 0)
    {
        inGroup = true;
        templateCount = 0;
        unitCount = 0;
        nonUnitScriptObjectCount = 0;
        int groupType = kUnspecifiedGroupType;
        const char* value = nullptr;
        for (AttributeReader attributes(element); !attributes.AtEnd(); attributes.FinishRound())
        {
            if (attributes.Take("name", value))
            {
                groupName.assign(UnescapeXmlText(value).c_str());
            }
            if (attributes.Take("type", value))
            {
                groupType = ParseDecimalTextInteger(DecimalText(UnescapeXmlText(value).c_str()));
            }
        }
        stl::vector<stl::string>& names =
            *(groupType == 0 ? typeZeroGroupNames : otherGroupNames);
        names.push_back(groupName);

        if (IsEmptyOrSpaces(groupName.c_str()))
        {
            valid = false;
            message = "[Group] there is group with empty name";
            if (reportError)
            {
                reportError(&message, kMapGroupInitialCheckDiagnosticCode, kGroupNameDiagnosticKind);
            }
        }
        const auto found = g_groupNameMapNames.find(groupName);
        if (found != g_groupNameMapNames.end())
        {
            valid = false;
            char buffer[kGroupDiagnosticBufferSize];
            sprintf(buffer, "[Group] group name '%s' already used in map '%s'",
                groupName.c_str(), found->second.c_str());
            message = buffer;
            if (reportError)
            {
                reportError(&message, kRegisteredGroupNameDiagnosticCode, kGroupNameDiagnosticKind);
            }
        }
        g_groupNameMapNames[groupName] = mapName;
        return nullptr;
    }
    if (stricmp(element.name, "obj") != 0)
    {
        return nullptr;
    }
    int objectNumber;
    const char* value = nullptr;
    for (AttributeReader attributes(element); !attributes.AtEnd(); attributes.FinishRound())
    {
        if (attributes.Take("num", value))
        {
            objectNumber = ParseDecimalTextInteger(DecimalText(UnescapeXmlText(value).c_str()));
        }
    }
    const auto found = objectCategories.find(objectNumber);
    if (found == objectCategories.end())
    {
        valid = false;
        char buffer[kGroupDiagnosticBufferSize];
        sprintf(buffer, "[Group] group '%s' refered to non-existing map object (handle: %u)",
            groupName.c_str(), static_cast<unsigned int>(objectNumber));
        message = buffer;
        if (errorCount)
        {
            ++*errorCount;
        }
        if (reportError)
        {
            reportError(&message, kGroupCategoryValidationDiagnosticCode, kObjectReferenceDiagnosticKind);
        }
        return nullptr;
    }
    switch (found->second)
    {
    case TemplateObject:
        ++templateCount;
        break;
    case UnitObject:
        ++unitCount;
        break;
    case OtherScriptObject:
        ++nonUnitScriptObjectCount;
        break;
    }
    return nullptr;
}

const char* MapGroupValidator::EndTag(unsigned int context, void* element)
{
    if (scriptObjectPass)
        return nullptr;

    stl::string message;
    const char* name = *static_cast<const char* const*>(element);
    if (_stricmp(name, "group") != 0)
        return nullptr;

    if (templateCount > 0 &&
        static_cast<int>(static_cast<unsigned int>(nonUnitScriptObjectCount) +
                         static_cast<unsigned int>(unitCount)) > 0)
    {
        valid = 0;
        char buffer[1024];
        sprintf(buffer, "[Group] group '%s' contains template and non-template objects", groupName.c_str());
        message = buffer;
        if (reportError)
            reportError(&message, kGroupCompositionDiagnosticCode, 1);
    }
    if (static_cast<int>(static_cast<unsigned int>(nonUnitScriptObjectCount) *
                         static_cast<unsigned int>(unitCount)) > 0)
    {
        valid = 0;
        char buffer[1024];
        sprintf(buffer, "[Group] group '%s' contains units and non-unit script objects", groupName.c_str());
        message = buffer;
        if (reportError)
            reportError(&message, kGroupCompositionDiagnosticCode, 1);
    }
    inGroup = 0;
    return nullptr;
}
