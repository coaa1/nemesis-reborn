#pragma once
#include "stl/string.h"
#include "resource/IniConfiguration.h"
#include "resource/PersistStream.h"
#include "resource/Persistent.h"
#include "ui/Control.h"
#include "ui/Window.h"

class CUIControl;
class CUIDialog;
class CVXPersistStream;
class CWindow;
struct ControlDefinitionHandler;
class IniFile;
struct StyleEntry;
class TemplatePropertyReader;

#pragma pack(push, 2)
class SettingsReaderStorage : public CVXPersistent
{
public:
    virtual ~SettingsReaderStorage();
    virtual void Persist(CVXPersistStream* stream);

    stl::string text;
};

// A named window style mask.
struct StyleEntry
{

    const char* name;
    unsigned int mask;
};

// A control factory with its cleanup callback and style table.
struct ControlDefinitionHandler
{

    const char* name;
    const char* (__cdecl *create)(CWindow**, CWindow*, TemplatePropertyReader*);
    void (__cdecl *cleanup)(CUIControl*);
    const StyleEntry* styles;
};

// Database entry reader retaining an optional template entry and resource records.
class TemplatePropertyReader
{
public:
    TemplatePropertyReader(IniFile* source, const char* parameterSection, const char* templateSection);
    void ReleaseResources();
    const char* SelectEntry(const char* name);
    const char* SelectSection(const char* name);
    const char* ExpandPropertyText(char* buffer, int capacity);
    const char* EvaluateIntegerExpression(const char* text, unsigned int* result);
    const char* ReadString(const char* key, char* output, int capacity);
    TemplatePropertyReader(IniFile* source)
        : database(source), section(nullptr), parameterResource(0), resourceState(0), entry(nullptr),
          templateResource(0), templateEntry(0), handler(nullptr)
    {
    }

    IniFile* database;
    const char* section;
    IniFile* parameterResource;
    const char* resourceState;
    const char* entry;
    IniFile* templateResource;
    const char* templateEntry;
    const ControlDefinitionHandler* handler;
};
#pragma pack(pop)

int ReadUnsignedLongProperty(TemplatePropertyReader* reader, const char* name, unsigned long* result);
int ReadLongProperty(TemplatePropertyReader* reader, const char* name, long* result);
int ReadShortProperty(TemplatePropertyReader* reader, const char* name, short* result);
int ReadRgbColorProperty(TemplatePropertyReader* reader, const char* name, void* color);
int ReadPropertyId(TemplatePropertyReader* reader, const char* name, unsigned long* result);
const char* DispatchPropertyTypeHandler(CWindow** control, CUIDialog* parent, TemplatePropertyReader* reader, const ControlDefinitionHandler* handlers);
const char* ProcessPropertyEntries(CWindow* parent, TemplatePropertyReader* reader, const char* sectionName, void (*callback)(CWindow*, TemplatePropertyReader*, const char*), const ControlDefinitionHandler* handlers);

extern int g_propertyExpansionEncountered;
extern const char* g_lastLoggedPropertySection;
