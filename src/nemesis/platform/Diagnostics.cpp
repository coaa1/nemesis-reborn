#include "platform/Diagnostics.h"

#include "game/ScriptEnvironment.h"
#include "platform/CRuntime.h"
#include "platform/CpuInfo.h"
#include "platform/DebugSymbols.h"

namespace
{
const unsigned int kStackDumpLimit = 1024;
const unsigned int kDumpLineWidth = 16;
const unsigned int kInstructionDumpLength = 32;
const DWORD kAddressSpaceQuarter = 1u << 30;
const DWORD kAllocationGranularity = 64u << 10;

const void* DiagnosticAddress(DWORD address)
{
    return reinterpret_cast<const void*>(address);
}

const char* ExceptionName(DWORD code)
{
    switch (code)
    {
    case EXCEPTION_DATATYPE_MISALIGNMENT: return "Datatype misalignment";
    case EXCEPTION_ACCESS_VIOLATION: return "Access violation";
    case EXCEPTION_IN_PAGE_ERROR: return "In page error";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return "Illegal instruction";
    case EXCEPTION_NONCONTINUABLE_EXCEPTION: return "Noncontinuable exception";
    case EXCEPTION_INVALID_DISPOSITION: return "Invalid disposition";
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return "Array bounds exceeded";
    case EXCEPTION_FLT_DENORMAL_OPERAND: return "Float denormal operand";
    case EXCEPTION_FLT_DIVIDE_BY_ZERO: return "Float divide by zero";
    case EXCEPTION_FLT_INEXACT_RESULT: return "Float inexact result";
    case EXCEPTION_FLT_INVALID_OPERATION: return "Float invalid operation";
    case EXCEPTION_FLT_OVERFLOW: return "Float overflow";
    case EXCEPTION_FLT_STACK_CHECK: return "Float stack check";
    case EXCEPTION_FLT_UNDERFLOW: return "Float underflow";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return "Integer divide by zero";
    case EXCEPTION_INT_OVERFLOW: return "Integer overflow";
    case EXCEPTION_PRIV_INSTRUCTION: return "Privilege instruction";
    case EXCEPTION_STACK_OVERFLOW: return "Stack overflow";
    default: return "Unknown exception";
    }
}

const unsigned int mebibyteShift = 20;
const unsigned int bytesPerMebibyte = 1u << mebibyteShift;
const DWORD windows95MajorVersion = 4;
const DWORD windows2000MajorVersion = 5;
const unsigned int mmxFeature = 1u << 23;
const unsigned int processorModelMask = 0xf0;
const unsigned int processorModelShift = 4;
const unsigned int reportedProcessorFamily = 0;

unsigned int RoundedMemoryMebibytes(DWORD bytes)
{
    return (bytes + bytesPerMebibyte - 1) >> mebibyteShift;
}
}

void ResetDiagnosticText()
{
    g_diagnosticTextEnd = g_diagnosticTextBuffer;
    g_diagnosticTextBuffer[0] = '\0';
}

int AppendDiagnosticText(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    vsprintf(g_diagnosticTextEnd, format, arguments);
    va_end(arguments);
    g_diagnosticTextEnd += strlen(g_diagnosticTextEnd);
    return 0;
}

void AppendModuleDiagnostics(void* module)
{
    char filename[MAX_PATH];
    DWORD fileSize = 0;
    if (GetModuleFileNameA(static_cast<HMODULE>(module), filename, MAX_PATH) == 0)
    {
        return;
    }
    const IMAGE_DOS_HEADER* dosHeader = static_cast<const IMAGE_DOS_HEADER*>(module);
    if (dosHeader->e_magic != IMAGE_DOS_SIGNATURE)
    {
        return;
    }
    const IMAGE_NT_HEADERS* ntHeaders = reinterpret_cast<const IMAGE_NT_HEADERS*>(
        static_cast<const BYTE*>(module) + dosHeader->e_lfanew);
    if (ntHeaders->Signature != IMAGE_NT_SIGNATURE)
    {
        return;
    }
    HANDLE file = CreateFileA(filename, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE)
    {
        fileSize = GetFileSize(file, nullptr);
        CloseHandle(file);
    }
    AppendDiagnosticText("%-64s, loaded at 0x%08x, size %8d bytes\r\n", filename, module, fileSize);
}

