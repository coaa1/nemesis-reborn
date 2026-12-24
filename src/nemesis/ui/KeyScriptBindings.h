#pragma once
#include "stl/map.h"
#include "stl/string.h"

struct XmlElement;

void InitializeKeyScriptBindings();
void DestroyKeyScriptBindings();
const char* ParseScriptConfigurationElement(unsigned int context, XmlElement* node, int enabled);
void LoadScriptConfiguration(const char* filename);
void ExecuteKeyBoundScript(unsigned short key);

extern stl::map<unsigned short, stl::string> g_keyScriptBindings;
extern unsigned int g_keyScriptBindingCount;
extern unsigned char g_initializedTreeAllocatorTag;
