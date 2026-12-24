#include "base/SortRecords.h"

bool __stdcall IsEntryNameLess(const void* left, const void* right)
{
    const unsigned char* leftText = static_cast<const SortNameEntry*>(left)->text;
    const unsigned char* rightText = static_cast<const SortNameEntry*>(right)->text;

    while (*leftText == *rightText)
    {
        if (*leftText == 0)
        {
            return false;
        }
        ++leftText;
        ++rightText;
    }

    return *leftText < *rightText;
}
