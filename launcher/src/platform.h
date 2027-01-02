#pragma once

// The launcher's operating-system layer (platform_win.cpp, platform_linux.cpp): everything that needs <windows.h> or
// POSIX, kept out of the ImGui translation units. Strings are UTF-8.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace plat
{
    std::wstring widen(const std::string &utf8);
    std::string narrow(const std::wstring &wide);
    // A UTF-8 path as a filesystem path (a narrow std::filesystem::path is the ANSI code page on Windows).
    std::filesystem::path path(const std::string &utf8);
    std::string str(const std::filesystem::path &p);

    std::string exeDirectory();
    // The command line's arguments (without the program), UTF-8.
    std::vector<std::string> arguments();
    // The runner's user folder: PS2X_USER_DIR, else %APPDATA%\TwistedEngine on Windows and
    // $XDG_DATA_HOME/twisted_engine (~/.local/share/...) on Linux, as the game resolves it (created).
    std::string userDirectory();
    std::string getEnv(const char *name);
    void setEnv(const char *name, const std::string &value);
    // "fr" when the system's display language is French, else "en".
    std::string systemLanguage();
    // A program's full path, searched on the PATH; "" when absent.
    std::string findProgram(const std::string &name);

    // The native Open dialog for a disc image (on Linux the desktop portal or zenity); "" when cancelled.
    std::string pickDiscImage(void *ownerWindow, const std::string &title, const std::string &filterName,
                              const std::string &allFilesName);
    // Opens a file, folder or URL as Explorer (xdg-open) would.
    void open(const std::string &target);
    void showInFolder(const std::string &file);

    // Encrypts a short text for this Windows user (CryptProtectData, no dialog), and back (CryptUnprotectData).
    // False when it fails (another user's file, damage) or on Linux.
    bool protectForUser(const std::string &in, std::string &out);
    bool unprotectForUser(const std::string &in, std::string &out);

    // A resource of the launcher's exe (RCDATA on Windows, embedded at build time on Linux), or nullptr.
    const void *resource(const char *name, size_t &size);

    // A child process. With output: stdout and stderr through one pipe, read line by line by a thread; started with
    // CREATE_NO_WINDOW and in a job object on Windows, in its own process group on Linux, so kill() ends it and
    // everything it started (and so does the launcher exiting). Without output: a plain GUI process (the game), not
    // tied to the launcher.
    class Process
    {
    public:
        Process();
        ~Process();
        Process(const Process &) = delete;
        Process &operator=(const Process &) = delete;

        // env: name/value pairs for the child's own environment (added to, or replacing, the launcher's entries);
        // empty: the child inherits the launcher's environment as it is. Never changes the launcher's own environment.
        using Env = std::vector<std::pair<std::string, std::string>>;
        bool start(const std::string &exe, const std::vector<std::string> &args, const std::string &cwd,
                   bool captureOutput, std::string &error, const Env &env = Env{});
        bool running();
        // -1 while running.
        long exitCode();
        uint32_t pid() const;
        // The output lines read since the last call.
        std::vector<std::string> takeLines();
        // Ends the process (and with output, its whole tree).
        void kill();
        // Asks the process's top-level windows to close (WM_CLOSE; SIGTERM on Linux), as the window's X would.
        void requestClose();
        // Waits until its output pipe is drained (after it exited).
        void drain(int timeoutMs);

    private:
        struct Impl;
        std::unique_ptr<Impl> impl;
    };

    // Seconds since an arbitrary epoch (monotonic).
    double now();
    // The files of a folder with their write times (UTC 100 ns ticks): crash reports appearing.
    std::vector<std::pair<std::string, uint64_t>> listFiles(const std::string &folder, const std::string &suffix);
    uint64_t freeBytes(const std::string &folder);

    // A message box (the window could not open).
    void messageBox(const std::string &title, const std::string &text);
}
