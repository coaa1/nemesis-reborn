#pragma once
#include "base/Object.h"
#include "world/Visible.h"

class VisibleSortNode;

#pragma pack(push, 2)
class CVXHealthBars : public CVXVisible, virtual public CObject
{
public:
    virtual ~CVXHealthBars();
    virtual void Draw(void* target, int drawingContext);
    virtual bool UpdateView();
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXHealthBars();

    VisibleSortNode sortNode;
};
#pragma pack(pop)

extern const char* g_cvxHealthBarsClassName;
