#pragma once

#include <cstddef>
#include <string>

#ifndef _WIN32
#include <sys/types.h>
#endif

class PTY
{
public:
    PTY() = default;
    ~PTY();

    PTY(const PTY&) = delete;
    PTY& operator=(const PTY&) = delete;

    bool Start(
        const std::string& shell,
        int columns,
        int rows
    );

    std::ptrdiff_t Read(char* buffer, std::size_t size);
    bool Write(const char* data, std::size_t size);
    // Push out input that couldn't be written yet (the PTY is non-blocking).
    bool Flush();

    void Resize(int columns, int rows);

    bool IsRunning();
    void Stop();

#ifndef _WIN32
    int GetMasterFD() const;
    pid_t GetPID() const;
#endif

private:
#ifdef _WIN32
    void* pseudoConsole = nullptr;
    void* inputWrite = nullptr;
    void* outputRead = nullptr;
    void* processHandle = nullptr;
    void* threadHandle = nullptr;
#else
    int masterFD = -1;
    pid_t childPID = -1;
#endif
    std::string pending;
};
