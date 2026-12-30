#include "ve/core/Fault.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <csignal>
#include <cstdlib>
#include <cwchar>
#include <exception>
#include <format>
#include <fstream>

#ifdef _WIN32
#include <windows.h>
// (after windows.h)
#include <dbghelp.h>
#include <psapi.h>
#endif
#ifdef _MSC_VER
#include <malloc.h> // _resetstkoflw
#endif

namespace ve {

namespace fs = std::filesystem;

namespace {

fs::path g_sources;      // setFaultSourceFolder
fs::path g_reportFolder; // installCrashReport

std::string lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return c == '\\' ? '/' : char(std::tolower(c)); });
    return s;
}

} // namespace

std::string Fault::summary() const
{
    std::string s = what;
    if (!function.empty()) s += " in " + function;
    if (!file.empty()) s += ", " + fs::path(file).filename().string() + ":" + std::to_string(line);
    return s;
}

void setFaultSourceFolder(const fs::path& folder) { g_sources = folder; }

#ifdef _WIN32

namespace {

constexpr DWORD kCppException = 0xE06D7363;
constexpr int kMaxFrames = 48;

/// What the exception filter notes down while the failed code's stack is still there.
struct Raw {
    DWORD code = 0;
    void* address = nullptr;
    ULONG_PTR access = 0, target = 0; ///< access violations: 0 read / 1 write / 8 execute, and the address
    void* frames[kMaxFrames];
    int frameCount = 0;
};

std::string describe(const Raw& r)
{
    switch (r.code) {
    case EXCEPTION_ACCESS_VIOLATION: {
        const char* how = r.access == 1 ? "write" : r.access == 8 ? "run code" : "read";
        return std::format("{} ({} at {:#x})", r.target < 0x10000 ? "null pointer" : "bad pointer", how, uint64_t(r.target));
    }
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return "division by zero";
    case EXCEPTION_STACK_OVERFLOW: return "stack overflow (endless recursion?)";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return "illegal instruction";
    case EXCEPTION_BREAKPOINT: return "breakpoint";
    default: return describeExitCode(int(r.code)).empty() ? std::format("error {:#x}", uint32_t(r.code)) : describeExitCode(int(r.code));
    }
}

/// Where debug information is looked for: next to each loaded DLL and the program.
std::wstring symbolPath()
{
    wchar_t windows[MAX_PATH] = {};
    GetWindowsDirectoryW(windows, MAX_PATH);
    HMODULE modules[1024];
    DWORD bytes = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &bytes)) return L".";
    std::vector<std::wstring> folders;
    for (DWORD i = 0; i < std::min<DWORD>(bytes / sizeof(HMODULE), 1024); ++i) {
        wchar_t file[1024] = {};
        if (GetModuleFileNameW(modules[i], file, 1024) == 0 || _wcsnicmp(file, windows, std::wcslen(windows)) == 0) continue;
        std::wstring folder = fs::path(file).parent_path().wstring();
        if (std::find(folders.begin(), folders.end(), folder) == folders.end()) folders.push_back(std::move(folder));
    }
    std::wstring path;
    for (auto f = folders.rbegin(); f != folders.rend(); ++f) path += (path.empty() ? L"" : L";") + *f; // (the latest first)
    return path;
}

/// Fills in `fault`'s stack, function, file and line from return addresses.
void symbolize(void* const* frames, int count, const void* from, Fault& fault)
{
    const HANDLE process = GetCurrentProcess();
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_DEFERRED_LOADS | SYMOPT_UNDNAME | SYMOPT_FAIL_CRITICAL_ERRORS);
    if (!SymInitializeW(process, symbolPath().c_str(), TRUE)) return;
    // Everything above the failing instruction is Windows handling it.
    int first = 0;
    for (int i = 0; from && i < count; ++i)
        if (frames[i] == from) first = i;
    const std::string sources = lower(g_sources.string());
    bool placed = false, inGame = false;
    for (int i = first; i < count; ++i) {
        // (A return address is after its call, maybe on the next line already.)
        const DWORD64 at = reinterpret_cast<DWORD64>(frames[i]) - (frames[i] == from ? 0 : 1);
        alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 512] = {};
        auto* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
        symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
        symbol->MaxNameLen = 511;
        DWORD64 offset = 0;
        const std::string function = SymFromAddr(process, at, &offset, symbol) ? symbol->Name : "";
        IMAGEHLP_LINE64 line{};
        line.SizeOfStruct = sizeof(line);
        DWORD column = 0;
        const bool known = SymGetLineFromAddr64(process, at, &column, &line) && line.LineNumber < 0xF00000;
        if (function.empty() && !known) continue;
        const std::string file = known ? line.FileName : "";
        // (Of a C++ exception the first calls are the ones that throw it.)
        if (function == "CxxThrowException" || function == "_CxxThrowException" || function == "RaiseException") continue;
        fault.stack.push_back(known ? std::format("{}, {}:{}", function, fs::path(file).filename().string(), line.LineNumber) : function);
        const bool game = known && !sources.empty() && lower(file).starts_with(sources);
        if (known && (game ? !inGame : !placed && sources.empty())) {
            fault.function = function;
            fault.file = file;
            fault.line = int(line.LineNumber);
            placed = true;
            inGame |= game;
        }
        if (fault.stack.size() == 1 && !placed) fault.function = function;
    }
    SymCleanup(process);
}

