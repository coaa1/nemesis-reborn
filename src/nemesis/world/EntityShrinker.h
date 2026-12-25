#pragma once
#include "stl/set.h"
#include "stl/string.h"
#include "engine/ScriptArguments.h"
#include "game/ScriptEnvironment.h"
#include "graphics/Bitmap.h"
#include "graphics/MemoryDC.h"
#include "platform/CRuntime.h"
#include "world/EntityResource.h"

class CBitmap;
class CMemoryDC;
class EntityResource;
class EntityShrinkContext;
class EntityShrinker;
class TaggedArgumentList;

extern const char g_entitySuffixText[9];
extern unsigned char g_minimapEntityNameLengthInitFlags;
extern unsigned int g_minimapEntityPrefixLength;
extern unsigned int g_minimapEntitySuffixLength;

#pragma pack(push, 2)
// Entity minimap generator owning color tables, resource trees, and rendering bitmaps.
class EntityShrinker
{
public:
    EntityShrinker();
    ~EntityShrinker();
    void DrawEntity(CMemoryDC* target, EntityResource* resource, bool includeFilteredImages);
    int ShrinkEntity(const char* entityFilename, const char* outputName);

    unsigned int blueExpansionTable[32];
    unsigned int greenExpansionTable[32];
    unsigned int redExpansionTable[32];
    unsigned int savedBitmapCount;
    stl::set<stl::string> entityNames;
    stl::set<stl::string> imageNames;
    TaggedArgumentList drawArguments;
    bool drawFlag;
    unsigned char drawPercent;
    unsigned int drawOption;
    CBitmap* colorBitmap;
    CBitmap* coverageBitmap;
    CBitmap* silhouetteBitmap;
    CBitmap* argbBitmap;
    CBitmap* zoomBitmaps[3];
};

// File traversal callback context referencing an entity shrinker.
class EntityShrinkContext
{
public:
    int ProcessEntityFile(stl::string filename);

    EntityShrinker* shrinker;
};

#pragma pack(push, 1)
// Normalizes an entity resource filename without storing state.
struct EntityNameNormalizer
{
    static stl::string Normalize(const char* filename);
    static stl::string __cdecl MakeMinimapEntityName(stl::string filename)
    {
        enum LengthInitialization
        {
            SuffixLengthInitialized = 1,
            PrefixLengthInitialized = 2
        };

        if (!(g_minimapEntityNameLengthInitFlags & SuffixLengthInitialized))
        {
            g_minimapEntityNameLengthInitFlags |= SuffixLengthInitialized;
            g_minimapEntitySuffixLength = strlen(g_entitySuffixText);
        }
        if (!(g_minimapEntityNameLengthInitFlags & PrefixLengthInitialized))
        {
            g_minimapEntityNameLengthInitFlags |= PrefixLengthInitialized;
            g_minimapEntityPrefixLength = strlen(kEmptyTextLiteral);
        }

        stl::string name = filename.substr(g_minimapEntityPrefixLength,
            filename.size() - g_minimapEntityPrefixLength - g_minimapEntitySuffixLength);
        for (stl::string::iterator character = name.begin(); character != name.end(); ++character)
        {
            if (*character == '/')
            {
                *character = '-';
            }
        }
        return stl::string(name);
    }
    static void StripSuffix(char* name, const char* suffix)
    {
        if (_stricmp(name + strlen(name) - strlen(suffix), suffix) == 0)
        {
            strcpy(name + strlen(name) - strlen(suffix), kEmptyTextLiteral);
        }
    }
};
#pragma pack(pop)
#pragma pack(pop)

unsigned int ShrinkEntities();
void BlendZoomMapIconMask(CBitmap* destination, int left, int top, int right, int bottom, int centerX, int centerY, CBitmap* mask, unsigned int color);
int ShrinkEntitiesInDirectoryTree(const char* directory, EntityShrinkContext* context);

extern const char g_entitySpaceASuffixText[11];
extern const char g_entityUnderscoreASuffixText[11];
extern const char g_entityUnderscoreWSuffixText[11];
extern const char g_entityUnderscoreAsSuffixText[12];
extern const char g_entitySpaceWSuffixText[11];
extern const char g_entitySpaceAsSuffixText[12];
extern unsigned char g_entityFileStringLengthInitFlags;
extern unsigned int g_entityFileSuffixLength;
extern unsigned int g_entityFileComparisonTextLength;
