#pragma once



#pragma pack(push, 2)
// Two ints, x and y: a cell or map position in the pathfinders, a plain pair elsewhere (help history entry, node pair, region contact).
struct IntPair
{

    int x;
    int y;
};

// Sortable record with a float comparison key at byte offset eight.
struct Record16FloatSortEntry
{

    int startY;
    int endY;
    float x;
    float step;
};

// Sortable record with a signed integer comparison key at byte offset zero.
struct Record16IntegerSortEntry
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
