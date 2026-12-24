#include "engine/ScriptRegistry.h"

#include "base/Algorithms.h"
#include "base/Memory.h"
#include "base/Strings.h"
#include "base/TextBuffer.h"
#include "base/TextLexer.h"
#include "editor/ConversationEditor.h"
#include "editor/DialogEditor.h"
#include "engine/ScriptBuiltins.h"
#include "engine/ScriptCompiler.h"
#include "engine/ScriptInterpreter.h"
#include "game/ScriptExecution.h"
#include "resource/File.h"
#include "resource/HPFileSystem.h"
#include "resource/IndexedHandlePool.h"
#include "resource/NativeFile.h"
#include "resource/PersistStream.h"
#include "resource/XmlParser.h"
#include "world/MapFileCodec.h"
#include "world/RandomMapGenerator.h"
#include "world/SmartPathfinderBuilder.h"

#include "stl/algorithm.h"
#include "stl/hash_map.h"
#include "stl/string.h"

namespace
{
template<class Callback>
static unsigned int ScriptCallbackKey(Callback callback)
{
    return reinterpret_cast<unsigned int>(callback);
}

enum BuiltinBindingByte
{
    PopBooleanBinding = 0x40,
    IntegerToBooleanBinding = 0x41,
    PushZeroBinding = 0x42,
    PushIntegerBinding = 0x43,
    PushObjectReferenceBinding = 0x44
};

enum
{
    kMaximumRegisteredType = 0x40,
    kBindingsPerType = 5,
    kReferenceConversionBinding = 1,
    kDestructorBinding = 2,
    kAuxiliaryBinding = 3,
    kReservedBinding = 4
};

enum
{
    ReferenceTypeFlag = 0x100,
    TypeIndexMask = 0xfeff,
    ReservedBindingCount = 320,
    TypeTableCapacity = 256,
    TokenBufferSize = 1024,
    BindingByteBucketCount = 100
};

const unsigned int kNativeBindingCapacity = 4096;
const unsigned int kReservedNativeBindings = 320;
const unsigned int kTypeIndexMask = 0xffff;
const unsigned int kTypeNameMask = 0xfeff;
const unsigned int kMaximumFunctionNameLength = 39;
const unsigned short kMaximumFunctionArguments = 16;
const int kFunctionAllocationIncrement = 10;

bool GrowScriptFunctionStorage(ScriptCompiler& compiler)
{
    if (compiler.functionCount % kFunctionAllocationIncrement != 0)
    {
        return true;
    }

    const unsigned int bytes = (static_cast<unsigned int>(compiler.functionCount) +
        kFunctionAllocationIncrement) * sizeof(ScriptFunctionSignature);
    void* allocation;
    if (compiler.functions)
    {
        allocation = GetMemoryPool()->Reallocate(compiler.functions, bytes);
    }
    else
    {
        allocation = GetMemoryPool()->Allocate(bytes);
    }

    if (allocation)
    {
        compiler.functions = static_cast<ScriptFunctionSignature*>(allocation);
    }
    else if (g_errorHandleReallocationFailed)
    {
        return false;
    }
    return true;
}

constexpr unsigned int NativeBindingCapacity = 4096;
constexpr unsigned int TypeConversionCapacity = 16;
constexpr int MetadataGrowth = 10;
constexpr unsigned short IntegerScriptType = 1;
constexpr unsigned short FloatScriptType = 3;
constexpr unsigned short StringScriptType = 11;
constexpr unsigned short BooleanScriptType = 7;
constexpr unsigned short UnspecifiedScriptType = 0x101;
constexpr unsigned short UnspecifiedParameterCount = 0xffff;

template <class Record>
bool GrowMetadataRecords(Record*& records, unsigned int count)
{
    const unsigned int bytes = (count + MetadataGrowth) * sizeof(Record);
    void* allocation = records
        ? GetMemoryPool()->Reallocate(records, bytes)
        : GetMemoryPool()->Allocate(bytes);
    if (allocation)
    {
        records = static_cast<Record*>(allocation);
        return true;
    }
    return !g_errorHandleReallocationFailed;
}

enum
{
    kScriptPointerTypeFlag = 0x100,
    kScriptBindingKeyCount = 65536,
    kScriptDocumentationFileMode = 15
};

const char* ScriptBindingTypeName(const ScriptTypeDefinition* types, unsigned int type)
{
    const char* name = types[type & ~kScriptPointerTypeFlag].name;
    return *name ? name : "void";
}

struct ScriptRegistryXmlWriter
{
    CFile* file;
    const char*& error;
    char buffer[2048];

