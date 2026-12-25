#pragma once
#include "stl/deque.h"
#include "stl/list.h"
#include "stl/map.h"
#include "stl/string.h"
#include "base/Geometry.h"
#include "engine/BytecodeBuffer.h"
#include "engine/ScriptLibrary.h"
#include "graphics/Bitmap.h"
#include "resource/HandleObject.h"
#include "resource/XmlParser.h"
#include "world/EntityResource.h"
#include "world/MapObject.h"

struct BehaviorScript;
class CHandleObject;
class CVXMapObj;
class CVXScriptObj;
class EntityResource;
class PackedScriptStorage;
class Point32;
class ScriptClassDefinition;
class ScriptLookupKey;
struct SeasonalEntityName;
class SharedBitmap;

#pragma pack(push, 2)
// Name of the entity that shows an object during one season.
struct SeasonalEntityName
{

    stl::string text;
};

// Name of one script that drives the behavior of an object.
struct BehaviorScript
{

    stl::string name;
};

// Provisional script class definition containing names, inheritance, lookup containers, and resources.
class ScriptClassDefinition : public XmlTagHandler
{
public:
    virtual const char* ParseTag(unsigned int unused, void* node);
    virtual const char* EndTag(unsigned int unused, void* element);
    stl::string ReadDefinitionName();
    ScriptClassDefinition();
    ~ScriptClassDefinition();
    EntityResource* GetEntityResource();
    int HasEntityName();
    const char* LoadEntityResource();
    const char* FindScriptEntryByNameAndPayload(const char* text, const void* payload);
    const char* LoadFromXml(const char* filename);
    const char* InheritProperties();
    const char* ResolveScriptInheritance();
    void ResolveListInheritance();
    bool GetBehaviorScript(unsigned int index, stl::string* destination);
    void RunBehaviorScript(const char* name, CVXScriptObj* subject, unsigned int argument);
    void RunOnDieScript(CHandleObject* subject);
    void RunOnKillScript(CHandleObject* killer, CHandleObject* victim);
    void RunOnEnterScript(CHandleObject* entering, CHandleObject* previous);
    int CheckCommandAvailability(const char* name, CHandleObject* source);
    int CheckPointCommandAvailability(const char* name, CHandleObject* source, Point32* point);
    int CheckObjectCommandAvailability(const char* name, CHandleObject* source, CHandleObject* target);
    void InsertUniquePrimaryResolveEntry(unsigned int entry);
    void InsertUniqueSecondaryResolveEntry(unsigned int entry);
    void InsertUniqueTertiaryResolveEntry(unsigned int entry);
    int IsBaseOf(ScriptClassDefinition* other);
    int IsDerivedFrom(ScriptClassDefinition* target);
    int IsDerivedFromName(const char* name);
    ScriptClassDefinition* FindCommonAncestor(ScriptClassDefinition* other);
    int GetSelectionCircleRadius() const { return formationRadius; }
    __declspec(property(get=GetSelectionCircleRadius)) int selectionCircleRadius;
    const stl::string& GetAnimationSound(int animation) const
    {
        // One name per animation, stored back to back.
        return (&behaviorScriptSources)[animation];
    }