/// Writes crash.dmp. On a thread of its own: the failed one may have no stack left.
void writeDump(EXCEPTION_POINTERS* exception)
{
    struct Args {
        EXCEPTION_POINTERS* exception;
        DWORD thread;
    } args{exception, GetCurrentThreadId()};
    const HANDLE thread = CreateThread(
        nullptr, 0,
        [](void* p) -> DWORD {
            const Args& a = *static_cast<Args*>(p);
            const HANDLE file = CreateFileW((g_reportFolder / "crash.dmp").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE) return 1;
            MINIDUMP_EXCEPTION_INFORMATION info{a.thread, a.exception, FALSE};
            MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file,
                              MINIDUMP_TYPE(MiniDumpWithDataSegs | MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo), &info, nullptr, nullptr);
            CloseHandle(file);
            return 0;
        },
        &args, 0, nullptr);
    if (!thread) return;
    WaitForSingleObject(thread, 20000);
    CloseHandle(thread);
}

void note(EXCEPTION_POINTERS* e, Raw& raw)
{
    const EXCEPTION_RECORD& r = *e->ExceptionRecord;
    raw.code = r.ExceptionCode;
    raw.address = r.ExceptionAddress;
    if (r.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r.NumberParameters >= 2) {
        raw.access = r.ExceptionInformation[0];
        raw.target = r.ExceptionInformation[1];
    }
    raw.frameCount = CaptureStackBackTrace(0, kMaxFrames, raw.frames, nullptr);
}

/// A crash nothing guards (another thread, the engine itself).
LONG WINAPI onUnhandled(EXCEPTION_POINTERS* e)
{
    static LONG once = 0;
    if (InterlockedExchange(&once, 1) != 0) {
        Sleep(INFINITE); // (another thread is writing the report, and then ends the program)
    }
    static Raw raw;
    note(e, raw);
    writeDump(e);
    const HANDLE thread = CreateThread(
        nullptr, 0,
        [](void*) -> DWORD {
            Fault f;
            f.crash = true;
            f.what = raw.code == kCppException ? "an exception nobody caught" : describe(raw);
            symbolize(raw.frames, raw.frameCount, raw.address, f);
            writeCrashReport(f);
            return 0;
        },
        nullptr, 0, nullptr);
    if (thread) WaitForSingleObject(thread, 20000);
    TerminateProcess(GetCurrentProcess(), raw.code);
    return EXCEPTION_EXECUTE_HANDLER;
}

void onAbort(int)
{
    Fault f;
    f.crash = true;
    f.what = "abort() was called (a failed assert, or an exception that couldn't be handled)";
    if (const std::exception_ptr e = std::current_exception()) {
        try {
            std::rethrow_exception(e);
        } catch (const std::exception& ex) {
            f.what = std::string("an exception nobody could catch: ") + ex.what();
        } catch (...) {
        }
    }
    void* frames[kMaxFrames];
    const int count = CaptureStackBackTrace(1, kMaxFrames, frames, nullptr);
    symbolize(frames, count, nullptr, f);
    writeCrashReport(f);
    CONTEXT context;
    RtlCaptureContext(&context);
    EXCEPTION_RECORD record{};
    record.ExceptionCode = STATUS_FATAL_APP_EXIT;
    EXCEPTION_POINTERS pointers{&record, &context};
    writeDump(&pointers);
    TerminateProcess(GetCurrentProcess(), UINT(STATUS_FATAL_APP_EXIT));
}

