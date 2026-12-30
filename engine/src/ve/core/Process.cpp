#include "ve/core/Process.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#include <map>
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace ve {

Process::~Process()
{
    kill();
    close();
}

#ifdef _WIN32

namespace {

std::wstring wide(const std::string& utf8)
{
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), w.data(), n);
    return w;
}

std::string systemError(DWORD code)
{
    char text[512] = {};
    FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0, text, DWORD(sizeof(text)), nullptr);
    std::string s = text;
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    return s;
}

// One argument the way the C runtime's argv parsing undoes it.
std::wstring quoted(const std::wstring& a)
{
    if (!a.empty() && a.find_first_of(L" \t\n\v\"") == std::wstring::npos) return a;
    std::wstring out = L"\"";
    size_t slashes = 0;
    for (wchar_t c : a) {
        if (c == L'\\') {
            ++slashes;
            continue;
        }
        out.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0;
        out += c;
    }
    out.append(slashes * 2, L'\\');
    return out + L"\"";
}

std::wstring commandLine(const std::filesystem::path& program, const std::vector<std::string>& arguments)
{
    std::wstring line = quoted(program.wstring());
    for (const std::string& a : arguments) line += L" " + quoted(wide(a));
    return line;
}

// This program's environment with `changes` on top, as CreateProcess wants it.
std::wstring environmentBlock(const std::vector<std::pair<std::string, std::string>>& changes)
{
    struct Less { // (names are case-insensitive)
        bool operator()(const std::wstring& a, const std::wstring& b) const { return _wcsicmp(a.c_str(), b.c_str()) < 0; }
    };
    std::map<std::wstring, std::wstring, Less> all;
    if (wchar_t* env = GetEnvironmentStringsW()) {
        for (const wchar_t* p = env; *p; p += std::wcslen(p) + 1) {
            const std::wstring entry = p;
            const size_t eq = entry.find(L'=', 1); // ("=C:=C:\..." are the drives' folders)
            if (eq != std::wstring::npos) all[entry.substr(0, eq)] = entry.substr(eq + 1);
        }
        FreeEnvironmentStringsW(env);
    }
    for (const auto& [name, value] : changes) all[wide(name)] = wide(value);
    std::wstring block;
    for (const auto& [name, value] : all) block += name + L"=" + value + L'\0';
    return block + L'\0';
}

} // namespace

void Process::close()
{
    for (void** h : {&m_process, &m_pipe, &m_job}) {
        if (*h) CloseHandle(*h);
        *h = nullptr;
    }
}

bool Process::start(const std::filesystem::path& program, const std::vector<std::string>& arguments, const Options& options)
{
    kill();
    close();
    m_exitCode = -1;
    m_id = 0;
    m_error.clear();

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    HANDLE out = nullptr;
    std::vector<char> attributes;
    if (options.captureOutput) {
        SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
        HANDLE in = nullptr;
        if (!CreatePipe(&in, &out, &inherit, 1 << 20)) {
            m_error = systemError(GetLastError());
            return false;
        }
        SetHandleInformation(in, HANDLE_FLAG_INHERIT, 0);
        m_pipe = in;
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        si.StartupInfo.hStdOutput = si.StartupInfo.hStdError = out;
        // Only the pipe is inherited, not whatever else this program has open.
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        attributes.resize(size);
        si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
        InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &size);
        UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &out, sizeof(out), nullptr, nullptr);
    }
    std::wstring line = commandLine(program, arguments);
    std::wstring env = environmentBlock(options.environment);
    const std::wstring dir = options.workingDirectory.wstring();
    PROCESS_INFORMATION pi{};
    DWORD flags = CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | (options.showWindow ? 0u : DWORD(CREATE_NO_WINDOW));
    if (options.captureOutput) flags |= EXTENDED_STARTUPINFO_PRESENT;
    else si.StartupInfo.cb = sizeof(STARTUPINFOW);
    const BOOL ok = CreateProcessW(nullptr, line.data(), nullptr, nullptr, options.captureOutput, flags, env.data(), dir.empty() ? nullptr : dir.c_str(),
                                   &si.StartupInfo, &pi);
    const DWORD failure = GetLastError();
    if (si.lpAttributeList) DeleteProcThreadAttributeList(si.lpAttributeList);
    if (out) CloseHandle(out);
    if (!ok) {
        m_error = program.string() + ": " + systemError(failure);
        close();
        return false;
    }
    // In a job of its own: ends with this program, together with what it starts.
    m_job = CreateJobObjectW(nullptr, nullptr);
    if (m_job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(m_job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
        AssignProcessToJobObject(m_job, pi.hProcess);
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    m_process = pi.hProcess;
    m_id = pi.dwProcessId;
    m_running = true;
    return true;
}

bool Process::startDetached(const std::filesystem::path& program, const std::vector<std::string>& arguments)
{
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring line = commandLine(program, arguments);
    if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NEW_PROCESS_GROUP, nullptr, nullptr, &si, &pi)) return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

