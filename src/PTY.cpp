#include "PTY.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <thread>

#ifdef _WIN32

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#elif _WIN32_WINNT < 0x0A00
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#ifndef NTDDI_VERSION
#define NTDDI_VERSION 0x0A000006
#elif NTDDI_VERSION < 0x0A000006
#undef NTDDI_VERSION
#define NTDDI_VERSION 0x0A000006
#endif

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <vector>

namespace
{
void CloseHandleIfValid(void*& handle)
{
    if (handle && handle != INVALID_HANDLE_VALUE)
        CloseHandle(static_cast<HANDLE>(handle));
    handle = nullptr;
}

std::wstring ToWide(const std::string& utf8)
{
    if (utf8.empty())
        return {};
    const int needed = MultiByteToWideChar(
        CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0)
        return {};
    std::wstring result(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), result.data(), needed);
    return result;
}
} // namespace

PTY::~PTY()
{
    Stop();
}

bool PTY::Start(
    const std::string& shell,
    int columns,
    int rows
)
{
    if (pseudoConsole || processHandle)
        return false;

    HANDLE ptyInputRead = nullptr;
    HANDLE ptyOutputWrite = nullptr;
    HANDLE pipeInputWrite = nullptr;
    HANDLE pipeOutputRead = nullptr;

    if (!CreatePipe(&ptyInputRead, &pipeInputWrite, nullptr, 0))
        return false;

    if (!CreatePipe(&pipeOutputRead, &ptyOutputWrite, nullptr, 0))
    {
        CloseHandle(ptyInputRead);
        CloseHandle(pipeInputWrite);
        return false;
    }

    COORD consoleSize{};
    consoleSize.X = static_cast<SHORT>(std::max(1, columns));
    consoleSize.Y = static_cast<SHORT>(std::max(1, rows));

    HPCON hpc = nullptr;
    const HRESULT hr = CreatePseudoConsole(
        consoleSize, ptyInputRead, ptyOutputWrite, 0, &hpc);
    CloseHandle(ptyInputRead);
    CloseHandle(ptyOutputWrite);

    if (FAILED(hr) || !hpc)
    {
        CloseHandle(pipeInputWrite);
        CloseHandle(pipeOutputRead);
        return false;
    }

    SIZE_T attrSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
    std::vector<BYTE> attrBuffer(attrSize);

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(STARTUPINFOEXW);
    si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuffer.data());

    if (!InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &attrSize))
    {
        ClosePseudoConsole(hpc);
        CloseHandle(pipeInputWrite);
        CloseHandle(pipeOutputRead);
        return false;
    }

    if (!UpdateProcThreadAttribute(
            si.lpAttributeList,
            0,
            PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
            hpc,
            sizeof(HPCON),
            nullptr,
            nullptr))
    {
        DeleteProcThreadAttributeList(si.lpAttributeList);
        ClosePseudoConsole(hpc);
        CloseHandle(pipeInputWrite);
        CloseHandle(pipeOutputRead);
        return false;
    }

    SetEnvironmentVariableW(L"TERM", L"xterm-256color");
    SetEnvironmentVariableW(L"COLORTERM", L"truecolor");

    std::wstring commandLine = ToWide(shell);
    if (commandLine.empty())
        commandLine = L"cmd.exe";
    else if (commandLine.front() != L'"' && commandLine.find(L' ') != std::wstring::npos)
        commandLine = L"\"" + commandLine + L"\"";

    PROCESS_INFORMATION pi{};
    const BOOL created = CreateProcessW(
        nullptr,
        commandLine.data(),
        nullptr,
        nullptr,
        FALSE,
        EXTENDED_STARTUPINFO_PRESENT,
        nullptr,
        nullptr,
        &si.StartupInfo,
        &pi);

    DeleteProcThreadAttributeList(si.lpAttributeList);

    if (!created)
    {
        ClosePseudoConsole(hpc);
        CloseHandle(pipeInputWrite);
        CloseHandle(pipeOutputRead);
        return false;
    }

    pseudoConsole = hpc;
    inputWrite = pipeInputWrite;
    outputRead = pipeOutputRead;
    processHandle = pi.hProcess;
    threadHandle = pi.hThread;
    return true;
}

std::ptrdiff_t PTY::Read(char* buffer, std::size_t size)
{
    if (!outputRead || !buffer || size == 0)
        return -1;

    DWORD available = 0;
    if (!PeekNamedPipe(static_cast<HANDLE>(outputRead), nullptr, 0, nullptr, &available, nullptr))
        return GetLastError() == ERROR_BROKEN_PIPE ? 0 : -1;

    if (available == 0)
        return -1;

    const DWORD toRead = static_cast<DWORD>(
        std::min<std::size_t>(size, static_cast<std::size_t>(available)));
    DWORD bytesRead = 0;
    if (!ReadFile(static_cast<HANDLE>(outputRead), buffer, toRead, &bytesRead, nullptr))
        return GetLastError() == ERROR_BROKEN_PIPE ? 0 : -1;

    return static_cast<std::ptrdiff_t>(bytesRead);
}

bool PTY::Write(const char* data, std::size_t size)
{
    if (!inputWrite)
        return false;

    pending.append(data, size);
    return Flush();
}

bool PTY::Flush()
{
    if (!inputWrite)
        return false;

    while (!pending.empty())
    {
        const DWORD chunk = static_cast<DWORD>(
            std::min<std::size_t>(pending.size(), 65536));
        DWORD written = 0;
        if (!WriteFile(static_cast<HANDLE>(inputWrite), pending.data(), chunk, &written, nullptr))
            return false;
        if (written == 0)
            return false;
        pending.erase(0, static_cast<std::size_t>(written));
    }

    return true;
}