    ScriptRegistryXmlWriter(CFile* output, const char*& status) : file(output), error(status)
    {
    }

    ~ScriptRegistryXmlWriter()
    {
        delete file;
    }

    bool WriteText(const char* text)
    {
        error = file->Write(text, strlen(text), 0);
        return error == 0;
    }

    bool Indent(unsigned int depth)
    {
        if (depth == 0)
            return true;
        stl::fill_n(buffer, depth, '\t');
        error = file->Write(buffer, depth, 0);
        return error == 0;
    }

    bool WriteTag(const char* format, const char* name, unsigned int depth)
    {
        if (!Indent(depth))
            return false;
        int length = sprintf(buffer, format, name);
        error = file->Write(buffer, length, 0);
        return error == 0;
    }

    bool WriteAttribute(const char* name, const char* value, unsigned int depth)
    {
        if (!WriteText("\r\n") || !Indent(depth))
            return false;
        sprintf(buffer, "%s", value);
        sprintf(buffer, "%s=\"%s\"", name, EscapeXmlText(buffer).c_str());
        return WriteText(buffer);
    }
};

enum ScriptTypeFlags
{
    ScriptTypeIndexMask = 0xfeff,
    ScriptTypeReferenceBit = 0x100
};

// Every script type owns a run of consecutive bindings, in this order.
enum
{
    DefaultConstructorBinding = 0,
    CopyConstructorBinding = 1,
    DestructorBinding = 2,
    BooleanConversionBinding = 3,
    PersistenceBinding = 4
};

stl::string QualifiedTypeName(ScriptNameRegistryStorage* registryData, unsigned int typeFlags)
{
    stl::string typeName;
    typeName = registryData->typeNames[static_cast<unsigned short>(typeFlags & ScriptTypeIndexMask)];
    if (typeFlags & ScriptTypeReferenceBit)
        typeName += kAsteriskOperatorText;
    // A copy holds no spare capacity from the appending.
    return stl::string(typeName);
}
}

void ScriptBindingRegistry::RegisterBuiltinHandlers()
{
    SetScriptBindingByteForKey(ScriptCallbackKey(&Script_PopBool), PopBooleanBinding);
    SetScriptBindingByteForKey(ScriptCallbackKey(&Script_PopIntAsBool), IntegerToBooleanBinding);
    SetScriptBindingByteForKey(ScriptCallbackKey(&ScriptVM_PushObjectReference), PushObjectReferenceBinding);
    SetScriptBindingByteForKey(ScriptCallbackKey(&Script_PushInt), PushIntegerBinding);
    SetScriptBindingByteForKey(ScriptCallbackKey(&Script_PushIntZero), PushZeroBinding);
}

const char* ScriptBindingRegistry::Initialize(
    ScriptBindingLoader* loaders, unsigned int loaderCount, CFile* compilationOutput)
{
    const unsigned int initialBindingCount = 0x140;
    const unsigned int initialTypeCapacity = 256;
    const unsigned int initialBucketCount = 100;
    const unsigned int tokenStorageBytes = 1024;

    delete metadata;
    metadata = 0;
    delete bindingNames;
    bindingNames = 0;
    delete bindingBytes;
    bindingBytes = 0;

    metadata = new ScriptCompiler;
    bindingNames = new ScriptNameRegistry;
    bindingBytes = new stl::hash_map<unsigned int, unsigned char>(initialBucketCount);
    bindingCount = initialBindingCount;
    versionChecksum = 0;
    if (!metadata)
        return g_outOfMemoryError;

    metadata->status = 0;
    metadata->typeCount = initialTypeCapacity;
    metadata->types = static_cast<ScriptTypeDefinition*>(
        GetMemoryPool()->Allocate(metadata->typeCount * sizeof(ScriptTypeDefinition)));
    if (!metadata->types)
        return g_outOfMemoryError;

    memset(metadata->types, 0, metadata->typeCount * sizeof(ScriptTypeDefinition));
    metadata->expressionMode = 0;
    versionChecksum += RegisterBuiltinScriptBindings(this);
    if (metadata->status)
        return metadata->status;

    for (unsigned int loaderIndex = 0; loaderIndex < loaderCount; ++loaderIndex)
        versionChecksum += loaders[loaderIndex].load(this);

    BubbleSort(metadata->operators, sizeof(ScriptOperatorDefinition), metadata->operatorCount, CompareStringsUnsigned);
    ReportScriptError();
    if (metadata->status)
        return metadata->status;

    metadata->BuildTokenTable();
    if (metadata->status)
        return metadata->status;

    metadata->currentToken = static_cast<LexerIdentifierToken*>(GetMemoryPool()->Allocate(tokenStorageBytes));
    if (!metadata->currentToken)
    {
        metadata->status = g_outOfMemoryError;
        return g_outOfMemoryError;
    }

    g_scriptCompilationOutput = compilationOutput;
    RegisterBuiltinHandlers();
    return 0;
}