bool Process::running()
{
    if (!m_running) return false;
    if (WaitForSingleObject(m_process, 0) == WAIT_TIMEOUT) return true;
    DWORD code = 0;
    GetExitCodeProcess(m_process, &code);
    m_exitCode = int(code);
    return m_running = false;
}

void Process::kill()
{
    if (!running()) return;
    if (!m_job || !TerminateJobObject(m_job, 1)) TerminateProcess(m_process, 1);
    WaitForSingleObject(m_process, 5000);
    running(); // (its exit code)
    m_running = false;
}

std::string Process::takeOutput()
{
    std::string text;
    DWORD waiting = 0;
    // (Never waits for the pipe to close: a helper the program left running may hold it open.)
    while (m_pipe && PeekNamedPipe(m_pipe, nullptr, 0, nullptr, &waiting, nullptr) && waiting > 0) {
        const size_t at = text.size();
        text.resize(at + waiting);
        DWORD got = 0;
        if (!ReadFile(m_pipe, text.data() + at, waiting, &got, nullptr)) got = 0;
        text.resize(at + got);
        if (got == 0) break;
    }
    return text;
}

#else

namespace {

// Between fork() and exec(): become `program` (only returns if that failed).
void become(const std::filesystem::path& program, const std::vector<std::string>& arguments)
{
    std::vector<char*> argv;
    std::string name = program.string();
    argv.push_back(name.data());
    for (const std::string& a : arguments) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    execvp(argv[0], argv.data());
}

} // namespace

void Process::close()
{
    if (m_fd >= 0) ::close(m_fd);
    m_fd = -1;
}

bool Process::start(const std::filesystem::path& program, const std::vector<std::string>& arguments, const Options& options)
{
    kill();
    close();
    m_exitCode = -1;
    m_id = 0;
    m_error.clear();
    int out[2] = {-1, -1}, failed[2] = {-1, -1}; // `failed` carries exec's errno; it closes when exec works
    if ((options.captureOutput && pipe(out) != 0) || pipe(failed) != 0) {
        m_error = std::strerror(errno);
        return false;
    }
    fcntl(failed[1], F_SETFD, FD_CLOEXEC);
    const pid_t pid = fork();
    if (pid == 0) {
        setpgid(0, 0); // (its own group, so kill() reaches its children)
        if (options.captureOutput) {
            dup2(out[1], STDOUT_FILENO);
            dup2(out[1], STDERR_FILENO);
            ::close(out[0]);
            ::close(out[1]);
        }
        ::close(failed[0]);
        for (const auto& [key, value] : options.environment) setenv(key.c_str(), value.c_str(), 1);
        if (options.workingDirectory.empty() || chdir(options.workingDirectory.c_str()) == 0) become(program, arguments);
        const int code = errno;
        [[maybe_unused]] const auto n = write(failed[1], &code, sizeof(code));
        _exit(127);
    }
    ::close(failed[1]);
    if (out[1] >= 0) ::close(out[1]);
    m_fd = out[0];
    int code = 0;
    const bool bad = pid < 0 || read(failed[0], &code, sizeof(code)) == ssize_t(sizeof(code));
    ::close(failed[0]);
    if (bad) {
        m_error = program.string() + ": " + std::strerror(pid < 0 ? errno : code);
        if (pid > 0) waitpid(pid, nullptr, 0);
        close();
        return false;
    }
    if (m_fd >= 0) {
        fcntl(m_fd, F_SETFL, O_NONBLOCK);
        fcntl(m_fd, F_SETFD, FD_CLOEXEC);
    }
    m_id = static_cast<unsigned long>(pid);
    m_running = true;
    return true;
}

bool Process::startDetached(const std::filesystem::path& program, const std::vector<std::string>& arguments)
{
    const pid_t pid = fork();
    if (pid == 0) { // (twice, so it belongs to init and leaves no zombie)
        setsid();
        if (fork() == 0) become(program, arguments);
        _exit(0);
    }
    return pid > 0 && waitpid(pid, nullptr, 0) == pid;
}

bool Process::running()
{
    if (!m_running) return false;
    int status = 0;
    if (waitpid(pid_t(m_id), &status, WNOHANG) == 0) return true;
    m_exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : -1;
    return m_running = false;
}

void Process::kill()
{
    if (!running()) return;
    if (::kill(-pid_t(m_id), SIGKILL) != 0) ::kill(pid_t(m_id), SIGKILL);
    int status = 0;
    waitpid(pid_t(m_id), &status, 0);
    m_exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : -1;
    m_running = false;
}

std::string Process::takeOutput()
{
    std::string text;
    char buffer[4096];
    ssize_t n = 0;
    while (m_fd >= 0 && (n = read(m_fd, buffer, sizeof(buffer))) > 0) text.append(buffer, size_t(n));
    return text;
}

#endif

} // namespace ve
