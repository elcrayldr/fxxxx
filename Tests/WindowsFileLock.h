#pragma once

#include <string>

namespace test
{

/** Makes Windows reject every write beyond `firstByte` of a file that another handle has open.
    For the program that writes, it is like running out of disk space. */
class WindowsFileLock
{
public:
    WindowsFileLock (const std::wstring& path, unsigned long long firstByte);
    ~WindowsFileLock();

    WindowsFileLock (const WindowsFileLock&) = delete;
    WindowsFileLock& operator= (const WindowsFileLock&) = delete;

    bool isLocked() const noexcept   { return locked; }

private:
    void* handle = nullptr;
    bool locked = false;
};

} // namespace test
