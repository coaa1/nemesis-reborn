#pragma once
#include "stl/list.h"
#include "base/Geometry.h"
#include "engine/ScriptObjectList.h"
#include "game/PlayerState.h"
#include "game/ScriptClass.h"
#include "ui/ObjectPicking.h"
#include "world/MapObject.h"

class CVXScriptObj;
struct NearestObjectDistance;
class PlayerSelection;
class PlayerState;
class Point32;
class ScriptClassDefinition;
class ScriptObjectList;

#pragma pack(push, 2)
// Object identifier collection supporting membership, object resolution, merging, and counts.
class ObjectSelection
{
public:
    int IsObjectSelected(const unsigned short* objectId);
    int GetObjectCount();
    stl::list<unsigned short>& GetObjectIds() { return selection.unitHandles; }
    __declspec(property(get=GetObjectIds)) stl::list<unsigned short> objectIds;
    int GetSelectionKind() const { return selection.selectionKind; }
    void SetSelectionKind(int value) { selection.selectionKind = value; }
    __declspec(property(get=GetSelectionKind, put=SetSelectionKind)) int selectionKind;
    void Revalidate()
    {
        selection.Revalidate();
    }
    void AddSelection(const PlayerSelection* source)
    {
        selection.AddSelection(source);
    }
    void CopySelectedObjectIds(ScriptObjectList* destination)
    {
        selection.CopySelectedObjectIds(destination);
    }
    ScriptClassDefinition* GetCommonClass()
    {
        return selection.GetCommonClass();
    }
    operator PlayerSelection&()
    {
        return selection;
    }
    stl::list<unsigned short>& GetUnitHandles()
    {
        return selection.unitHandles;
    }
    __declspec(property(get=GetUnitHandles)) stl::list<unsigned short> unitHandles;
    void Clear()
    {
        selection.Clear();
    }
    void AddObject(const unsigned short* objectId)
    {
        selection.AddObject(objectId);
    }
    void RemoveObject(const unsigned short* objectId)
    {
        selection.RemoveObject(objectId);
    }
    void SetPlayer(void* player)
    {
        selection.SetPlayer(static_cast<PlayerState*>(player));
    }
    void AddSelection(const ObjectSelection* source)
    {
        selection.AddSelection(&source->selection);
    }
    int CanControl()
    {
        return selection.CanControl();
    }
    stl::list<ScriptClassDefinition*>& GetObjectClasses()
    {
        return selection.objectClasses;
    }
    __declspec(property(get=GetObjectClasses)) stl::list<ScriptClassDefinition*> objectClasses;
    unsigned short* FindObjectByClass(unsigned short* result, void* objectClass)
    {
        return FindObjectByClass(result, static_cast<ScriptClassDefinition*>(objectClass));
    }
    unsigned short* FindObjectByClass(unsigned short* result, ScriptClassDefinition* objectClass)
    {
        return selection.FindObjectByClass(result, objectClass);
    }
    CVXScriptObj* GetFirstObject()
    {
        return selection.GetFirstObject();
    }

    PlayerSelection selection;
};
#pragma pack(pop)

NearestObjectDistance FindNearestObjectSquaredDistance(stl::list<unsigned short>::iterator first, stl::list<unsigned short>::iterator last, Point32 position, int distanceSquared);
void RegisterSelectionDequeIteratorCleanup();
void GetAverageObjectPosition(ScriptObjectList* objects, Point32* result);
