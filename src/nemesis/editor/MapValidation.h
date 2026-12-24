#pragma once
#include "stl/hash_map.h"
#include "stl/hash_set.h"
#include "stl/list.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "resource/XmlParser.h"

struct AreaValidationRecord;
class MapAreaValidationRecord;

#pragma pack(push, 2)
// Area name, transition map and area strings, and object number.
struct AreaValidationRecord
{

    stl::string name;
    stl::string targetMap;
    stl::string targetArea;
    int objectNumber;
};

// Map path and name strings with its collected area-record list.
class MapAreaValidationRecord
{
public:
    ~MapAreaValidationRecord()
    {
    }

    stl::string path;
    stl::string name;
    stl::list<AreaValidationRecord> areas;
};

// Polymorphic XML handler collecting area transitions and resolving group names.
class AreaValidationXmlReader : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    ~AreaValidationXmlReader()
    {
    }
    AreaValidationXmlReader() : currentMap(nullptr) {}

    MapAreaValidationRecord* currentMap;
    stl::hash_set<int> areaObjectNumbers;
    int collectingScriptObjects;
    stl::string currentGroupName;
    int currentObjectNumber;
};

// Polymorphic XML handler indexing object categories and validating named map groups.
class MapGroupValidator : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    MapGroupValidator(const char* name, int* errors, void (*report)(stl::string*, const char*, int), stl::vector<stl::string>* typeZeroNames, stl::vector<stl::string>* otherNames) : groupNames(100), objectCategories(100), inGroup(0), scriptObjectPass(1), mapName(name), errorCount(errors), reportError(report), valid(1), typeZeroGroupNames(typeZeroNames), otherGroupNames(otherNames) {}

    stl::hash_map<stl::string, stl::string> groupNames;
    stl::hash_map<unsigned int, unsigned int> objectCategories;
    int inGroup;
    int scriptObjectPass;
    stl::string groupName;
    stl::string mapName;
    int templateCount;
    int unitCount;
    int nonUnitScriptObjectCount;
    int* errorCount;
    void (*reportError)(stl::string*, const char*, int);
    int valid;
    stl::vector<stl::string>* typeZeroGroupNames;
    stl::vector<stl::string>* otherGroupNames;
};

// Doubly linked standard list node containing an AreaValidationRecord.
struct AreaValidationListNode
{

    AreaValidationListNode* next;
    AreaValidationListNode* previous;
    AreaValidationRecord value;
};

// An XML attribute name and escaped value.
struct ValidationXmlAttribute
{

    const char* name;
    char* value;
};

// An XML attribute name and its encoded text value.
struct MapValidationXmlAttribute
{

    const char* name;
    const char* value;
};
#pragma pack(pop)

int IsValidAsciiScriptIdentifier(const char* text);
unsigned int ValidateMap(const char* mapName, const char* displayName, int keepMap, int* errors, void (*report)(const stl::string*, const char*, int));
unsigned int ValidateInnNames(int* errors, void (*report)(const stl::string*, const char*, int));
unsigned int ValidateAdventureDefinitions(int* errors, void (*report)(const stl::string*, const char*, int));
unsigned int ValidateAdventureIntegrity(int* errors, void (*report)(const stl::string*, const char*, int));
int ValidateMapAreas(int* errors, void (*report)(const stl::string*, const char*, int));
int CompileScriptForValidation(const char* filename, const char* parameterString, unsigned int* line, unsigned int* column, stl::string* diagnosticText);
void InitializeGroupNameRegistry();
void DestroyGroupNameRegistry();
void ClearGroupNameRegistry();
unsigned int ValidateMapGroups(const char* mapName, int* errorCount, void (*reportError)(const stl::string*, const char*, int), stl::vector<stl::string>* objectNames, stl::vector<stl::string>* groupNames);

extern const char kMapChangeFailurePrefix[28];
extern const char kMapRecoveryFailurePrefix[28];
extern const char kClosingSingleQuoteText[4];
extern const char kMapRecoveryFailureText[36];
extern const char kAdventureIntegrityHeading[31];
extern const char* const kMapValidationFailureDiagnosticCode;
extern const char* const kMapRecoveryFailureDiagnosticCode;
extern const char* const kMissingTargetMapDiagnosticCode;
extern const char* const kInvalidAreaNameDiagnosticCode;
extern const char* const kInvalidTargetMapDiagnosticCode;
extern const char* const kInvalidTargetAreaDiagnosticCode;
extern const char* const kUnknownTargetMapDiagnosticCode;
extern const char* const kUnknownTargetAreaDiagnosticCode;
extern const char* const kGroupCategoryValidationDiagnosticCode;
extern const char* const kGroupCompositionDiagnosticCode;
extern const char* const kMapGroupInitialCheckDiagnosticCode;
extern const char* const kRegisteredGroupNameDiagnosticCode;
extern const char* const kGroupNameValidationDiagnosticCode;
extern const char* const kInvalidScriptIdentifierDiagnosticCode;
extern stl::hash_map<stl::string, stl::string> g_groupNameMapNames;
extern void** g_groupNameRegistryBucketsBegin;
extern void** g_groupNameRegistryBucketsEnd;
extern void** g_groupNameRegistryBucketsAllocationEnd;
extern unsigned int g_groupNameRegistryEntryCount;