void LogSystemInformation()
{
    AppendDiagnosticText("--------------------------------------------------------------\r\n");
    AppendDiagnosticText("-- System Information\r\n");
    AppendDiagnosticText("--\r\n");
    AppendDiagnosticText("\r\n");

    char date[12];
    char time[12];
    _strdate(date);
    _strtime(time);
    AppendDiagnosticText("Date:        \t%s %s\r\n", date, time);

    char executablePath[MAX_PATH];
    GetModuleFileNameA(nullptr, executablePath, MAX_PATH);
    LOADED_IMAGE* image = ImageLoad(executablePath, nullptr);
    if (image)
    {
        const char* timestampText = ctime(
            reinterpret_cast<const long*>(&image->FileHeader->FileHeader.TimeDateStamp));
        AppendDiagnosticText("EXE time stamp:\t%08X == %s",
                             image->FileHeader->FileHeader.TimeDateStamp, timestampText);
        ImageUnload(image);
    }
    else
    {
        AppendDiagnosticText("EXE time stamp:\tCouldn't find the time stamp!");
    }
    AppendDiagnosticText("\r\n");

    CpuIdentification identification;
    QueryCpuIdentification(&identification);
    SYSTEM_INFO system;
    GetSystemInfo(&system);
    AppendDiagnosticText("Processor:   \t%d, count: %d\r\n", system.dwProcessorType, system.dwNumberOfProcessors);
    CpuInfo description;
    const char* modelName = description.GetModelName();
    const char* vendorName = description.GetVendorName();
    AppendDiagnosticText("CPU Descr:   \t%s %s\r\n", vendorName, modelName);
    AppendDiagnosticText("CPU Speed:   \t%d MHz\r\n", MeasureCpuClockMHz());
    AppendDiagnosticText("CPU Info:    \tVendor: %s, Family: %02x, Model: %02x\r\n",
                         identification.vendorId, reportedProcessorFamily,
                         (identification.processorSignature & processorModelMask) >> processorModelShift);
    AppendDiagnosticText("MMX Present: \t%s\r\n", (identification.featureFlags & mmxFeature) ? "Yes" : "No");
    AppendDiagnosticText("\r\n");

    OSVERSIONINFOA version = {};
    version.dwOSVersionInfoSize = sizeof(version);
    GetVersionExA(&version);
    AppendDiagnosticText("Oper. system:\t");
    const char* operatingSystemName;
    if (version.dwPlatformId == VER_PLATFORM_WIN32_WINDOWS)
    {
        const bool newerThanWindows95 = version.dwMajorVersion > windows95MajorVersion
            || (version.dwMajorVersion == windows95MajorVersion && version.dwMinorVersion > 0);
        operatingSystemName = newerThanWindows95 ? "Windows 98\r\n" : "Windows 95\r\n";
    }
    else if (version.dwPlatformId == VER_PLATFORM_WIN32_NT)
    {
        operatingSystemName = version.dwMajorVersion < windows2000MajorVersion
            ? "Windows NT\r\n" : "Windows 2000\r\n";
    }
    else
    {
        operatingSystemName = "Windows 3x\r\n";
    }
    AppendDiagnosticText(operatingSystemName);
    AppendDiagnosticText("Version Info:\t%d.%02d.%04d %s\r\n", version.dwMajorVersion,
                         version.dwMinorVersion, LOWORD(version.dwBuildNumber), version.szCSDVersion);
    AppendDiagnosticText("\r\n");

    MEMORYSTATUS memory;
    memory.dwLength = sizeof(memory);
    GlobalMemoryStatus(&memory);
    AppendDiagnosticText("Phys. Memory:  \t%d MBytes\r\n", RoundedMemoryMebibytes(memory.dwTotalPhys));
    AppendDiagnosticText("Memory In Use: \t%d %%\r\n", memory.dwMemoryLoad);
    AppendDiagnosticText("Max Swap File: \t%d MBytes\r\n", RoundedMemoryMebibytes(memory.dwTotalPageFile));
    AppendDiagnosticText("Free Swap File:\t%d MBytes\r\n", RoundedMemoryMebibytes(memory.dwAvailPageFile));

    DWORD sectorsPerCluster;
    DWORD bytesPerSector;
    DWORD freeClusters;
    DWORD totalClusters;
    GetDiskFreeSpaceA("c:\\", &sectorsPerCluster, &bytesPerSector, &freeClusters, &totalClusters);
    AppendDiagnosticText("Disk Free:     \t%d MBytes\r\n",
                         (sectorsPerCluster * bytesPerSector * freeClusters) >> mebibyteShift);
    AppendDiagnosticText("\r\n");
}

