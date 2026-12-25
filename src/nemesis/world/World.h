#pragma once
#include "stl/deque.h"
#include "stl/list.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "base/Geometry.h"
#include "editor/DefaultTool.h"
#include "editor/ObjectPlacementTool.h"
#include "engine/ScriptObjectList.h"
#include "engine/Scriptable.h"
#include "engine/Sequence.h"
#include "game/Building.h"
#include "game/ClassPlayerAreaQuery.h"
#include "game/Exploration.h"
#include "game/GlobalSpells.h"
#include "game/PlayerStatistics.h"
#include "game/ScriptClass.h"
#include "game/ScriptObjectClassCollector.h"
#include "game/Settlement.h"
#include "game/Unit.h"
#include "graphics/Bitmap.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "ui/MinimapObjectRenderer.h"
#include "ui/ObjectPicking.h"
#include "world/Area.h"
#include "world/ExplorationMap.h"
#include "world/MapObject.h"
#include "world/PackedWordGrid.h"
#include "world/PointVisibility.h"
#include "world/RandomMapSettlementLibrary.h"
#include "world/SpatialCoverage.h"
#include "world/TerrainView.h"
#include "world/UnitPathDestination.h"

class BestTargetSearchContext;
struct BuildingTargetSelection;
struct BuildingVisibilitySearchContext;
class CBitmap;
class CVXBuilding;
class CVXConvRegistry;
class CVXDefaultToolWnd;
class CVXMapObj;
class CVXPersistStream;
class CVXSequenceManager;
class CVXSettlement;
class Circle;
struct ClassListAreaQuery;
class ClassPlayerAreaQueryCollector;
struct DecorExclusionRegion;
class ExplorationMap;
class ExplorationSourceVisitor;
struct FlaggedClassAreaQuery;
struct FlaggedSpatialObjectCollector;
struct GoldenRainContext;
class MinimapMarkerVisitor;
struct MutableSettlementSearchContext;
struct ObjectDefinitionCircleQuery;
class ObjectPickState;
struct ObjectPlayerQueryMasks;
struct OccupancyQueryContext;
class PackedGrid64x16;
class PathDestinationQueryContext;
class PlayerScoreTotals;
class Point32;
struct PointVisibilitySearch;
class Rect16;
class Rect32;
class RectangleArea;
struct RectangleScriptObjectQuery;
struct RectangleSelectionQuery;
class ScriptClassDefinition;
class ScriptObjectClassCollector;
class ScriptObjectList;
class SettlementMilitaryCountVisitor;
class SettlementPlacementSearch;
struct SettlementTemplatePlacementContext;
class SpatialBitGrid;
class SpatialObjectCell;
class SpatialObjectCollector;
struct StarvationContext;
class TerrainView;
class UnitFeeder;

#pragma pack(push, 2)
// Visibility search filter, result, building, and sampled position.
struct BuildingVisibilitySearchContext
{

    unsigned int objectMask;
    bool found;
    CVXBuilding* building;
    Point32 position;
};

// Spatial query matching any class in a list.
struct ClassListAreaQuery
{
    ClassListAreaQuery(unsigned int collectIds, ScriptObjectList* output, stl::string classNames);
    bool VisitObject(CVXMapObj* object);

    unsigned int objectMask;
    ScriptObjectList* results;
    stl::list<ScriptClassDefinition*> classes;
    unsigned int collect;
    unsigned int found;
};

// Decor exclusion rectangle with a leading region word.
struct DecorExclusionRegion
{
    DecorExclusionRegion* InvalidateAndCopyBounds(const Rect32* rectangle);

    int regionWord;
    Rect32 bounds;
};

// Class-filtered spatial query with collection and existence modes.
struct FlaggedClassAreaQuery
{

    unsigned int objectMask;
    ScriptObjectList* results;
    ScriptClassDefinition* classInfo;
    int collect;
    int found;
    int excludeMessengers;
};

// Object mask and destination for flagged spatial objects.
struct FlaggedSpatialObjectCollector
{
    int CollectObject(CVXMapObj* object);

    unsigned int objectMask;
    stl::deque<void*>* results;
};

#pragma pack(push, 1)
// Object flag and definition filters with a flag indicating a matching object.
struct ObjectDefinitionCircleQuery
{

    unsigned int objectMask;
    ScriptClassDefinition* definition;
    bool found;
};
#pragma pack(pop)

// Object mask and terrain bounds for an occupancy query.
struct OccupancyQueryContext
{

    unsigned int objectMask;
    Rect32 bounds;
};

// Object flag and script class filters with the tool receiving matching objects.
struct RectangleSelectionQuery
{

    unsigned int objectMask;
    CVXDefaultToolWnd* tool;
    ScriptClassDefinition* classDefinition;
};