void ScriptBindingRegistry::Shutdown()
{
    delete g_scriptCompilationOutput;
    g_scriptCompilationOutput = nullptr;

    delete metadata;
    metadata = nullptr;
    delete bindingNames;
    delete bindingBytes;
}

const char* ScriptBindingRegistry::RegisterType(const char* name, unsigned int typeId,
    unsigned short valueSize, unsigned int constructorCallback, unsigned int referenceConversionCallback,
    unsigned int destructorCallback, unsigned int auxiliaryCallback, unsigned int reservedCallback)
{
    const unsigned int typeIndex = static_cast<unsigned short>(typeId);
    int hasAsterisk = static_cast<int>(typeId);
    if (typeIndex == 0 || typeIndex > metadata->typeCount - 1u ||
        typeIndex > kMaximumRegisteredType || !IsValidScriptIdentifier(name) ||
        metadata->FindType(name, &hasAsterisk))
    {
        return g_invalidCompressionArgumentError;
    }

    const unsigned int firstBinding = typeId * kBindingsPerType;
    bindingNames->RegisterTypeSignatures(typeId, name, firstBinding);
    ScriptTypeDefinition& type = metadata->types[typeIndex];
    CopyString(type.name, name);
    type.valueSize = valueSize;
    type.typeId = static_cast<unsigned short>(typeId);
    type.defaultConstructor = constructorCallback ? static_cast<unsigned short>(firstBinding) : 0;
    type.referenceConversion = referenceConversionCallback
        ? static_cast<unsigned short>(firstBinding + kReferenceConversionBinding) : 0;
    type.destructor = destructorCallback ? static_cast<unsigned short>(firstBinding + kDestructorBinding) : 0;
    type.auxiliaryCallback = auxiliaryCallback ? static_cast<unsigned short>(firstBinding + kAuxiliaryBinding) : 0;
    type.encode = 0;
    type.decode = 0;
    nativeBindings[static_cast<unsigned short>(firstBinding)] = constructorCallback;
    nativeBindings[static_cast<unsigned short>(firstBinding + kReferenceConversionBinding)] = referenceConversionCallback;
    nativeBindings[static_cast<unsigned short>(firstBinding + kDestructorBinding)] = destructorCallback;
    nativeBindings[static_cast<unsigned short>(firstBinding + kAuxiliaryBinding)] = auxiliaryCallback;
    nativeBindings[static_cast<unsigned short>(firstBinding + kReservedBinding)] = reservedCallback;
    return 0;
}

int ScriptBindingRegistry::SetTypeImportExportCallbacks(
    unsigned int typeIndex,
    int (*importCallback)(unsigned char**, unsigned char**),
    int (*exportCallback)(const void*, void*))
{
    ScriptTypeDefinition& type = metadata->types[static_cast<unsigned short>(typeIndex)];
    type.encode = importCallback;
    type.decode = exportCallback;
    return 0;
}

int ScriptBindingRegistry::SetTypeRelatedTypeIndex(unsigned int typeIndex, unsigned short relatedTypeIndex)
{
    metadata->types[typeIndex & kTypeIndexMask].nextCompatibleType = relatedTypeIndex;
    return 0;
}