void LogExceptionInformation(void* exception, const char* description)
{
    const char* mapError = "COULDN'T FIND OR PARSE MAP FILE";
    if (!*g_mapFilePath)
    {
        mapError = "MAP FILE PATH (g_pMapFileLocation) NOT INITIALIZED";
    }
    const bool mapLoaded = LoadMapFileSymbols(g_mapFilePath) == nullptr;
    EXCEPTION_POINTERS* details = static_cast<EXCEPTION_POINTERS*>(exception);
    EXCEPTION_RECORD* record = details->ExceptionRecord;
    CONTEXT* context = details->ContextRecord;
    char modulePath[MAX_PATH];
    char functionName[256];
    MEMORY_BASIC_INFORMATION memory;
    SYSTEM_INFO system;

    AppendDiagnosticText("--------------------------------------------------------------\r\n");
    AppendDiagnosticText("-- Exception Information\r\n");
    AppendDiagnosticText("--\r\n");
    AppendDiagnosticText("\r\n");
    const char* moduleName = "Unknown";
    if (VirtualQuery(DiagnosticAddress(context->Eip), &memory, sizeof(memory)) &&
        GetModuleFileNameA(static_cast<HMODULE>(memory.AllocationBase), modulePath, MAX_PATH) != 0)
    {
        moduleName = strrchr(modulePath, '\\') + 1;
    }
    AppendDiagnosticText("Module:        \t%s\r\n", moduleName);
    AppendDiagnosticText("Address:       \t%04x:%08x\r\n", context->SegCs, context->Eip);
    const char* function = mapError;
    if (mapLoaded)
    {
        MapSymbol* symbol = FindMapSymbolForAddress(context->Eip);
        FormatAddressWithSymbol(context->Eip, symbol, functionName);
        function = functionName;
    }
    AppendDiagnosticText("Function:      \t%s\r\n", function);
    AppendDiagnosticText("Error:         \t%s\r\n", ExceptionName(record->ExceptionCode));
    AppendDiagnosticText("Remarks:       \t");
    if (record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record->NumberParameters >= 2)
    {
        AppendDiagnosticText("%s location %08x\r\n",
                             record->ExceptionInformation[0] ? "Write to" : "Read from",
                             record->ExceptionInformation[1]);
    }
    else
    {
        AppendDiagnosticText("none\r\n");
    }
    AppendDiagnosticText("Context:       \t%s\r\n", description ? description : "none");
    AppendDiagnosticText("\r\n");
    AppendDiagnosticText("CS:EIP:\r\n");
    const BYTE* instruction = static_cast<const BYTE*>(DiagnosticAddress(context->Eip));
    for (unsigned int index = 0; index < kInstructionDumpLength; ++index)
    {
        if (index == kDumpLineWidth)
        {
            AppendDiagnosticText("\r\n");
        }
        AppendDiagnosticText("%02x ", instruction[index]);
    }
    AppendDiagnosticText("\r\n\r\n");
    AppendDiagnosticText("Registers:\r\n");
    AppendDiagnosticText("EAX=%08x CS=%04x EIP=%08x EFLAGS=%08x\r\n",
                         context->Eax, context->SegCs, context->Eip, context->EFlags);
    AppendDiagnosticText("EBX=%08x SS=%04x ESP=%08x EBP=%08x\r\n",
                         context->Ebx, context->SegSs, context->Esp, context->Ebp);
    AppendDiagnosticText("ECX=%08x DS=%04x ESI=%08x FS=%04x\r\n",
                         context->Ecx, context->SegDs, context->Esi, context->SegFs);
    AppendDiagnosticText("EDX=%08x ES=%04x EDI=%08x GS=%04x\r\n",
                         context->Edx, context->SegEs, context->Edi, context->SegGs);
    AppendDiagnosticText("\r\n");

    const DWORD stackStart = context->Esp;
    DWORD stackEnd = __readfsdword(FIELD_OFFSET(NT_TIB, StackBase));
    if (stackEnd > stackStart + kStackDumpLimit)
    {
        stackEnd = stackStart + kStackDumpLimit;
    }
    AppendDiagnosticText("Stack:\r\n");
    for (DWORD address = stackStart; address < stackEnd; address += kDumpLineWidth)
    {
        int count = stackEnd - address;
        if (count > kDumpLineWidth)
        {
            count = kDumpLineWidth;
        }
        const BYTE* bytes = static_cast<const BYTE*>(DiagnosticAddress(address));
        AppendDiagnosticText("%08x: ", address);
        for (int index = 0; index < count; ++index)
        {
            AppendDiagnosticText("%02x ", bytes[index]);
        }
        AppendDiagnosticText("%*s", (kDumpLineWidth - count) * 3 + 1, kEmptyTextLiteral);
        for (int index = 0; index < count; ++index)
        {
            AppendDiagnosticText("%c", bytes[index] < ' ' ? '.' : bytes[index]);
        }
        AppendDiagnosticText("\r\n");
    }
    AppendDiagnosticText("\r\n\r\n");
    AppendDiagnosticText("Calls:\r\n");
    if (mapLoaded)
    {
        MapSymbol* symbol = FindMapSymbolForAddress(context->Eip);
        FormatAddressWithSymbol(context->Eip, symbol, functionName);
        AppendDiagnosticText("%s --> exception fired here.\r\n", functionName);
        const DWORD alignedStackEnd = stackEnd & ~(sizeof(DWORD) - 1u);
        for (DWORD address = stackStart; address < alignedStackEnd; address += sizeof(DWORD))
        {
            const DWORD candidate = *static_cast<const DWORD*>(DiagnosticAddress(address));
            symbol = FindMapSymbolForAddress(candidate);
            if (symbol && FormatAddressWithSymbol(candidate, symbol, functionName) == nullptr)
            {
                AppendDiagnosticText("%s\r\n", functionName);
            }
        }
    }
    else
    {
        AppendDiagnosticText("%s\r\n", mapError);
    }
    AppendDiagnosticText("\r\n");
    GetSystemInfo(&system);
    AppendDiagnosticText("Modules:\r\n");
    const DWORD pageCount = (kAddressSpaceQuarter / system.dwPageSize) << 2;
    DWORD page = 0;
    ULONG_PTR lastModule = 0;
    while (page < pageCount)
    {
        if (!VirtualQuery(DiagnosticAddress(page * system.dwPageSize), &memory, sizeof(memory)) ||
            memory.RegionSize == 0)
        {
            page += kAllocationGranularity / system.dwPageSize;
            continue;
        }
        page += memory.RegionSize / system.dwPageSize;
        const ULONG_PTR moduleAddress = reinterpret_cast<ULONG_PTR>(memory.AllocationBase);
        if (memory.State == MEM_COMMIT && moduleAddress > lastModule)
        {
            lastModule = moduleAddress;
            AppendModuleDiagnostics(memory.AllocationBase);
        }
    }
    AppendDiagnosticText("\r\n");
    if (mapLoaded)
    {
        ReleaseMapSymbolResources();
    }
}

void SaveReportText(const char* filename)
{
    HANDLE file = CreateFileA(filename, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        return;
    }
    DWORD length = strlen(g_diagnosticTextBuffer);
    DWORD bytesWritten;
    WriteFile(file, g_diagnosticTextBuffer, length, &bytesWritten, nullptr);
    CloseHandle(file);
}