void PTY::Resize(int columns, int rows)
{
    if (!pseudoConsole)
        return;

    COORD consoleSize{};
    consoleSize.X = static_cast<SHORT>(std::max(1, columns));
    consoleSize.Y = static_cast<SHORT>(std::max(1, rows));
    ResizePseudoConsole(static_cast<HPCON>(pseudoConsole), consoleSize);
}

bool PTY::IsRunning()
{
    if (!processHandle)
        return false;

    const DWORD waitResult = WaitForSingleObject(static_cast<HANDLE>(processHandle), 0);
    if (waitResult == WAIT_TIMEOUT)
        return true;

    CloseHandleIfValid(threadHandle);
    CloseHandleIfValid(processHandle);
    return false;
}

void PTY::Stop()
{
    pending.clear();
    CloseHandleIfValid(inputWrite);

    if (pseudoConsole)
    {
        ClosePseudoConsole(static_cast<HPCON>(pseudoConsole));
        pseudoConsole = nullptr;
    }

    if (processHandle)
    {
        if (WaitForSingleObject(static_cast<HANDLE>(processHandle), 500) == WAIT_TIMEOUT)
        {
            TerminateProcess(static_cast<HANDLE>(processHandle), 1);
            WaitForSingleObject(static_cast<HANDLE>(processHandle), 1000);
        }
    }

    CloseHandleIfValid(outputRead);
    CloseHandleIfValid(threadHandle);
    CloseHandleIfValid(processHandle);
}

#else

#ifdef __APPLE__
#include <util.h>
#else
#include <pty.h>
#endif

#include <sys/ioctl.h>
#include <sys/wait.h>
#include <signal.h>
#include <unistd.h>
#include <fcntl.h>
#include <cerrno>

PTY::~PTY()
{
    Stop();
}

bool PTY::Start(
    const std::string& shell,
    int columns,
    int rows
)
{
    if (masterFD >= 0 || childPID > 0)
        return false;

    struct winsize ws{};
    ws.ws_col = columns;
    ws.ws_row = rows;

    pid_t pid = forkpty(&masterFD, nullptr, nullptr, &ws);

    if (pid < 0)
    {
        masterFD = -1;
        return false;
    }

    if (pid == 0)
    {
        setenv("TERM", "xterm-256color", 1);
        setenv("COLORTERM", "truecolor", 1);
        execl(shell.c_str(), shell.c_str(), "-i", nullptr);
        _exit(127);
    }

    childPID = pid;

    int flags = fcntl(masterFD, F_GETFL, 0);

    if (flags >= 0)
        fcntl(masterFD, F_SETFL, flags | O_NONBLOCK);

    return true;
}

std::ptrdiff_t PTY::Read(char* buffer, std::size_t size)
{
    if (masterFD < 0)
        return -1;

    ssize_t result = read(masterFD, buffer, size);

    if (result < 0 && errno == EIO)
        return 0;

    return static_cast<std::ptrdiff_t>(result);
}

bool PTY::Write(const char* data, std::size_t size)
{
    if (masterFD < 0)
        return false;

    pending.append(data, size);
    return Flush();
}

bool PTY::Flush()
{
    if (masterFD < 0)
        return false;

    while (!pending.empty())
    {
        ssize_t result = write(masterFD, pending.data(), pending.size());

        if (result < 0)
        {
            if (errno == EINTR)
                continue;

            // Buffer full (big paste): keep the rest and retry next frame.
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                return true;

            return false;
        }

        if (result == 0)
            return false;

        pending.erase(0, static_cast<size_t>(result));
    }

    return true;
}

void PTY::Resize(int columns, int rows)
{
    if (masterFD < 0)
        return;

    struct winsize ws{};
    ws.ws_col = columns;
    ws.ws_row = rows;

    ioctl(masterFD, TIOCSWINSZ, &ws);
}

bool PTY::IsRunning()
{
    if (childPID <= 0)
        return false;

    int status = 0;
    pid_t result = waitpid(childPID, &status, WNOHANG);

    if (result == childPID)
    {
        childPID = -1;
        return false;
    }

    if (result < 0 && errno == ECHILD)
    {
        childPID = -1;
        return false;
    }

    return result == 0 || (result < 0 && errno == EINTR);
}

void PTY::Stop()
{
    if (childPID > 0)
    {
        kill(-childPID, SIGHUP);
        kill(childPID, SIGTERM);

        int status = 0;
        bool exited = false;

        for (int i = 0; i < 50; ++i)
        {
            pid_t result = waitpid(
                childPID,
                &status,
                WNOHANG
            );

            if (result == childPID ||
                (result < 0 && errno == ECHILD))
            {
                exited = true;
                break;
            }

            std::this_thread::sleep_for(
                std::chrono::milliseconds(10)
            );
        }

        if (!exited)
        {
            kill(-childPID, SIGKILL);
            kill(childPID, SIGKILL);

            while (waitpid(childPID, &status, 0) < 0 &&
                   errno == EINTR)
            {
            }
        }

        childPID = -1;
    }

    pending.clear();

    if (masterFD >= 0)
    {
        close(masterFD);
        masterFD = -1;
    }
}

int PTY::GetMasterFD() const
{
    return masterFD;
}

pid_t PTY::GetPID() const
{
    return childPID;
}

#endif