const char* ScriptBindingRegistry::RegisterTypeCallback(
    unsigned int typeId, unsigned int key, unsigned int callback, unsigned int flags)
{
    if (bindingCount == NativeBindingCapacity)
        return g_variantSelectionError;

    const unsigned short typeIndex = static_cast<unsigned short>(typeId);
    ScriptTypeDefinition& type = metadata->types[typeIndex];
    if (!type.name[0])
        return g_invalidCompressionArgumentError;

    const unsigned int conversionIndex = type.conversionCount;
    if (conversionIndex == TypeConversionCapacity)
        return g_variantSelectionError;

    type.conversions[conversionIndex].destinationType = static_cast<unsigned short>(key);
    metadata->types[typeIndex].conversions[conversionIndex].cost = static_cast<unsigned short>(flags);
    metadata->types[typeIndex].conversions[conversionIndex].flags = bindingCount;
    ++metadata->types[typeIndex].conversionCount;

    bindingNames->RegisterConversionSignature(bindingCount, typeId, key);
    nativeBindings[bindingCount] = callback;
    ++bindingCount;
    return nullptr;
}

const char* ScriptBindingRegistry::RegisterBuiltinConversions(
    unsigned int intConversion, unsigned int floatConversion,
    unsigned int stringConversion, unsigned int boolConversion)
{
    if (bindingCount + 4 > NativeBindingCapacity)
    {
        metadata->status = g_variantSelectionError;
        return g_variantSelectionError;
    }

    metadata->integerLiteral.type = IntegerScriptType;
    metadata->integerLiteral.operationId = bindingCount;
    bindingNames->AssignScriptSignatureText(bindingCount, "int()");
    nativeBindings[bindingCount] = intConversion;
    ++bindingCount;

    metadata->realLiteral.type = FloatScriptType;
    metadata->realLiteral.operationId = bindingCount;
    bindingNames->AssignScriptSignatureText(bindingCount, "float()");
    nativeBindings[bindingCount] = floatConversion;
    ++bindingCount;

    metadata->stringLiteral.type = StringScriptType;
    metadata->stringLiteral.operationId = bindingCount;
    bindingNames->AssignScriptSignatureText(bindingCount, "str()");
    nativeBindings[bindingCount] = stringConversion;
    ++bindingCount;

    metadata->booleanLiteral.type = BooleanScriptType;
    metadata->booleanLiteral.operationId = bindingCount;
    bindingNames->AssignScriptSignatureText(bindingCount, "bool()");
    nativeBindings[bindingCount] = boolConversion;
    ++bindingCount;
    return nullptr;
}

const char* ScriptBindingRegistry::RegisterPointerLifecycle(unsigned int constructor, unsigned int destructor)
{
    if (bindingCount + 2 > NativeBindingCapacity)
    {
        metadata->status = g_variantSelectionError;
        return g_variantSelectionError;
    }

    metadata->pointerReferenceType = bindingCount;
    bindingNames->AssignScriptSignatureText(bindingCount, "ptr()");
    nativeBindings[bindingCount] = constructor;
    ++bindingCount;

    metadata->valueReferenceType = bindingCount;
    bindingNames->AssignScriptSignatureText(bindingCount, "~ptr()");
    nativeBindings[bindingCount] = destructor;
    ++bindingCount;
    return nullptr;
}

const char* ScriptBindingRegistry::RegisterOperatorSyntax(
    const char* name, int precedence, int operandForm, int associativity)
{
    if (static_cast<unsigned int>(StringLength(name)) >= sizeof(metadata->operators[0].name))
        return g_invalidCompressionArgumentError;
    if (metadata->operatorCount == sizeof(metadata->operators) / sizeof(metadata->operators[0]))
        return g_variantSelectionError;

    metadata->operators[metadata->operatorCount].Initialize(name, precedence, operandForm, associativity);
    ++metadata->operatorCount;

    const unsigned char storedPrecedence = static_cast<unsigned char>(precedence);
    if (metadata->expressionMode < storedPrecedence)
        metadata->expressionMode = storedPrecedence;
    return 0;
}