class SpatialObjectCell : public CVXPersistent
{
public:
    virtual ~SpatialObjectCell();
    virtual void Persist(CVXPersistStream* stream);
    SpatialObjectCell();

    CVXMapObj* firstObject;
    CVXMapObj* tail;
    unsigned int objectFlags;
};

// Object flags and player mask used by spatial searches.
struct ObjectPlayerQueryMasks
{
    bool MatchesPlayerMask(const CVXMapObj* target);
    void Initialize(unsigned int playerIndex, unsigned int objectMask);
    operator unsigned int() const { return spatialMask; }
    ObjectPlayerQueryMasks& operator=(unsigned int mask) { spatialMask = mask; return *this; }

    unsigned int spatialMask;
    unsigned int playerMask;
};

// Spatial collection context with object and player masks, results, callback, and context.
class SpatialObjectCollector
{
public:
    int CollectObject(CVXMapObj* object);
    unsigned int& GetPlayerMask() { return objectMask.playerMask; }
    void SetPlayerMask(unsigned int mask) { objectMask.playerMask = mask; }
    __declspec(property(get=GetPlayerMask, put=SetPlayerMask)) unsigned int playerMask;

    ObjectPlayerQueryMasks objectMask;
    stl::deque<CVXMapObj*>* results;
    int (*filter)(CVXMapObj*, unsigned int);
    unsigned int filterContext;
};

// Object mask and class filters for reducing building and wagon food stores.
struct StarvationContext
{

    unsigned int objectMask;
    ScriptClassDefinition* classFilters[4];
};

