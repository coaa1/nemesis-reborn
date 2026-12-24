#pragma once
#include "stl/hash_map.h"
#include "stl/string.h"
#include "stl/vector.h"
#include "resource/File.h"

class CFile;
struct ScriptBindingLoader;
class ScriptBindingRegistry;
class ScriptCompiler;
struct ScriptFunctionSignature;
class ScriptNameRegistry;
struct ScriptNameRegistryStorage;
class ScriptStack;

const char* RegisterLatentScriptFunction(ScriptBindingRegistry* registry, unsigned int callback, const char* name, int latentParameter, unsigned int returnType, unsigned int argumentCount, ...);
const char* RegisterScriptFunction(ScriptBindingRegistry* registry, unsigned int callback, const char* name, unsigned int returnType, unsigned int argumentCount, ...);

#pragma pack(push, 2)
// A native registration callback invoked with the binding registry.
struct ScriptBindingLoader
{

    int (*load)(ScriptBindingRegistry*);
};

// Owns binding signatures, type names, and per-key auxiliary entries.
struct ScriptNameRegistryStorage
{
    static stl::string FormatTypeName(ScriptNameRegistryStorage* registryData, unsigned int typeFlags);

    stl::hash_map<unsigned short, stl::string> signatures;
    stl::hash_map<unsigned short, stl::string> typeNames;
    stl::vector<unsigned int> auxiliaryEntries;
};

// Provisional wrapper owning script type names, binding signatures, and auxiliary storage.
class ScriptNameRegistry
{
public:
    void Clear();
    void RegisterTypeSignatures(unsigned int type, const char* name, unsigned int firstBindingId);
    void RegisterConversionSignature(unsigned int bindingId, unsigned int sourceType, unsigned int destinationType);
    void AssignScriptSignatureText(unsigned short key, const char* text);
    void FormatAndStoreFunctionSignature(unsigned int key, ScriptFunctionSignature* record);
    ScriptNameRegistry()
    {
        Initialize();
    }
    ~ScriptNameRegistry()
    {
        Clear();
    }
    ScriptNameRegistry* Initialize()
    {
        const unsigned int bindingKeyCount = 65536;
        registryData = new ScriptNameRegistryStorage;
        registryData->auxiliaryEntries.resize(bindingKeyCount, 0u);
        return this;
    }
    void Initialize(ScriptNameRegistryStorage* storage)
    {
        registryData = storage;
    }

    ScriptNameRegistryStorage* registryData;
};

// Packed native script binding registry containing callback slots, count, names, and metadata pointers.
class ScriptBindingRegistry
{
public:
    void RegisterBuiltinHandlers();
    const char* Initialize(ScriptBindingLoader* loaders, unsigned int loaderCount, CFile* compilationOutput);
    void Shutdown();
    const char* RegisterType(const char* name, unsigned int typeId, unsigned short valueSize, unsigned int constructorCallback, unsigned int referenceConversionCallback, unsigned int destructorCallback, unsigned int auxiliaryCallback, unsigned int reservedCallback);
    int SetTypeImportExportCallbacks(unsigned int typeIndex, int (*importCallback)(unsigned char**, unsigned char**), int (*exportCallback)(const void*, void*));
    int SetTypeRelatedTypeIndex(unsigned int typeIndex, unsigned short relatedTypeIndex);
    const char* RegisterTypeCallback(unsigned int typeId, unsigned int key, unsigned int callback, unsigned int flags);
    const char* RegisterBuiltinConversions(unsigned int intConversion, unsigned int floatConversion, unsigned int stringConversion, unsigned int boolConversion);
    const char* RegisterPointerLifecycle(unsigned int constructor, unsigned int destructor);
    const char* RegisterOperatorSyntax(const char* name, int precedence, int operandForm, int associativity);
    const char* RegisterFunctionFromSignature(unsigned int callback, const char* name, const unsigned char* signature);
    void RegisterLatentFunctionFromSignature(unsigned int callback, const char* name, unsigned int latentParameter, const unsigned char* signature);
    const char* RegisterConstant(const char* name, unsigned int value);
    const char* DumpFunctionsToXml(const char* filename);
    void SetScriptBindingByteForKey(unsigned int key, unsigned char byteToStore);
    const char* RegisterFunctionFromSignature(int (*callback)(ScriptStack&), const char* name, const char* signature)
    {
        return RegisterFunctionFromSignature(
            reinterpret_cast<unsigned int>(callback), name, reinterpret_cast<const unsigned char*>(signature));
    }
    void RegisterLatentFunctionFromSignature(
        int (*callback)(ScriptStack&), const char* name, unsigned int latentParameter, const char* signature)
    {
        RegisterLatentFunctionFromSignature(
            reinterpret_cast<unsigned int>(callback), name, latentParameter,
            reinterpret_cast<const unsigned char*>(signature));
    }
    template<class... ArgumentTypes>
    const char* RegisterFunction(int (*callback)(ScriptStack&), const char* name, unsigned int returnType,
        unsigned int argumentCount, ArgumentTypes... argumentTypes)
    {
        return RegisterScriptFunction(this, reinterpret_cast<unsigned int>(callback), name, returnType,
            argumentCount, argumentTypes...);
    }
    template<class... ArgumentTypes>
    const char* RegisterLatentFunction(int (*callback)(ScriptStack&), const char* name, int latentParameter,
                                       unsigned int returnType, unsigned int argumentCount, ArgumentTypes... argumentTypes)
    {
        return RegisterLatentScriptFunction(this, reinterpret_cast<unsigned int>(callback), name, latentParameter,
                                           returnType, argumentCount, argumentTypes...);
    }
    int SetTypeImportExportCallbacks(unsigned int typeIndex, void* importCallback, void* exportCallback)
    {
        return SetTypeImportExportCallbacks(typeIndex,
            reinterpret_cast<int (*)(unsigned char**, unsigned char**)>(importCallback),
            reinterpret_cast<int (*)(const void*, void*)>(exportCallback));
    }