const char* RegisterScriptFunction(ScriptBindingRegistry* registry, unsigned int callback,
    const char* name, unsigned int returnType, unsigned int argumentCount, ...)
{
    if (registry->bindingCount == kNativeBindingCapacity)
    {
        return g_variantSelectionError;
    }
    if (StringLength(name) > kMaximumFunctionNameLength)
    {
        return g_invalidCompressionArgumentError;
    }
    const unsigned short count = static_cast<unsigned short>(argumentCount);
    const unsigned short storedReturnType = static_cast<unsigned short>(returnType);
    if (count > kMaximumFunctionArguments)
    {
        return g_invalidCompressionArgumentError;
    }
    if (storedReturnType != 0 &&
        !registry->metadata->types[storedReturnType & kTypeNameMask].name[0])
    {
        return g_invalidCompressionArgumentError;
    }
    if (!GrowScriptFunctionStorage(*registry->metadata))
    {
        return g_outOfMemoryError;
    }

    ScriptCompiler& compiler = *registry->metadata;
    ScriptFunctionSignature& function = compiler.functions[compiler.functionCount++];
    CopyString(function.name, name);
    function.returnType = storedReturnType;
    function.argumentCount = count;
    function.functionId = registry->bindingCount;
    function.hasExtraStackAdjustment = 0;
    function.extraStackAdjustment = 0;
    va_list arguments;
    va_start(arguments, argumentCount);
    for (unsigned int index = 0; index < count; ++index)
    {
        function.argumentTypes[index] = static_cast<unsigned short>(va_arg(arguments, unsigned int));
    }
    va_end(arguments);
    function.stackAdjustment = registry->metadata->CalculateCallStackAdjustment(&function);
    registry->bindingNames->FormatAndStoreFunctionSignature(registry->bindingCount, &function);
    registry->nativeBindings[registry->bindingCount] = callback;
    ++registry->bindingCount;
    return 0;
}

const char* ScriptBindingRegistry::RegisterFunctionFromSignature(
    unsigned int callback, const char* name, const unsigned char* signature)
{
    ScriptParameterSignature parsed;
    parsed.flags = UnspecifiedScriptType;
    parsed.type = UnspecifiedParameterCount;
    for (ScriptParameterEntry& parameter : parsed.entries)
        parameter.flags = UnspecifiedScriptType;

    if (!metadata->ParseParameterSignature(&parsed, reinterpret_cast<const char*>(signature)))
        return g_invalidCompressionArgumentError;
    if (static_cast<unsigned int>(StringLength(name)) >= sizeof(ScriptFunctionSignature::name))
        return g_invalidCompressionArgumentError;

    ScriptCompiler* compiler = metadata;
    const int count = compiler->functionCount;
    if (count % MetadataGrowth == 0 && !GrowMetadataRecords(compiler->functions, count))
        return g_outOfMemoryError;

    compiler = metadata;
    const int functionIndex = compiler->functionCount++;
    ScriptFunctionSignature& function = compiler->functions[functionIndex];
    CopyString(function.name, name);
    function.returnType = parsed.flags;
    function.argumentCount = parsed.type;
    function.functionId = bindingCount;
    function.hasExtraStackAdjustment = 0;
    function.extraStackAdjustment = 0;
    for (unsigned short parameterIndex = 0; parameterIndex < parsed.type; ++parameterIndex)
        function.argumentTypes[parameterIndex] = parsed.entries[parameterIndex].flags;

    function.stackAdjustment = metadata->CalculateCallStackAdjustment(&function);
    bindingNames->FormatAndStoreFunctionSignature(bindingCount, &function);
    nativeBindings[bindingCount] = callback;
    ++bindingCount;
    return nullptr;
}

const char* RegisterLatentScriptFunction(ScriptBindingRegistry* registry, unsigned int callback,
    const char* name, int latentParameter, unsigned int returnType, unsigned int argumentCount, ...)
{
    if (registry->bindingCount == kNativeBindingCapacity)
    {
        return g_variantSelectionError;
    }
    if (StringLength(name) > kMaximumFunctionNameLength)
    {
        return g_invalidCompressionArgumentError;
    }
    const unsigned short count = static_cast<unsigned short>(argumentCount);
    const unsigned short storedReturnType = static_cast<unsigned short>(returnType);
    if (count > kMaximumFunctionArguments)
    {
        return g_invalidCompressionArgumentError;
    }
    if (storedReturnType != 0 &&
        !registry->metadata->types[storedReturnType & kTypeNameMask].name[0])
    {
        return g_invalidCompressionArgumentError;
    }
    if (!GrowScriptFunctionStorage(*registry->metadata))
    {
        return g_outOfMemoryError;
    }

    ScriptCompiler& compiler = *registry->metadata;
    ScriptFunctionSignature& function = compiler.functions[compiler.functionCount++];
    CopyString(function.name, name);
    function.returnType = storedReturnType;
    function.argumentCount = count;
    function.functionId = registry->bindingCount;
    function.hasExtraStackAdjustment = 1;
    function.extraStackAdjustment = static_cast<unsigned short>(static_cast<unsigned int>(latentParameter) + 1);
    va_list arguments;
    va_start(arguments, argumentCount);
    for (unsigned int index = 0; index < count; ++index)
    {
        function.argumentTypes[index] = static_cast<unsigned short>(va_arg(arguments, unsigned int));
    }
    va_end(arguments);
    function.stackAdjustment = registry->metadata->CalculateCallStackAdjustment(&function);
    registry->bindingNames->FormatAndStoreFunctionSignature(registry->bindingCount, &function);
    registry->nativeBindings[registry->bindingCount] = callback;
    ++registry->bindingCount;
    return 0;
}

