#pragma once
#include "stl/deque.h"
#include "stl/map.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Object.h"
#include "engine/Scriptable.h"
#include "engine/ThreadManager.h"
#include "game/AIExecution.h"
#include "game/GaikaState.h"
#include "game/Settlement.h"
#include "resource/PersistStream.h"

class CExecutionAI;
class CVXAI;
class CVXPersistStream;
class CVXScriptable;
class CVXSettlement;
class CVXShip;
class CVXUnit;
struct LAIKA;
class ScriptObjectList;
class TVXBasicGameSettings;
class ThreadManager;
struct ThreadRecord;

unsigned short GetSettlementEconomyScript(CVXSettlement* settlement, int playerIndex);

#pragma pack(push, 2)
class CVXAI : public CVXScriptable, virtual public CObject
{
public:
    virtual ~CVXAI();
    virtual void Persist(CVXPersistStream* stream);
    virtual void DispatchThread(void* context);
    virtual unsigned int GetThreadCount();
    virtual void BeforeScriptExecution(int scriptId);
    virtual int AfterScriptExecution(unsigned int scriptIndex, unsigned int executionResult);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXAI(ThreadManager* manager, int playerIndex, unsigned short gaikaCount);
    void InitializeScripts();
    void SetGaikaPriority(unsigned short entryIndex, int priority);
    void Update(ThreadRecord* thread);
    void WriteStoredIntegerToScriptThreadText(int threadId);
    unsigned int GetGaikaStrategy(unsigned short gaikaId);
    void RunGaikaStrategy(unsigned short gaikaId, unsigned int strategy);
    unsigned short GetSettlementEconomyScript(CVXSettlement* settlement);
    void RunSettlementEconomyScript(CVXSettlement* settlement, unsigned int script);
    unsigned short GetRecordIndex(unsigned short gaikaId);
    LAIKA* FindLaika(unsigned short index)
    {
        return index < laikas.size() ? &laikas[index] : 0;
    }
    CVXAI() : CVXScriptable(false) {}

    unsigned int player;
    CExecutionAI* executionAI;
    stl::vector<LAIKA> laikas;
    stl::vector<unsigned short> gaikaMap;
    stl::string name;
    unsigned short difficulty;
    stl::vector<unsigned short> settlementScripts;
    stl::vector<unsigned int> variables;
};

class CVXAIHelper : public CVXScriptable, virtual public CObject
{
public:
    virtual ~CVXAIHelper();
    virtual void Persist(CVXPersistStream* stream);
    virtual void OnScriptFinished(int scriptId, unsigned int result);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXAIHelper(ThreadManager* manager, unsigned int interval);
    int RunAIHelper(const char* name, const char* helperName, unsigned int parameterCount, const char* firstArgument, const char* secondArgument, const char* thirdArgument, const char* fourthArgument, const char* fifthArgument, const char* sixthArgument, const char* seventhArgument);
    void StopAIHelper(const char* name);
    CVXAIHelper() : CVXScriptable(0) {}

    stl::map<stl::string, int> helperIds;
    stl::vector<stl::string> compiledHelpers;
    int execInterval;
};
#pragma pack(pop)

void* CreateAI();
void* CreateAIHelper();
void CompileAIHelperScript(stl::string script);
unsigned int RunAIScript(CVXAI* ai, const char* filename, const char* declaration, unsigned int slot, ...);
void InitializeAIEmptyDequeIterator();
void VisitAiPersistenceRecord(unsigned short* record, CVXPersistStream* stream, const char* tag);
void DumpPlayerAIVariables(int playerIndex, const char* prefix);
void ReplacePlayerAI(int playerIndex, const char* name, short difficulty);
int InitializeAIProfileNames();
void DestroyAIProfileNames();
CVXAI* ReadScriptSelectedPlayerFirstWord();
char* ResolveAIScriptPath(int playerIndex, const char* filename);
unsigned int EvaluateArmyNeedScript(unsigned short army, int playerIndex, unsigned int firstArgument, unsigned int secondArgument, unsigned int thirdArgument, unsigned int fourthArgument);
unsigned int EvaluateRecruitScript(unsigned int playerId, unsigned int recruitId, unsigned int argument, unsigned short* recruitResult);
bool ExecuteSendSquadScript(int playerIndex, unsigned int squadIndex, unsigned short argument);
int EvaluateMaxTakeScript(int playerId, unsigned short argument, int* taken);
unsigned int EvaluateGAIKAStrategyScript(unsigned int parameter, int playerIndex);
int RunCheckMAIKAScript(int playerIndex, unsigned short source, unsigned short destination, unsigned short maika);
int CalculateGAIKAPriority(int playerIndex, unsigned short argument);
unsigned short FindEligibleRecruitmentCandidate(int playerIndex, unsigned short sourceFilter, unsigned short destinationFilter);
const char* GetAIStateConstantName(unsigned int index);
const char* GetAIVariableName(unsigned int index);
void LoadAIConstantNames(const char* filename);
void CollectAiConfigurationKeyNames();
void RegisterAIProfile(const char* name);
void InitializePlayerAIVariables(int playerIndex);
CVXShip* FindAvailableAITransportShip(int groupId, const char* destination, int x, int y, int ownerId);
int FindAiTransportRoute(unsigned int source, unsigned int destination, unsigned int category, char* filter, int option1, int option2, stl::deque<unsigned short>* path);
int CalculateUnitStrength(CVXUnit* unit);
int CalculateUnitStrengthById(unsigned short objectId);
void InitializeAI(TVXBasicGameSettings* mapSettings);
void PersistAI(CVXPersistStream* persist);
void ReleaseAI();
void InitializeAIProfiles();

extern const char g_aiScriptFileSuffix[4];
extern const char* g_cvxAIHelperClassName;
extern const char* const kAiRuntimeClassName;
extern const char g_armyNeedScriptFilename[];
extern const char g_recruitScriptFilename[15];
extern const char g_sendSquadScriptFilename[13];
extern const char g_maxTakeScriptFilename[15];
extern const char g_gaikaStrategyScriptFilename[17];
extern const char g_checkMaikaScriptName[14];
extern const char g_getEconomyScriptName[20];
extern const char g_calcGaikaPriorityScriptName[21];
extern unsigned short g_aiVariableNameBase;
extern stl::string* g_aiProfileNamesBegin;
extern stl::string* g_aiProfileNamesEnd;
extern stl::string* g_aiProfileNamesCapacityEnd;
extern unsigned short g_aiStateConstantNameBase;
extern unsigned int g_aiEnabled;
extern ScriptObjectList* g_pendingAIUnits;
