#pragma once
#include "base/Memory.h"
#include "base/Object.h"
#include "platform/Win32.h"

class CVXPersistStream;
class CVXPersistent;
class GridLayout32x4;

#pragma pack(push, 2)
class CVXPersistent : virtual public CObject
{
public:
    virtual ~CVXPersistent()
    {
    }
    virtual void Persist(CVXPersistStream* stream) = 0;
    virtual const char* GetClassName();
    virtual void* CastTo(const char* className);
    CVXPersistent& operator=(const CVXPersistent& source);
    CVXPersistent()
    {
    }
    explicit CVXPersistent(int forLoading)
    {
    }
    CVXPersistent(const CVXPersistent& source)
    {
    }
};

// Persistent class name and factory callback stored by class identifier.
struct ClassRegistration
{

    const char* name;
    void* (__cdecl*factory)();
};

class ExplorationMaskGrid : public CVXPersistent
{
public:
    virtual ~ExplorationMaskGrid();
    virtual void Persist(CVXPersistStream* stream);
    ExplorationMaskGrid() : width(1024), height(0)
    {
    }
    template<class Layout = GridLayout32x4>
    ExplorationMaskGrid() : width(1024), height(0)
    {
        Layout layout;
        layout.Initialize(width, width);
        rowStrideWords = layout.rowStrideWords;
        maxCellX = layout.maxCellX;
        maxCellY = layout.maxCellY;
        if (!height)
            height = width;
        const unsigned int alignment = 32;
        const unsigned int bytes = (((height << 2) >> 5) * width >> 8) + alignment;
        allocation = [](auto* pool, unsigned int size) { return pool->Allocate(size); }(GetMemoryPool(), bytes);
        data = reinterpret_cast<void*>((reinterpret_cast<unsigned int>(allocation) + alignment) & ~(alignment - 1));
        FillMemory(allocation, 0, bytes);
    }
    template<class InitializeStorage>
    explicit ExplorationMaskGrid(InitializeStorage initializeStorage) : width(1024), height(0)
    {
        initializeStorage(*this);
    }
    template<class Layout = GridLayout32x4>
    explicit ExplorationMaskGrid(unsigned int extent) : width(extent), height(0)
    {
        Layout layout;
        layout.Initialize(width, width);
        rowStrideWords = layout.rowStrideWords;
        maxCellX = layout.maxCellX;
        maxCellY = layout.maxCellY;
        if (height == 0)
            height = width;
        constexpr unsigned int alignment = 32;
        const unsigned int bytes = (((height << 2) >> 5) * width >> 8) + alignment;
        allocation = [](auto* pool, unsigned int size) { return pool->Allocate(size); }(GetMemoryPool(), bytes);
        data = reinterpret_cast<void*>((reinterpret_cast<UINT_PTR>(allocation) + alignment) & ~UINT_PTR(alignment - 1));
        FillMemory(allocation, 0, bytes);
    }

    void* data;
    void* allocation;
    unsigned int width;
    unsigned int height;
    unsigned int rowStrideWords;
    unsigned int maxCellX;
    unsigned int maxCellY;
};

// A creation function for a persistent class.
struct PersistentFactory
{

    CVXPersistent* (__cdecl*create)();
};
#pragma pack(pop)

extern const char* g_classNameCVXPersistent;