    unsigned int nativeBindings[4096];
    unsigned int versionChecksum;
    unsigned short bindingCount;
    stl::hash_map<unsigned int, unsigned char>* bindingBytes;
    ScriptNameRegistry* bindingNames;
    ScriptCompiler* metadata;
};

// Named thirty-two-bit value registered in script metadata.
struct ScriptConstant
{

    char name[40];
    unsigned int value;
};

// Packed type-associated binding containing a key, native binding index, and flags.
struct ScriptTypeBinding
{

    unsigned short key;
    unsigned short bindingIndex;
    unsigned short flags;
};

// A named integer constant and its value.
struct ScriptConstantDefinition
{

    char name[40];
    unsigned int value;
};

// Stores formatted binding signatures and registered type names.
struct ScriptNameRegistryData
{

    stl::hash_map<unsigned short, stl::string> signatures;
    stl::hash_map<unsigned short, stl::string> typeNames;
};
#pragma pack(pop)

void InitializeGlobalScriptBindingRegistry();

extern const char* g_outOfMemoryError;
extern const char* g_errorHandleReallocationFailed;
extern const char kAsteriskOperatorText[2];
extern const char kXmlDeclarationText[22];
extern const char kListSeparator[3];
extern const char kEnabledDigitText[2];
extern const char kSpaceSeparatorText[2];
extern const char kScriptReturnKeyword[7];
extern const char kClosingParenthesisToken[2];
extern const char kOpeningBraceToken[2];
extern const char kSemicolonToken[2];
extern const char* const kCompilerMissingAssignmentText;
extern const char kMissingAssignmentDiagnostic[38];
extern const char kScriptForKeyword[4];
extern const char kScriptContinueKeyword[9];
extern const char kScriptBreakKeyword[6];
extern const char kScriptFalseKeyword[6];
extern const char kScriptDoKeyword[3];
extern const char kScriptWhileKeyword[6];
extern const char kScriptElseKeyword[5];
extern const char kScriptThenKeyword[5];
extern const char kScriptIfKeyword[3];
extern const char kOpeningParenthesisText[2];
extern const char kScriptDocumentationStylesheetText[51];
extern const char kPersistenceSuffix[10];
extern const char kBooleanConversionSuffix[9];
extern const char kTildeSignaturePrefix[2];
extern const char kReferenceArgumentSuffix[3];
extern const char kEmptyArgumentListText[3];
extern const char kConversionArrowText[5];
extern unsigned int g_scriptRegistryResetWord;
extern unsigned short g_scriptBindingCount;
extern void* g_scriptRegistryKeyedByteTable;
extern unsigned int g_scriptRegistryTrailingResetWord;
