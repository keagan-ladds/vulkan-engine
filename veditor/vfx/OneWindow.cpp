#include "OneWindow.hpp"

#include <QString>

#include <fstream>
#include <iterator>

#ifdef _WIN32
#include <windows.h>
#endif

namespace veditor {

namespace fs = std::filesystem;

namespace {

fs::path made(const fs::path& folder)
{
    std::error_code ec;
    fs::create_directories(folder, ec);
    return folder;
}

} // namespace

OneWindow::OneWindow(const fs::path& folder) : m_wish(made(folder) / "open.txt"), m_lock(QString::fromStdWString((folder / "lock").wstring()))
{
    m_lock.setStaleLockTime(0); // (only a program that is gone loses it, however long it was open)
    m_first = m_lock.tryLock(0) || m_lock.error() != QLockFile::LockFailedError; // (a folder that can't be written: open anyway)
    std::error_code ec;
    if (m_first) fs::remove(m_wish, ec); // (meant for one that is gone)
}

void OneWindow::pass(const std::string& effect)
{
#ifdef _WIN32
    qint64 process = 0;
    QString computer, program;
    if (m_lock.getLockInfo(&process, &computer, &program)) AllowSetForegroundWindow(DWORD(process)); // (else Windows only lets it blink)
#endif
    fs::path temporary = m_wish;
    temporary += ".tmp";
    std::ofstream(temporary, std::ios::binary) << effect;
    std::error_code ec;
    fs::rename(temporary, m_wish, ec);
}

std::optional<std::string> OneWindow::take()
{
    std::error_code ec;
    if (!fs::exists(m_wish, ec)) return std::nullopt;
    std::string effect;
    {
        std::ifstream in(m_wish, std::ios::binary);
        effect.assign(std::istreambuf_iterator<char>(in), {});
    }
    fs::remove(m_wish, ec);
    return effect;
}

} // namespace veditor
