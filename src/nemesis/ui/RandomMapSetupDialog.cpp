#include "ui/RandomMapSetupDialog.h"

#include "editor/ConversationEditor.h"
#include "editor/RandomMapDialog.h"
#include "game/ScriptAI.h"
#include "game/ScriptEnvironment.h"
#include "platform/DirectoryEnumerator.h"
#include "ui/ComboBox.h"
#include "ui/List.h"
#include "ui/MultiplayerLobby.h"
#include "ui/ScriptInterface.h"
#include "ui/Window.h"
#include "world/RandomMapGenerator.h"
#include "world/RandomMapTemplate.h"

#include "stl/algorithm.h"
#include "stl/string.h"
#include "stl/vector.h"

namespace
{
constexpr unsigned int kRandomMapDialogShowFlags = 0x402;
const unsigned int TemplatePathsInitialized = 1;
const unsigned int DirectoryAttribute = 0x10;

void NormalizeRandomMapFilename(char* filename)
{
    char* character = filename;
    while (isdigit(*character) || *character == ' ')
    {
        ++character;
    }
    if (!*character)
    {
        return;
    }
    for (++character; ; ++character)
    {
        *character = static_cast<char>(tolower(*character));
        if (!*character)
        {
            break;
        }
    }
}

bool HasRandomMapSuffix(const stl::string& path, const char* suffix)
{
    return stricmp(path.c_str() + path.size() - strlen(suffix), suffix) == 0;
}
}

void ShowRandomMapSetupDialog()
{
    if (!g_randomMapSetupDialog)
    {
        g_randomMapSetupDialog = new EditorRandomMapDialog;
        g_randomMapSetupDialog->Initialize();
    }

    static_cast<CDesktop*>(g_uiRootWindow)->SetModalWindow(g_randomMapSetupDialog);
    g_uiRootWindow->BringChildToFront(g_randomMapSetupDialog, 1);
    g_randomMapSetupDialog->ModifyFlags(kRandomMapDialogShowFlags, 0, 1);
}

void DestroyRandomMapSetupDialog()
{
    if (g_randomMapSetupDialog)
    {
        delete g_randomMapSetupDialog;
        g_randomMapSetupDialog = nullptr;
    }
}

// Compiler gap: not proven equal to the original (the default std::map constructor VC6 inlines for sizes[path][size] copies its empty std::less member from an unwritten byte of the saved ECX slot, so that indeterminate byte travels through the inserted node's map header and differs from the rebuilt's own leftover). The game runs the original machine code for this function.
void PopulateRandomMapTemplateList(CVXUIPlayerComboBox* control, stl::vector<stl::string>* output,
    int sizeIndex, unsigned char excludeEmpty)
{
    if (!(g_randomMapTemplatePathsInitializationFlags & TemplatePathsInitialized))
    {
        g_randomMapTemplatePathsInitializationFlags |= TemplatePathsInitialized;
        new (&g_randomMapTemplatePathStrings) stl::vector<stl::string>();
        atexit(DestroyRandomMapTemplatePaths);
    }

    const char* folder = g_gameplayConfiguration->GetString("RandomMap", "TemplatesFolder");
    if (!g_randomMapTemplatesEnumerated)
    {
        DialogFileSearch search;
        if (g_findFirst(&search, "data/RandomMap") == nullptr)
        {
            do
            {
                char filename[512];
                strcpy(filename, search.filename);
                NormalizeRandomMapFilename(filename);
                if (search.attributes & DirectoryAttribute)
                {
                    continue;
                }

                const char* extension = strchr(filename, '.');
                if (!extension || stricmp(extension + 1, "rm.xml") != 0)
                {
                    continue;
                }

                stl::string path = folder;
                path += kDirectorySlashSuffix;
                path += filename;
                if (g_randomMapTemplateMetadata.LoadXml(path.c_str()) != nullptr)
                {
                    continue;
                }

                strcpy(g_randomMapTemplatePaths[g_randomMapTemplateCount], path.c_str());
                strcpy(g_randomMapTemplateDisplayNames[g_randomMapTemplateCount],
                    g_randomMapTemplateMetadata.displayName.c_str());
                g_randomMapTemplatePathStrings.push_back(path);
                ++g_randomMapTemplateCount;
            } while (g_findNext(&search) == nullptr);
        }

        g_randomMapTemplateDisplayNames[g_randomMapTemplateCount][0] = 0;
        g_randomMapTemplatePaths[g_randomMapTemplateCount][0] = 0;
        g_randomMapTemplatesEnumerated = 1;
        for (int index = 0; g_randomMapTemplateDisplayNames[index][0]; ++index)
        {
            g_gameLocalization->TranslateInPlace(g_randomMapTemplateDisplayNames[index], 128, kEmptyTextLiteral);
        }
    }

    const char sizeNames[8][64] = { "small", "medium", "large" };
    CUISList* list = control->listControl;
    list->RemoveItems(0, list->itemCount, 1);
    unsigned int selectedIndex = 0;
    for (int index = 0; g_randomMapTemplateDisplayNames[index][0]; ++index)
    {
        const stl::string& path = g_randomMapTemplatePathStrings[index];
        if (excludeEmpty && HasRandomMapSuffix(path, kEmptyRandomMapTemplateFilename))
        {
            continue;
        }
        if (HasRandomMapSuffix(path, kContinentRandomMapTemplateFilename))
        {
            selectedIndex = index;
        }

        bool available;
        {
            stl::string size = sizeNames[sizeIndex];
            available = static_cast<int>(g_randomMapTemplateMetadata.sizes[path][size]) > 0;
        }
        if (available)
        {
            list = control->listControl;
            list->InsertItem(g_randomMapTemplateDisplayNames[index], nullptr,
                reinterpret_cast<unsigned int>(g_randomMapTemplatePaths[index]), 0, list->itemCount, 1);
        }
    }

    output->clear();
    output->resize(g_randomMapTemplatePathStrings.size());
    stl::copy(g_randomMapTemplatePathStrings.begin(), g_randomMapTemplatePathStrings.end(), output->begin());
    control->SetSelectedIndex(selectedIndex, 1);
}

void DestroyRandomMapTemplatePaths()
{
    g_randomMapTemplatePathStrings.~vector();
}
