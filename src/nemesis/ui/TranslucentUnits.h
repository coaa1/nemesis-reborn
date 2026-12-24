#pragma once
#include "stl/vector.h"
#include "base/Object.h"
#include "platform/CRuntime.h"
#include "world/SpatialCoverage.h"
#include "world/Visible.h"

class CVXTranslucentUnits;
class CVXVisible;
class CVXVisibleObj;
class SpatialBitGrid;
class VisibleSortNode;

#pragma pack(push, 2)
class CVXTranslucentUnits : public CVXVisible, virtual public CObject
{
public:
    virtual ~CVXTranslucentUnits();
    virtual void Draw(void* target, int drawingContext);
    virtual bool UpdateView();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXTranslucentUnits();
    void InvalidateUnitList();

    VisibleSortNode sortNode;
    int unitListDirty;
    stl::vector<CVXVisibleObj*> translucentUnits;
};

// Temporary collection context containing owner, current time, and spatial mask.
class TranslucentUnitCollector
{
public:
    void CollectUnit(CVXVisible* object);

    CVXTranslucentUnits* owner;
    unsigned int currentTime;
    SpatialBitGrid availableCells;
};
#pragma pack(pop)

extern const char* g_translucentUnitsClassName;
