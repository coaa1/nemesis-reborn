#pragma once
#include "base/Geometry.h"
#include "base/Object.h"
#include "game/ScriptClass.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "world/MapObject.h"

class CVXArea;
class CVXPersistStream;
class CVXPersistent;
class CVXScriptObj;
class Circle;
class Point32;
class Rect32;
class RectangleArea;
class ScriptClassDefinition;

#pragma pack(push, 2)
class RectangleArea : public CVXPersistent
{
public:
    virtual void Persist(CVXPersistStream* stream);
    int ClassifyRectangleOverlap(const Rect32* rectangle);
    RectangleArea(const RectangleArea& source);
    RectangleArea* CopyBoundsFrom(const RectangleArea* source);
    RectangleArea(const Rect32& rectangle) : bounds(rectangle)
    {
    }
    Rect32* CopyViewBounds(Rect32* output)
    {
        *output = bounds;
        return output;
    }
    RectangleArea() : CVXPersistent()
    {
    }
    RectangleArea(const Rect32* rectangle) : CVXPersistent(), bounds(*rectangle)
    {
    }

    Rect32 bounds;
};

class CVXArea : public CVXScriptObj, virtual public CObject
{
public:
    virtual void Persist(CVXPersistStream* stream);
    virtual void ReadXmlAttributes(void* attributes);
    virtual const char* WriteXmlAttributes(void* output);
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXArea(ScriptClassDefinition* definition);
    unsigned int SetCircle(int x, int y, unsigned int radius);
    Point32* GetCenter(Point32* result);
    Rect32* GetBounds(Rect32* result);
    CVXArea() : CVXScriptObj(true), rectangle()
    {
    }
    explicit CVXArea(unsigned short argument) : CVXScriptObj(static_cast<unsigned int>(argument)), rectangle()
    {
    }

    unsigned int isCircular;
    Circle circle;
    RectangleArea rectangle;
};
#pragma pack(pop)

void* CreateCVXArea();
Point32* GetRandomPointInArea(Point32* result, CVXArea* area, int attempts);

extern const char* g_areaClassName;
extern const char kAreaRadiusAttributeName[2];
