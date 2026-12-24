#pragma once
#include "stl/string.h"
#include "stl/vector.h"

class CVXUIPlayerComboBox;
class EditorRandomMapDialog;

void ShowRandomMapSetupDialog();
void DestroyRandomMapSetupDialog();
void PopulateRandomMapTemplateList(CVXUIPlayerComboBox* control, stl::vector<stl::string>* output, int sizeIndex, unsigned char excludeEmpty);
void DestroyRandomMapTemplatePaths();

extern const char kEmptyRandomMapTemplateFilename[];
extern char g_randomMapPlayerTypeLabels[][64];
extern char g_randomMapSeasonLabels[][64];
extern char g_randomMapSizeLabels[][64];
extern const char* g_randomMapPlayerCountLabels[];
extern const int kRandomMapSizeChoices[];
extern const char kContinentRandomMapTemplateFilename[];
extern unsigned char g_randomMapSetupLabelsTranslated;
extern EditorRandomMapDialog* g_randomMapSetupDialog;
extern unsigned char g_randomMapTemplatePathsInitializationFlags;
extern char g_randomMapTemplatePaths[128][128];
extern stl::vector<stl::string> g_randomMapTemplatePathStrings;
extern stl::string* g_randomMapTemplatePathsEnd;
extern stl::string* g_randomMapTemplatePathsAllocationEnd;
extern char g_randomMapTemplateDisplayNames[128][128];
extern unsigned char g_randomMapTemplatesEnumerated;
extern int g_randomMapTemplateCount;