    stl::string className;
    stl::string alias;
    stl::string parentName;
    stl::string cppClassName;
    SeasonalEntityName entityNames[4];
    ScriptClassDefinition* parent;
    stl::map<ScriptLookupKey, stl::string> eventScripts;
    stl::map<ScriptLookupKey, stl::string> availabilityScripts;
    stl::map<ScriptLookupKey, stl::string> behaviorScriptEntries;
    BehaviorScript behaviorScripts[4];
    unsigned int behaviorScriptCount;
    int inheritanceDepth;
    stl::list<unsigned int> commonCommands;
    stl::list<unsigned int> specificCommands;
    stl::list<unsigned int> inheritanceExclusions;
    bool scriptInheritanceResolved;
    bool listInheritanceResolved;
    unsigned char inheritanceVisitState;
    int entityResourceResolved;
    EntityResource* entityResource;
    bool entityOptionEnabled;
    int health;
    int inventoryCapacity;
    int minAttack;
    int maxAttack;
    unsigned int attackMode;
    int attackDelay;
    int meleeDefense;
    int rangedDefense;
    int foodRequired;
    int initialUnitFlags;
    int movementSpeed;
    int numericPropertiesAfterMovementSpeed;
    int sightRadius;
    int attackRange;
    int minimumAttackRange;
    int stepLength;
    int formationRadius;
    int formationRadiusOverride;
    int repairRate;
    int damageStateRepairDisabled;
    int garrisonExitInterval;
    int placementGridSize;
    int explorationMarkerEnabled;
    stl::string settlementTemplateName;
    int positionChecksumMode;
    stl::string behaviorScriptSources;
    stl::string behaviorScriptSources2;
    stl::string behaviorScriptSources3;
    stl::string behaviorScriptSources4;
    stl::string behaviorScriptSources5;
    stl::string behaviorScriptSources6;
    stl::string behaviorScriptSources7;
    stl::string behaviorScriptSources8;
    stl::string behaviorScriptSources9;
    stl::string behaviorScriptSources10;
    stl::string behaviorScriptSources11;
    stl::string behaviorScriptSources12;
    stl::string behaviorScriptSources13;
    stl::string behaviorScriptSources14;
    stl::string behaviorScriptSources15;
    stl::string behaviorScriptSources16;
    stl::string behaviorScriptSources17;
    stl::string behaviorScriptSources18;
    stl::string behaviorScriptSources19;
    stl::string behaviorScriptSources20;
    stl::string behaviorScriptSources21;
    stl::string behaviorScriptSources22;
    stl::string behaviorScriptSources23;
    stl::string behaviorScriptSources24;
    stl::string behaviorScriptSources25;
    stl::string behaviorScriptSources26;
    stl::string behaviorScriptSources27;
    stl::string behaviorScriptSources28;
    int maxArmySize;
    int armyExperienceBonusPercent;
    int radialDamageRadius;
    int catapultTargetPriority;
    int deathMagicEnabled;
    int foodConsumptionEnabled;
    int usesPlayerVisibility;
    int feedingEntries;
    int foragingFoodRecovery;
    stl::string replenishedItemId;
    int itemReplenishmentInterval;
    int inventoryVisible;
    stl::string itemTypes;
    int minimumItemLevel;
    int levelPerItem;
    int healthBarYOffset;
    stl::string unitTemplateName;
    stl::string help;
    SharedBitmap* sharedBitmap;
    PackedScriptStorage resourceStorage[4];
    int selectionFlags;
    stl::string mapName;
    stl::string alternateMapName;
    stl::string placementName;
    stl::string defenceGroup;
    stl::string projectileAnimationName;
    stl::string projectileShadowName;
    stl::string projectileTrailName;
    stl::string projectileImpactName;
    stl::string ambientPrefix;
    stl::string environmentalSoundPrefix;
    int projectileLaunchSlope;
    int projectileLaunchHeight;
    int cargoCapacity;
    int removeWhenEmpty;
    int formationGroupKey;
    int requiresGroupedDeletion;
    int settlementCanBeCaptured;
    int settlementCanBeAttacked;
    int producesSettlementGold;
    int producesSettlementFood;
    int deleteWithoutConfirmation;
    int settlementInitialFood;
    int settlementInitialGold;
    int settlementMaxFood;
    int settlementMaxGold;
    int settlementInitialPopulation;
    int settlementMaxPopulation;
    int settlementMaxGarrisonUnits;
    stl::string settlementResourceName;
    int captureHealthPercent;
    int editorCloneEnabled;
    Point32 teleportExitVector;
    int settlementPopulationContribution;
    stl::string alternateProjectileAnimationName;
    stl::string selectionSound;
    stl::string talkSound;
    int targetEligibility;
    int usesWaterApproach;
    int shipConstructionVariation;
    int maxTransportUnits;
    int coverageMaskDisabled;
    int unitFlagOption;
    int initialFlightHeight;
    unsigned int extensionWord;
    stl::string settlementIconColor;
};

class CVXSCRegistry
{
public:
    CVXSCRegistry();
    ~CVXSCRegistry();
    const char* Initialize(const char* directory);
    const char* Load(const char* directory);
    const char* ResolveClassInheritance();
    bool HasClass(const char* name);
    const char* CreateObjectByName(const char* name, CVXMapObj** result);
    static const char* __stdcall CreateObject(ScriptClassDefinition* description, CVXMapObj** result);
    const char* LoadClass(const char* filename);
    void ClearTreeEntryFlagsAndCounters();
    void LoadClassAndResolveNamedInheritance(const char* filename, const char* className);
    ScriptClassDefinition* FindClass(const char* name)
    {
        auto found = classes.find(name);
        return found != classes.end() ? found->second : nullptr;
    }

    stl::map<stl::string, ScriptClassDefinition*> classes;
    int initialized;
    unsigned int primaryResolveCount;
    unsigned int secondaryResolveCount;
};

// Definition-pointer deque followed by a base-class name filter.
class DerivedClassCollector
{
public:
    void AppendMatchingDefinition(stl::string entryName, ScriptClassDefinition* definition);

    stl::deque<ScriptClassDefinition*> matchingDefinitions;
    const char* requiredBaseClassName;
};

// An unsigned base value used to translate an integer offset.
struct StoredUnsignedOffset
{
    int Apply(int offset);

    unsigned int baseValue;
};

// Attacker and defender class of a combat bonus; also serves as the ordering of such pairs.
struct ClassPair
{
    ClassPair() : attacker(nullptr), defender(nullptr)
    {
    }

    ScriptClassDefinition* attacker;
    ScriptClassDefinition* defender;
};
#pragma pack(pop)

const char* GetRaceName(unsigned int race);
const char* GetRaceLetterPrefix(unsigned int raceIndex, char lowercase);
void HandleScriptObjectDeath(CVXScriptObj* object);
void CheckClassRace(stl::string className, const ScriptClassDefinition* objectClass);
int IsPeacefulOrAnimal(CVXMapObj* object);

extern const char g_animalClassName[7];
extern const char kIdleMethodName[5];
extern const char* g_cyclicClassInheritanceError;
extern const char* g_undefinedParentClassError;
extern const char* const kMissingIdleMethodReturnTable[];
extern const char kOnKillMethodName[7];
extern const char g_peacefulClassName[9];
extern unsigned int g_boolObjectPairSignatureStorageWord;
extern unsigned int g_voidObjectSignatureStorageWord;
extern unsigned int g_boolObjectPointSignatureStorageWord;
extern unsigned int g_boolObjectSignatureStorageWord;
extern unsigned int g_behaviorSignatureState;
extern unsigned int g_onDieSignatureState;
extern unsigned int g_voidObjectPairSignatureStorageWord;
extern unsigned int g_voidObjectPointSignatureStorageWord;
extern unsigned int g_onKillSignatureState;
extern unsigned int g_onEnterSignatureStorageWord;
