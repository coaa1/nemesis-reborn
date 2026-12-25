#pragma once



#pragma pack(push, 2)
// Two ints, x and y: a cell or map position in the pathfinders, a plain pair elsewhere (help history entry, node pair, region contact).
struct IntPair
{

    int x;
    int y;
};

// A polygon edge for the scanline filler, sorted by its current x.
struct PolygonEdgeByX
{

    int startY;
    int endY;
    float x;
    float step;
};

// A polygon edge for the scanline filler, sorted by the row it starts on.
struct PolygonEdgeByStartY
{

    int startY;
    int endY;
    float x;
    float step;
};

// An opaque sorting value paired with a null-terminated name.
struct SortNameEntry
{

    void** virtualTable;
    const unsigned char* text;
};
#pragma pack(pop)

bool __stdcall IsEntryNameLess(const void* left, const void* right);