void ScriptBindingRegistry::RegisterLatentFunctionFromSignature(
    unsigned int callback, const char* name, unsigned int latentParameter, const unsigned char* signature)
{
    RegisterFunctionFromSignature(callback, name, signature);
    metadata->functions[metadata->functionCount - 1].hasExtraStackAdjustment = 1;
    metadata->functions[metadata->functionCount - 1].extraStackAdjustment =
        static_cast<unsigned short>(latentParameter + 1);
}

const char* ScriptBindingRegistry::RegisterConstant(const char* name, unsigned int value)
{
    if (static_cast<unsigned int>(StringLength(name)) >= sizeof(ScriptConstantDefinition::name))
        return g_invalidCompressionArgumentError;

    ScriptCompiler* compiler = metadata;
    const int count = compiler->constantCount;
    if (count % MetadataGrowth == 0 && !GrowMetadataRecords(compiler->constantDefinitions, count))
        return g_outOfMemoryError;

    ScriptConstantDefinition& constant = metadata->constantDefinitions[metadata->constantCount];
    stl::copy(name, name + strlen(name) + 1, constant.name);
    metadata->constantDefinitions[metadata->constantCount].value = value;
    ++metadata->constantCount;
    return nullptr;
}

const char* ScriptBindingRegistry::DumpFunctionsToXml(const char* filename)
{
    const char* error = 0;
    ScriptRegistryXmlWriter writer(g_openFile(filename, kScriptDocumentationFileMode, &error), error);
    if (error)
        return error;
    if (!writer.WriteText(kXmlDeclarationText) ||
        !writer.WriteText(kScriptDocumentationStylesheetText))
        return writer.error;

    ScriptFunctionSignature* functions = metadata->functions;
    ScriptTypeDefinition* types = metadata->types;
    for (int functionIndex = 0; functionIndex < metadata->functionCount; ++functionIndex)
    {
        const ScriptFunctionSignature& function = functions[functionIndex];
        const char* returnName = ScriptBindingTypeName(types, function.returnType);
        stl::string functionTag("func");
        if (!writer.WriteTag("<%s", "func", 1) ||
            !writer.WriteAttribute("name", function.name, 2) ||
            !writer.WriteAttribute("returns", returnName, 2))
            return writer.error;

        if ((function.returnType & kScriptPointerTypeFlag) &&
            !writer.WriteAttribute("ptr", kEnabledDigitText, 2))
            return writer.error;
        if (function.hasExtraStackAdjustment && !writer.WriteAttribute("latent", kEnabledDigitText, 2))
            return writer.error;
        if (!writer.WriteText(">\r\n"))
            return writer.error;

        for (unsigned int parameterIndex = 0; parameterIndex < function.argumentCount; ++parameterIndex)
        {
            unsigned int type = function.argumentTypes[parameterIndex];
            const char* typeName = ScriptBindingTypeName(types, type);
            stl::string parameterTag("param");
            if (!writer.WriteTag("<%s", "param", 2) ||
                !writer.WriteAttribute("name", "number", 3) ||
                !writer.WriteAttribute("type", typeName, 3))
                return writer.error;
            if ((type & kScriptPointerTypeFlag) && !writer.WriteAttribute("ptr", kEnabledDigitText, 3))
                return writer.error;
            if (!writer.WriteText("/>\r\n"))
                return writer.error;
        }

        {
            stl::string descriptionTag("description");
            if (!writer.WriteTag("<%s>\r\n", "description", 2) ||
                !writer.WriteTag("</%s>\r\n", "description", 2))
                return writer.error;
        }
        if (!writer.WriteTag("</%s>\r\n", "func", 1))
            return writer.error;
    }
    return 0;
}

void InitializeGlobalScriptBindingRegistry()
{
    g_scriptBindingCount = kReservedNativeBindings;
    g_scriptRegistryResetWord = 0;
    stl::fill_n(g_scriptRegistry.nativeBindings, kNativeBindingCapacity, 0u);
    g_scriptCompilerDiagnostics = 0;
    g_scriptRegistryTrailingResetWord = 0;
    g_scriptRegistryKeyedByteTable = 0;
}

