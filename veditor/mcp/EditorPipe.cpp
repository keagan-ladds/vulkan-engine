#include "EditorPipe.hpp"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <cstring>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace veditor {

struct EditorPipe::System {
    std::thread reader;
    std::mutex writing;
    std::atomic<bool> closing = false;
#ifdef _WIN32
    HANDLE pipe = INVALID_HANDLE_VALUE;
    HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ~System() { CloseHandle(stop); }

    // (Overlapped: with a plain handle a write would wait for the read that is under way.)
    int transfer(char* data, int size, bool write)
    {
        OVERLAPPED o{};
        o.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        DWORD done = 0;
        BOOL ok = write ? WriteFile(pipe, data, DWORD(size), nullptr, &o) : ReadFile(pipe, data, DWORD(size), nullptr, &o);
        if (ok || GetLastError() == ERROR_IO_PENDING) {
            const HANDLE either[] = {o.hEvent, stop};
            if (WaitForMultipleObjects(2, either, FALSE, INFINITE) != WAIT_OBJECT_0) CancelIoEx(pipe, &o);
            ok = GetOverlappedResult(pipe, &o, &done, TRUE);
        }
        CloseHandle(o.hEvent);
        return ok ? int(done) : -1;
    }
    bool connect(const std::string& path)
    {
        for (int i = 0; i < 20; ++i) {
            // (SECURITY_IDENTIFICATION: whoever has the pipe can't act as this user.)
            pipe = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
            if (pipe != INVALID_HANDLE_VALUE || GetLastError() != ERROR_PIPE_BUSY) break;
            WaitNamedPipeA(path.c_str(), 200);
        }
        return pipe != INVALID_HANDLE_VALUE;
    }
    void disconnect()
    {
        if (pipe != INVALID_HANDLE_VALUE) CloseHandle(pipe);
        pipe = INVALID_HANDLE_VALUE;
        ResetEvent(stop);
    }
    void interrupt() { SetEvent(stop); }
#else
    int fd = -1;

    int transfer(char* data, int size, bool write)
    {
        ssize_t n = 0;
        do n = write ? ::send(fd, data, size_t(size), MSG_NOSIGNAL) : ::recv(fd, data, size_t(size), 0);
        while (n < 0 && errno == EINTR);
        return int(n);
    }
    bool connect(const std::string& path)
    {
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        struct stat info{};
        if (path.size() >= sizeof(address.sun_path) || lstat(path.c_str(), &info) != 0 || !S_ISSOCK(info.st_mode) || info.st_uid != getuid()) return false;
        std::memcpy(address.sun_path, path.c_str(), path.size());
        fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd >= 0 && ::connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0) return true;
        disconnect();
        return false;
    }
    void disconnect()
    {
        if (fd >= 0) ::close(fd);
        fd = -1;
    }
    void interrupt() { ::shutdown(fd, SHUT_RDWR); }
#endif
};

EditorPipe::EditorPipe() : m_system(std::make_unique<System>()) {}
EditorPipe::~EditorPipe() { close(); }

bool EditorPipe::open(const std::string& path, std::function<void(std::string)> onLine, std::function<void()> onClosed)
{
    close();
    System& s = *m_system;
    if (!s.connect(path)) return false;
    s.closing = false;
    s.reader = std::thread([&s, onLine = std::move(onLine), onClosed = std::move(onClosed)] {
        std::string text;
        std::string part(64 * 1024, '\0');
        for (int n = 0; (n = s.transfer(part.data(), int(part.size()), false)) > 0;) {
            const size_t from = text.size();
            text.append(part, 0, size_t(n));
            size_t start = 0;
            for (size_t end = text.find('\n', from); end != std::string::npos; end = text.find('\n', start)) {
                onLine(text.substr(start, end - start));
                start = end + 1;
            }
            text.erase(0, start);
        }
        if (!s.closing) onClosed();
    });
    return true;
}

bool EditorPipe::send(const std::string& line)
{
    std::string text = line + '\n';
    std::lock_guard lock(m_system->writing);
    for (size_t at = 0; at < text.size();) {
        const int n = m_system->transfer(text.data() + at, int(std::min<size_t>(text.size() - at, 1 << 16)), true);
        if (n <= 0) return false;
        at += size_t(n);
    }
    return true;
}

void EditorPipe::close()
{
    System& s = *m_system;
    if (!s.reader.joinable()) return;
    s.closing = true;
    s.interrupt();
    s.reader.join();
    std::lock_guard lock(s.writing);
    s.disconnect();
}

} // namespace veditor
