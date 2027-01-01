#include "process.h"

#include <algorithm>
#include <cstdlib>
#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace xrsdk
{
#if defined(_WIN32)
static std::wstring command_line(const std::vector<std::string>& args)
{
    std::wstring line;
    for (const std::string& a : args)
    {
        const std::wstring w = utf8_path(a).wstring();
        line += line.empty() ? L"\"" : L" \"";
        size_t slashes = 0;
        for (const wchar_t c : w) // правила разбора строки в Windows: косые перед кавычкой удваиваются
        {
            if (c == L'"')
                line.append(slashes + 1, L'\\');
            slashes = c == L'\\' ? slashes + 1 : 0;
            line += c;
        }
        line.append(slashes, L'\\');
        line += L'"';
    }
    return line;
}

RunResult run(const std::vector<std::string>& args, const std::atomic<bool>* cancel)
{
    RunResult r;
    SECURITY_ATTRIBUTES sa{ sizeof sa, nullptr, TRUE };
    HANDLE in, out;
    if (!CreatePipe(&in, &out, &sa, 0))
        return r;
    SetHandleInformation(in, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = out;
    PROCESS_INFORMATION pi{};
    std::wstring line = command_line(args);
    r.started = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(out);
    if (r.started)
    {
        char buffer[4096];
        for (DWORD got = 0;;)
        {
            if (cancel && *cancel)
                TerminateProcess(pi.hProcess, 1);
            DWORD ready = 0;
            if (!PeekNamedPipe(in, nullptr, 0, nullptr, &ready, nullptr))
                break;
            if (!ready)
            {
                Sleep(20);
                continue;
            }
            if (!ReadFile(in, buffer, sizeof buffer, &got, nullptr) || !got)
                break;
            r.output.append(buffer, got);
        }
        WaitForSingleObject(pi.hProcess, INFINITE);
        DWORD code = 1;
        GetExitCodeProcess(pi.hProcess, &code);
        r.code = int(code);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    CloseHandle(in);
    return r;
}

bool start_detached(const std::vector<std::string>& args, const fs::path& folder, std::string& error)
{
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    std::wstring line = command_line(args);
    if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr, folder.wstring().c_str(), &si, &pi))
    {
        error = "не запускается: " + args[0];
        return false;
    }
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return true;
}
#else
static std::vector<char*> pointers(const std::vector<std::string>& args)
{
    std::vector<char*> v;
    for (const std::string& a : args)
        v.push_back(const_cast<char*>(a.c_str()));
    v.push_back(nullptr);
    return v;
}

RunResult run(const std::vector<std::string>& args, const std::atomic<bool>* cancel)
{
    RunResult r;
    const std::vector<char*> argv = pointers(args);
    int out[2], fail[2]; // во вторую трубу потомок пишет, если программа не нашлась
    if (pipe2(out, O_CLOEXEC))
        return r;
    if (pipe2(fail, O_CLOEXEC))
    {
        close(out[0]), close(out[1]);
        return r;
    }
    const pid_t child = fork();
    if (!child)
    {
        const int null = open("/dev/null", O_RDONLY);
        dup2(null, 0);
        dup2(out[1], 1);
        dup2(out[1], 2);
        execvp(argv[0], argv.data());
        const char no = 1;
        [[maybe_unused]] const ssize_t w = write(fail[1], &no, 1);
        _exit(127);
    }
    close(out[1]);
    close(fail[1]);
    if (child > 0)
    {
        char buffer[4096];
        bool killed = false;
        for (;;)
        {
            if (cancel && *cancel && !killed)
                killed = !kill(child, SIGTERM);
            pollfd p{ out[0], POLLIN, 0 };
            const int n = poll(&p, 1, 100);
            if (n < 0 && errno != EINTR)
                break;
            if (n <= 0)
                continue;
            const ssize_t got = read(out[0], buffer, sizeof buffer);
            if (got <= 0)
                break;
            r.output.append(buffer, size_t(got));
        }
        char no = 0;
        r.started = read(fail[0], &no, 1) != 1;
        int status = 0;
        while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
        r.code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    }
    close(out[0]);
    close(fail[0]);
    return r;
}

bool start_detached(const std::vector<std::string>& args, const fs::path& folder, std::string& error)
{
    const std::vector<char*> argv = pointers(args);
    int fail[2];
    if (pipe2(fail, O_CLOEXEC))
        return false;
    const pid_t child = fork();
    if (!child)
    {
        if (fork()) // запускает внук: за ним никто не обязан следить
            _exit(0);
        setsid();
        if (!chdir(folder.c_str()))
            execvp(argv[0], argv.data());
        const char no = 1;
        [[maybe_unused]] const ssize_t w = write(fail[1], &no, 1);
        _exit(127);
    }
    close(fail[1]);
    int status;
    waitpid(child, &status, 0);
    char no = 0;
    const bool ok = child > 0 && read(fail[0], &no, 1) != 1;
    close(fail[0]);
    if (!ok)
        error = "не запускается: " + args[0];
    return ok;
}
#endif

static std::string adb()
{
    for (const char* name : { "ANDROID_HOME", "ANDROID_SDK_ROOT" })
        if (const char* home = getenv(name))
            for (const char* file : { "adb", "adb.exe" })
                if (const fs::path p = utf8_path(home) / "platform-tools" / file; fs::exists(p))
                    return path_utf8(p);
    return "adb";
}

bool phones(std::vector<Phone>& out, std::string& error)
{
    out.clear();
    const RunResult r = run({ adb(), "devices", "-l" });
    if (!r.started)
    {
        error = "нет программы adb: поставьте Android platform-tools";
        return false;
    }
    size_t at = 0;
    while (at < r.output.size())
    {
        const size_t end = std::min(r.output.find('\n', at), r.output.size());
        const std::string line = r.output.substr(at, end - at);
        at = end + 1;
        const size_t space = line.find_first_of(" \t");
        if (space == std::string::npos || line[0] == '*' || line.rfind("List of", 0) == 0)
            continue;
        Phone p;
        p.id = line.substr(0, space);
        p.ready = line.find(" device", space) != std::string::npos || line.find("\tdevice", space) != std::string::npos;
        if (const size_t m = line.find("model:"); m != std::string::npos)
        {
            p.model = line.substr(m + 6, line.find(' ', m) - m - 6);
            for (char& c : p.model)
                if (c == '_')
                    c = ' ';
        }
        out.push_back(p);
    }
    return true;
}

std::string phone_folder(int game)
{
    static const char* const folders[] = { "Shadow of Chernobyl", "Clear Sky", "Call of Pripyat" };
    return std::string("/sdcard/STALKER/") + folders[std::clamp(game, 0, 2)];
}

bool push_to_phone(const std::string& id, const fs::path& file, const std::string& folder, std::string& error, const std::atomic<bool>* cancel)
{
    const std::string tool = adb(), to = folder + "/" + path_utf8(file.filename());
    const RunResult r = run({ tool, "-s", id, "push", path_utf8(file), to }, cancel);
    if (r.started && !r.code)
        return true;
    error = r.started ? "телефон не принял файл: " + trim(r.output) : "нет программы adb: поставьте Android platform-tools";
    return false;
}
} // namespace xrsdk