#ifdef _MSC_VER
int filter(EXCEPTION_POINTERS* e, Raw& raw)
{
    note(e, raw);
    if (!g_reportFolder.empty()) writeDump(e);
    // C++ exceptions go on to the catch below, which runs destructors and has the message.
    return raw.code == kCppException ? EXCEPTION_CONTINUE_SEARCH : EXCEPTION_EXECUTE_HANDLER;
}

// (Nothing with a destructor may live in a function with __try.)
bool callSeh(void (*fn)(void*), void* argument, Raw& raw)
{
    __try {
        fn(argument);
        return true;
    } __except (filter(GetExceptionInformation(), raw)) {
        if (raw.code == EXCEPTION_STACK_OVERFLOW) _resetstkoflw(); // (so the next one is caught too)
        return false;
    }
}
#endif

} // namespace

bool debuggerAttached() { return IsDebuggerPresent() != 0; }

void installCrashReport(const fs::path& folder)
{
    std::error_code ec;
    fs::create_directories(folder, ec);
    fs::remove(folder / "crash.json", ec);
    fs::remove(folder / "crash.dmp", ec);
    g_reportFolder = folder;
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX); // no "stopped working" window
    ULONG reserve = 64 * 1024; // room for the handler after a stack overflow
    SetThreadStackGuarantee(&reserve);
    SetUnhandledExceptionFilter(onUnhandled);
    std::signal(SIGABRT, onAbort);
#ifdef _MSC_VER
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _set_error_mode(_OUT_TO_STDERR); // (a failed assert prints instead of asking)
#endif
}

#else // not Windows: exceptions only, no stack

bool debuggerAttached() { return false; }

void installCrashReport(const fs::path& folder)
{
    std::error_code ec;
    fs::create_directories(folder, ec);
    fs::remove(folder / "crash.json", ec);
    g_reportFolder = folder;
}

#endif

bool detail::guardedCall(void (*fn)(void*), void* argument, Fault& fault)
{
    if (debuggerAttached()) {
        fn(argument);
        return true;
    }
    fault = {};
#ifdef _MSC_VER
    static thread_local Raw raw; // (too big for a stack that may be nearly gone)
    try {
        if (callSeh(fn, argument, raw)) return true;
        fault.crash = true;
        fault.what = describe(raw);
    } catch (const std::exception& e) {
        fault.what = std::string("exception: ") + e.what();
    } catch (...) {
        fault.what = "exception (not a std::exception)";
    }
    symbolize(raw.frames, raw.frameCount, raw.code == kCppException ? nullptr : raw.address, fault);
#else
    try {
        fn(argument);
        return true;
    } catch (const std::exception& e) {
        fault.what = std::string("exception: ") + e.what();
    } catch (...) {
        fault.what = "exception (not a std::exception)";
    }
#endif
    return false;
}

void writeCrashReport(const Fault& f)
{
    if (g_reportFolder.empty()) return;
    const nlohmann::json j = {{"what", f.what}, {"function", f.function}, {"file", f.file}, {"line", f.line}, {"stack", f.stack}, {"crash", f.crash}};
    std::ofstream(g_reportFolder / "crash.json") << j.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) << '\n';
}

std::optional<Fault> readCrashReport(const fs::path& folder)
{
    std::ifstream in(folder / "crash.json");
    if (!in) return std::nullopt;
    try {
        const nlohmann::json j = nlohmann::json::parse(in);
        Fault f;
        f.what = j.at("what").get<std::string>();
        f.function = j.at("function").get<std::string>();
        f.file = j.at("file").get<std::string>();
        f.line = j.at("line").get<int>();
        f.stack = j.at("stack").get<std::vector<std::string>>();
        f.crash = j.at("crash").get<bool>();
        return f;
    } catch (const std::exception&) {
        return std::nullopt; // (it died while writing it)
    }
}

std::string describeExitCode(int code)
{
    switch (uint32_t(code)) {
    case 0xC0000005: return "access violation (a bad pointer)";
    case 0xC0000374: return "heap corruption (written past the end of something, or freed twice)";
    case 0xC00000FD: return "stack overflow";
    case 0xC0000094: return "division by zero";
    case 0xC0000409: return "stack corruption or a failed run-time check";
    case 0x40000015: return "abort()";
    case 0xC0000135: return "a DLL is missing";
    case 0xE06D7363: return "an exception nobody caught";
    default: break;
    }
#ifndef _WIN32
    if (code == 128 + SIGSEGV) return "access violation (a bad pointer)";
    if (code == 128 + SIGABRT) return "abort()";
    if (code == 128 + SIGFPE) return "division by zero";
#endif
    return "";
}

} // namespace ve
