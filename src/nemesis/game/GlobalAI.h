#pragma once
#include "stl/deque.h"
#include "stl/vector.h"
#include "base/Logger.h"
#include "engine/ScriptCompiler.h"
#include "engine/ScriptLibrary.h"
#include "engine/ScriptObjectList.h"
#include "game/Gaika.h"
#include "game/GaikaManager.h"
#include "game/PlayerProfile.h"
#include "game/ScriptAI.h"
#include "game/ScriptExecution.h"
#include "platform/CRuntime.h"
#include "resource/HandleObject.h"
#include "resource/IniConfiguration.h"
#include "resource/PersistStream.h"
#include "ui/BasicGame.h"
#include "ui/GameConsole.h"
#include "ui/GameMenu.h"

class ArmySquad;
class CHandleObject;
class CVXMapObj;
class CVXPersistStream;
class GaikaManager;
class GaikaRegion;
class IniFile;
struct IniRecord;
class Logger;
class LsaRegion;
struct MaikaEntry;
class ScriptObjectList;

#pragma pack(push, 2)
// A source region, intermediate MAIKA region, and destination region.
struct MaikaEntry
{

    unsigned short source;
    unsigned short destination;
    unsigned short maika;
};

// Global AI manager with GAIKA and LSA vectors, slot grid, and MAIKA history; class name supplied by diagnostic.
class CVXGlobalAI
{
public:
    void Persist(CVXPersistStream* archive);
    GaikaRegion* GetGaika(unsigned short index);
    static unsigned int __stdcall GetGaikaAtPosition(int x, int y);
    void RecordMaika(unsigned short source, unsigned short destination, unsigned short maika);
    void UpdateSquadRegionRegistration(unsigned int squadHandle, unsigned int oldRegion, unsigned int newRegion);
    void UpdateObjectGaika(unsigned int objectId, unsigned int oldGaika, unsigned int newGaika);
    unsigned int ReadAIRegionCounter(int column, unsigned int row);
    void WriteAIRegionCounter(int column, unsigned int row, unsigned int count);
    unsigned int ReadRegionTagAtWorldPosition(int x, int y);
    void AppendUnitIdentifierToRegionQueue(const CHandleObject* item, unsigned int index);
    ScriptObjectList* FindRegionUnitQueue(unsigned int recordId);
    void SaveDebugBitmap(const char* filename);
    CVXGlobalAI()
    {
    }
    GaikaRegion* GetRegionsEnd()
    {
        return objectRegionIndices.regions.data() + objectRegionIndices.regions.size();
    }
    __declspec(property(get=GetRegionsEnd)) GaikaRegion* regionsEnd;
    GaikaRegion* GetRegionsCapacity()
    {
        return objectRegionIndices.regions.data() + objectRegionIndices.regions.capacity();
    }
    __declspec(property(get=GetRegionsCapacity)) GaikaRegion* regionsCapacity;
    void BuildRegions()
    {
        objectRegionIndices.BuildRegions();
    }
    unsigned int GetRegionCount() const
    {
        return objectRegionIndices.regions.size();
    }
    GaikaRegion& GetRegion(unsigned int index)
    {
        return objectRegionIndices.regions[index];
    }
    GaikaRegion* GetRegions()
    {
        return objectRegionIndices.regions.data();
    }
    __declspec(property(get=GetRegions)) GaikaRegion* regions;
    stl::vector<LsaRegion>& GetRegionCategories()
    {
        return objectRegionIndices.regionRecords;
    }
    __declspec(property(get=GetRegionCategories)) stl::vector<LsaRegion> regionCategories;
    unsigned short*& GetGaikaSlots()
    {
        return objectRegionIndices.regionLabels;
    }
    __declspec(property(get=GetGaikaSlots)) unsigned short* gaikaSlots;
    unsigned short& GetSlotResolutionX()
    {
        return objectRegionIndices.width;
    }
    __declspec(property(get=GetSlotResolutionX)) unsigned short slotResolutionX;
    unsigned short& GetSlotResolutionY()
    {
        return objectRegionIndices.height;
    }
    __declspec(property(get=GetSlotResolutionY)) unsigned short slotResolutionY;
    static void ReportProfileScriptError(const char* path, const char* error)
    {
        if (!g_logger)
        {
            g_logger = new Logger;
        }
        if (g_logger->reportInvalidThread)
        {
            LogFormatted(g_logger, "\r\n ");
            LogFormattedWithContinuationPrefix(g_logger, "Error compiling %s: %s", path, error);
        }
        if (g_game && g_game->console && g_showScriptCompilationErrorsInConsole)
        {
            PrintConsoleFormatted(g_game->console, "Error compiling %s: %s", path, error);
        }
    }
    static void CompileProfileDirectory(const char* subdirectory)
    {
        enum
        {
            SectionBuckets = 0x20,
            EntryBuckets = 0x80,
            PathCapacity = 256
        };
        char path[PathCapacity] = "data/ai/";
        if (subdirectory)
        {
            strcat(path, subdirectory);
            strcat(path, kDirectorySlashSuffix);
        }
        char* filename = path + strlen(path);
        strcpy(filename, "ai.ini");
        IniFile profile(SectionBuckets, EntryBuckets, g_memoryPointerPool, false);
        if (profile.LoadFromFile(path))
        {
            return;
        }
        IniRecord* entry = reinterpret_cast<IniRecord*>(profile.GetConfiguration()->FindSectionResultWord("Scripts"));
        while (entry)
        {
            strcpy(filename, GetOptionalRecordKeyMember(entry));
            if (g_scriptLibrary->CompileScriptFile(path, path, GetIniValueText(entry), false))
            {
                ReportProfileScriptError(path, g_scriptCompilerDiagnostics->diagnosticBuffer);
            }
            entry = reinterpret_cast<IniRecord*>(ReadOptionalRecordLeadingWord(entry));
        }
    }

    GaikaManager objectRegionIndices;
    stl::deque<MaikaEntry> maikaHistory;
};

// Segmented iterator of the MAIKA history deque, passed by value to the deque algorithms.
struct MaikaDequeIterator
{

    MaikaEntry* current;
    MaikaEntry* first;
    MaikaEntry* last;
    MaikaEntry** node;
};
#pragma pack(pop)

unsigned int ReadGaikaRegionCodeById(int gaikaId);
unsigned int ReadGaikaRegionCodeAtPosition(unsigned int x, unsigned int y);
unsigned int ReadGaikaRegionCodeAtObjectPosition(const CVXMapObj* object);
unsigned int GetShipCount(int playerIndex, int recordIndex);
int CountAlliedShips(int player, int recordIndex);
int CountEnemyShips(int player, int recordIndex);
unsigned int GetShipNeeds(int playerIndex, int recordIndex);
unsigned int EvaluateSquadAffiliationMatch(ArmySquad* squad, short affiliation, int ignoreExclusionFlag);
void RefineSquadRegionClassification(unsigned int* classification, ArmySquad* squad, unsigned short regionIndex, int playerIndex);
void PersistLsaRegion(CVXPersistStream* archive, LsaRegion* region);

extern const int kSquadTargetDistanceLimits[3];
