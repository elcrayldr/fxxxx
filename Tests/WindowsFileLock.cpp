#include "WindowsFileLock.h"

// In its own file so that the macros of windows.h do not reach the rest of the tests.
#ifndef NOMINMAX
 #define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
 #define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace test
{

WindowsFileLock::WindowsFileLock (const std::wstring& path, unsigned long long firstByte)
{
    const auto file = CreateFileW (path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                   nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

    if (file == INVALID_HANDLE_VALUE)
        return;

    handle = file;
    OVERLAPPED start {};
    start.Offset = static_cast<DWORD> (firstByte & 0xffffffffu);
    start.OffsetHigh = static_cast<DWORD> (firstByte >> 32);
    locked = LockFileEx (file, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 0x40000000, 0, &start) != 0;
}

WindowsFileLock::~WindowsFileLock()
{
    if (handle != nullptr)
        CloseHandle (handle);      // Windows releases the lock too.
}

} // namespace test
