#pragma once

struct DisplaySettings;

#pragma pack(push, 2)
// Display flags, configured value, and category mask.
struct DisplaySettings
{

    unsigned int flags;
    unsigned long value;
    unsigned int categoryMask;
};

// Selection predicate containing a mask, optional mask index, and required flags.
class SelectionRequirement
{
public:
    SelectionRequirement();
    int MatchesSelection();
    SelectionRequirement(const DisplaySettings& settings)
        : selectionMask(settings.flags), selectionMaskIndex(settings.value), requiredSelectionFlags(settings.categoryMask)
    {
    }
    static SelectionRequirement& From(DisplaySettings& settings)
    {
        return reinterpret_cast<SelectionRequirement&>(settings);
    }

    unsigned int selectionMask;
    unsigned int selectionMaskIndex;
    unsigned int requiredSelectionFlags;
};

// Property name pointer paired with a display flag value.
struct DisplayFlagDefinition
{

    const char* name;
    unsigned int value;
};
#pragma pack(pop)

int IsSelectionMaskAllowed(unsigned int mask);
