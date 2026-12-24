#pragma once
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Geometry.h"
#include "base/Object.h"
#include "engine/ThreadManager.h"
#include "game/Building.h"
#include "game/ScriptClass.h"
#include "platform/CRuntime.h"
#include "resource/PersistStream.h"
#include "world/MapObject.h"

class CVXBuilding;
class CVXGlobalSpellsVisible;
class CVXMapObj;
class CVXPersistStream;
class CVXThreadable;
struct GlobalSpell;
class Point32;
class ScriptClassDefinition;
struct ThreadRecord;

#pragma pack(push, 2)
// Packed spell record containing type, player, start time, stonehenge identifier, and data.
struct GlobalSpell
{

    int spellType;
    int playerId;
    int startTime;
    unsigned short stonehengeId;
    int data;
};

class CVXGlobalSpells : public CVXThreadable, virtual public CObject
{
public:
    virtual ~CVXGlobalSpells();
    virtual void Persist(CVXPersistStream* stream);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXGlobalSpells();
    void UpdateSpells(ThreadRecord* thread);
    int StartSpell(CVXBuilding* building, int spellType, int playerId, unsigned int data);
    void StopSpell(CVXBuilding* building);
    unsigned int GetSpellType(const CVXBuilding* building);
    void SetSpellData(const CVXBuilding* building, unsigned int data);
    void DrawZoomMap(void* surface, Point32 position);
    explicit CVXGlobalSpells(int forLoading) : CVXThreadable(forLoading)
    {
    }

    unsigned int is_thread_running;
    CVXGlobalSpellsVisible* visible;
    stl::vector<GlobalSpell> spellEntries;
};

// Spatial visitor carrying an object mask and damage-magic handle to clear.
class DamageMagicReferenceClearVisitor
{
public:
    bool VisitObject(CVXMapObj* object);

    unsigned int objectMask;
    unsigned short magicId;
};

// Object mask, three class filters, effect argument, and affected-target count.
struct GoldenRainContext
{

    unsigned int objectMask;
    ScriptClassDefinition* classFilters[3];
    int amount;
    unsigned int affectedCount;
};
#pragma pack(pop)

void* CreateGlobalSpells();
void ClearDamageMagicReferences(unsigned short magicId);
void InitializeGlobalSpellNames();
void DestroyGlobalSpellNames();
void InitializeGlobalSpellConfiguration();

extern int g_globalSpellDurations[8];
extern unsigned int g_stonehengeWindOfWisdomDurationMs;
extern unsigned int g_stonehengeStarvationDurationMs;
extern unsigned int g_stonehengeGoldenRainDurationMs;
extern unsigned int g_stonehengeFinalSacrificeDurationMs;
extern unsigned int g_stonehengeBloodlustDurationMs;
extern unsigned int g_stonehengeTeutonDisasterDurationMs;
extern unsigned int g_tributeDurationMs;
extern const char* const kGlobalSpellsClassToken;
extern unsigned char g_globalSpellNamesDestroyed;
extern stl::string g_globalSpellNames[8];
extern stl::string g_spellSetupSecondTranslatedText;
extern stl::string g_spellSetupThirdTranslatedText;
extern stl::string g_spellSetupFourthTranslatedText;
extern stl::string g_spellSetupFifthTranslatedText;
extern stl::string g_spellSetupSixthTranslatedText;
extern stl::string g_spellSetupSeventhTranslatedText;
extern stl::string g_spellSetupEighthTranslatedText;
extern int g_isGlobalSpellType5Active;