class World : public CVXScriptable
{
public:
    virtual ~World();
    virtual void Persist(CVXPersistStream* stream);
    void RenderMinimapMarkersInRegion(RectangleArea* query, MinimapMarkerVisitor* visitor);
    void FindPickCandidatesInArea(RectangleArea* area, ObjectPickState* search);
    void ReapplyPositionsInArea(RectangleArea* area, const unsigned int* mask);
    void CreateDecorOutsideExcludedBounds(const Rect32* area, const DecorExclusionRegion* excludedRegion);
    void CullOccupiedPathDestinations(RectangleArea* query, PathDestinationQueryContext* context);
    void CollectLiveClassObjectIdsInArea(RectangleArea* region, ClassPlayerAreaQueryCollector* query);
    void FindOrCollectFlaggedClassObjectsInArea(RectangleArea* region, FlaggedClassAreaQuery* query);
    void QueryObjectsInRectangle(RectangleArea* region, ClassListAreaQuery* query);
    void VisitObjectsInCircle(Circle* circle, ClassListAreaQuery* visitor);
    void CollectFlaggedObjectsInCircle(Circle* circle, FlaggedSpatialObjectCollector* visitor);
    void VisitObjectsInRectangle(RectangleArea* area, FlaggedSpatialObjectCollector* visitor);
    void FindVisibilityQueryMatchInCircle(Circle* circle, BuildingVisibilitySearchContext* query);
    void SelectBuildingTargetInRectangle(RectangleArea* area, BuildingTargetSelection* selection);
    void ApplyGoldenRainInRectangle(RectangleArea* area, GoldenRainContext* context);
    void ApplyStarvationInArea(RectangleArea* area, StarvationContext* filter);
    void CollectFilteredObjectsInArea(stl::deque<CVXMapObj*>* results, RectangleArea* area, unsigned int playerMask, int (*filter)(CVXMapObj*, unsigned int), unsigned int filterContext, unsigned int objectMask);
    void CollectObjectsByFlagsInArea(stl::deque<CVXMapObj*>* results, RectangleArea* area, unsigned int objectMask);
    void CollectScriptObjectsInCircle(Circle* circle, ScriptObjectClassCollector* collector);
    void EnumerateBestTargetCandidatesInCircle(Circle* circle, BestTargetSearchContext* visitor);
    void CountMilitaryInCircle(Circle* circle, SettlementMilitaryCountVisitor* query);
    World(int width, int height);
    void ClearObjects();
    CVXSettlement* GetOrCreateSettlement(int index, unsigned int playerIndex, unsigned int kind, unsigned int maxPopulation, unsigned int maxGarrisonUnits, unsigned int maxGold, unsigned int maxFood, unsigned int unusedOption, unsigned int population, unsigned int currentFood, unsigned int currentGold, const char* const* iconName);
    CVXSettlement* GetOrCreateSettlementFromString(int index, unsigned int playerIndex, ScriptClassDefinition* definition, unsigned int maxPopulation, unsigned int maxGarrisonUnits, unsigned int maxGold, unsigned int maxFood, unsigned int unusedOption, unsigned int population, unsigned int currentFood, unsigned int currentGold, stl::string iconName);
    void DestroySettlement(int index);
    const char* LoadSequences();
    const char* LoadConversationsAndTransitionMasks();
    unsigned int SampleHeight(const Point32* position);
    CVXMapObj* SelectObjectInCircle(const Point32* center, int radius, unsigned int mask, int (__cdecl *compare)(CVXMapObj*, CVXMapObj*, unsigned int), unsigned int context, unsigned int playerMask);
    void CollectRectangleQueryResults(stl::deque<CVXMapObj*>* results, const Rect32* rectangle, unsigned int objectMask, int (*filter)(CVXMapObj*, unsigned int), unsigned int filterContext, int playerIndex);
    void CollectObjectsInCircle(stl::deque<CVXMapObj*>* results, const Point32* center, int radius, unsigned int mask, int (__cdecl *callback)(CVXMapObj*, unsigned int), unsigned int context, unsigned int playerMask);
    void DestroyAllSpatialObjects();
    void CompileVictoryConditionScript();
    void TestPointVisibilityInCircle(Circle* circle, PointVisibilitySearch* search);
    void CollectObjectsInRectangle(RectangleArea* area, SpatialObjectCollector* collector);
    void ApplyOccupancyInQueryRectangle(RectangleArea* query, OccupancyQueryContext* occupancyFilter);
    void RefreshObjectPositionsInRegion(RectangleArea* region, void* auxiliaryStorage);
    void PlaceSettlementTemplatesInRegion(RectangleArea* region, SettlementTemplatePlacementContext* context);
    void FindMutableSettlement(RectangleArea* area, MutableSettlementSearchContext* result);
    void CollectScriptObjectsInRectangle(RectangleArea* area, RectangleScriptObjectQuery* query);
    void ClearScriptObjectCommandsInRectangle(RectangleArea* query, const unsigned int* objectMask);
    void AddObjectExplorationInArea(RectangleArea* area, ExplorationSourceVisitor* context);
    void AccumulateUnitAndWagonTotals(RectangleArea* query, PlayerScoreTotals* totals);
    void CollectAreasInRectangle(RectangleArea* region, const unsigned int* filter);
    void SelectObjectsInRectangle(RectangleArea* area, RectangleSelectionQuery* selection);
    void FindSettlementPlacementCandidates(Circle* circle, SettlementPlacementSearch* search);
    void FindOwnedObjectInCircle(Circle* circle, ObjectDefinitionCircleQuery* query);
    void ApplyOccupancyInQueryRectangle(RectangleArea* query, void* occupancyFilter)
    {
        ApplyOccupancyInQueryRectangle(query, static_cast<OccupancyQueryContext*>(occupancyFilter));
    }
    void FindOwnedObjectInCircle(Circle* circle, void* query)
    {
        FindOwnedObjectInCircle(circle, static_cast<ObjectDefinitionCircleQuery*>(query));
    }
    void SelectObjectsInRectangle(RectangleArea* area, void* selection)
    {
        SelectObjectsInRectangle(area, static_cast<RectangleSelectionQuery*>(selection));
    }
    void CollectFlaggedObjectsInCircle(Circle* circle, void* visitor)
    {
        CollectFlaggedObjectsInCircle(circle, static_cast<FlaggedSpatialObjectCollector*>(visitor));
    }
    void VisitObjectsInRectangle(RectangleArea* area, void* visitor)
    {
        VisitObjectsInRectangle(area, static_cast<FlaggedSpatialObjectCollector*>(visitor));
    }

    SpatialObjectCell* cells;
    stl::vector<CVXMapObj*> spatialScratch;
    bool settlementObjectCacheValid;
    CBitmap* minimapBitmap;
    Rect16 minimapSourceBounds;
    stl::vector<CVXSettlement*> settlements;
    SpatialBitGrid coverageGrid;
    PackedGrid64x16 decorGrid;
    ExplorationMap* explorationMap;
    Rect32 bounds;
    TerrainView* terrainView;
    UnitFeeder* auxiliaryLists;
    CVXSequenceManager* sequenceManager;
    int clearingObjects;
};

// Spatial filter state holding selected object, comparison callback, and callback context.
class SpatialObjectSelection
{
public:
    int ConsiderObject(CVXMapObj* candidate);

    ObjectPlayerQueryMasks masks;
    CVXMapObj* selectedObject;
    int (__cdecl *compare)(CVXMapObj*, CVXMapObj*, unsigned int);
    unsigned int context;
};
#pragma pack(pop)

void __stdcall RecalculateSpatialCellFlags(SpatialObjectCell* cell);

extern const char* g_buildingClassName;
extern const char* g_scriptObjClassName;
extern CVXConvRegistry* g_globalConversations;
extern CVXConvRegistry* g_localConversations;