// Compiler gap: not proven equal to the original (different: 199 of 210 trials agree. First difference: memory at 0x10010208: original leaves 0x1001c500, rebuilt leaves 0x10010000). The game runs the original machine code for this function.
void ScriptBindingRegistry::SetScriptBindingByteForKey(unsigned int key, unsigned char byteToStore)
{
    const auto binding = bindingBytes->find(key);
    if (binding != bindingBytes->end())
    {
        binding->second = byteToStore;
        return;
    }
    bindingBytes->resize(bindingBytes->size() + 1);
    (*bindingBytes)[key] = byteToStore;
}

void ScriptNameRegistry::Clear()
{
    delete registryData;
    registryData = 0;
}

stl::string ScriptNameRegistryStorage::FormatTypeName(
    ScriptNameRegistryStorage* registryData, unsigned int typeFlags)
{
    stl::string typeName;
    stl::string* storedName;
    {
        stl::string empty;
        const stl::hash_map<unsigned short, stl::string>::value_type entry(
            static_cast<unsigned short>(typeFlags & TypeIndexMask), empty);
        storedName = &registryData->typeNames.insert(entry).first->second;
    }
    typeName = *storedName;
    if ((typeFlags & ReferenceTypeFlag) != 0)
        typeName.append(kAsteriskOperatorText);
    return stl::string(typeName.begin(), typeName.end());
}

void ScriptNameRegistry::RegisterTypeSignatures(unsigned int type, const char* name, unsigned int firstBindingId)
{
    registryData->typeNames[static_cast<unsigned short>(type)] = name;

    // The default constructor is listed with a blank signature.
    registryData->signatures[static_cast<unsigned short>(firstBindingId + DefaultConstructorBinding)] = "";

    stl::string signature = QualifiedTypeName(registryData, type) + kOpeningParenthesisText + name
        + kReferenceArgumentSuffix;
    AssignScriptSignatureText(static_cast<unsigned short>(firstBindingId + CopyConstructorBinding), signature.c_str());

    signature = kTildeSignaturePrefix + ScriptNameRegistryStorage::FormatTypeName(registryData, type)
        + kEmptyArgumentListText;
    AssignScriptSignatureText(static_cast<unsigned short>(firstBindingId + DestructorBinding), signature.c_str());

    signature = ScriptNameRegistryStorage::FormatTypeName(registryData, type) + kBooleanConversionSuffix;
    AssignScriptSignatureText(
        static_cast<unsigned short>(firstBindingId + BooleanConversionBinding), signature.c_str());

    signature = ScriptNameRegistryStorage::FormatTypeName(registryData, type) + kPersistenceSuffix;
    AssignScriptSignatureText(static_cast<unsigned short>(firstBindingId + PersistenceBinding), signature.c_str());
}

void ScriptNameRegistry::RegisterConversionSignature(
    unsigned int bindingId, unsigned int sourceType, unsigned int destinationType)
{
    stl::string signature;
    const stl::string destinationName = QualifiedTypeName(registryData, destinationType);
    const stl::string arrow = kConversionArrowText;
    const stl::string sourceName = QualifiedTypeName(registryData, sourceType);
    signature = sourceName + arrow + destinationName;
    AssignScriptSignatureText(static_cast<unsigned short>(bindingId), signature.c_str());
}

void ScriptNameRegistry::AssignScriptSignatureText(unsigned short key, const char* text)
{
    registryData->signatures[key] = text;
}

void ScriptNameRegistry::FormatAndStoreFunctionSignature(unsigned int key, ScriptFunctionSignature* record)
{
    stl::string signature;
    if (record->returnType == 0)
        signature += g_scriptVoidTypeName;
    else
        signature += QualifiedTypeName(registryData, record->returnType);

    signature += kSpaceSeparatorText;
    signature += record->name;
    signature += kOpeningParenthesisText;
    for (int index = 0; index < record->argumentCount; ++index)
    {
        if (index > 0)
            signature += kListSeparator;
        signature += QualifiedTypeName(registryData, record->argumentTypes[index]);
    }
    signature += kClosingParenthesisToken;
    registryData->signatures[static_cast<unsigned short>(key)] = signature.c_str();
}
