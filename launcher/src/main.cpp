// Twisted Engine Launcher (TMB Launcher.exe): what a player double-clicks. Their disc image is checked, the game is
// built from it on their PC (tools/tmb_build.py run by the build kit's Python, in the background), then started. The
// look is based on The Bozos' launcher (PS2 BIOS blue, boot towers and glass, ui.cpp), drawn with Dear ImGui in an SDL3
// window (ImGui's own SDL3 and OpenGL 3 backends; window.h).
//
// Our fork: no update check and no update download (nothing contacts The Bozos' releases); our own user folder
// (%APPDATA%\TwistedEngine, or ~/.local/share/twisted_engine on Linux); a player name kept in launcher.ini.
//
// The release folder it expects (its own folder, or --release <dir>):
//   TMB Launcher.exe (tmb-launcher on Linux)
//   source\   our TMB_Recomp code and our BozoEngine tree (tools\tmb_build.py, BozoEngine\...)
//   kit\      the build kit (kit\python\python.exe, the compiler...); on Linux only kit_manifest.json and deps\, the
//             system's python3 and compiler doing the rest, unless the release came as an AppImage (kit\toolchain\)
//   build\    tmb_build's work folder (made here)
//   game\     the game folder the build stages (made here): tmb.exe (tmb on Linux), SCUS_971.01, disc.iso, the packs
// The player's settings: launcher.ini in the user folder (%APPDATA%\TwistedEngine,
// ~/.local/share/twisted_engine on Linux, or PS2X_USER_DIR), next to the game's video.ini, which the Settings tab
// writes in the runner's format.
//
// --selftest <iso> --shots <dir>: the whole flow without a hand on it, a screenshot of each screen (see selftest()).

#include "build_model.h"
#include "config.h"
#include "platform.h"
#include "ui.h"
#ifdef TMB_LOGIN
#include "login.h" // net/: the Discord log-in (Windows only)
#endif

#include "window.h"
#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <chrono>
#include <vector>

namespace fs = std::filesystem;
using ui::S;

// Credit to The Bozos, shown in the footer without a link to their pages.
static const char *kCredit = "Built on TMB_Recomp and BozoEngine by The Bozos (MIT)";
// The release's version and source commit (CMake's LAUNCHER_VERSION / LAUNCHER_COMMIT, from tools/make_release.py).
#ifndef TMB_VERSION
#define TMB_VERSION "dev"
#endif
#ifndef TMB_COMMIT
#define TMB_COMMIT ""
#endif
static const char *kVersion = TMB_VERSION;
static const char *kCommit = TMB_COMMIT;
// The update check: the latest release of our own repository on GitHub (drafts and pre-releases are never "latest").
// Nothing contacts The Bozos' releases. A release's files are <prefix><tag>/TMB_Recomp-<version>-bozo.zip and its
// .sha256, the address made here from the tag, never one read from the answer.
static const char *kLatestReleaseApi = "https://api.github.com/repos/Arkada64/Twisted-engine/releases/latest";
static const char *kReleasePagePrefix = "https://github.com/Arkada64/Twisted-engine/releases/tag/";
static const char *kReleaseDownloadPrefix = "https://github.com/Arkada64/Twisted-engine/releases/download/";
static std::string releaseZipName(const std::string &version) { return "TMB_Recomp-" + version + "-bozo.zip"; }
#ifdef _WIN32
static const wchar_t *kGameExeName = L"tmb.exe";
#else
static const wchar_t *kGameExeName = L"tmb";
#endif

// ---- language ----

static bool g_fr = false;
static const char *L(const char *en, const char *fr) { return g_fr ? fr : en; }

// The disc check's headline (REVIEW_10 1): "not a PS2 disc image" only when tmb_build's check says the file is no
// ISO9660 disc image. Any other failure (the check itself failed, or anything unexpected) is "could not be checked",
// with the script's own words under it.
static std::string discErrorTitle(const std::string &scriptError)
{
    if (scriptError.find("not an ISO9660 disc image") != std::string::npos)
        return L("This file is not a PS2 disc image.", "Ce fichier n'est pas une image disque PS2.");
    return L("The disc could not be checked.", "Le disque n'a pas pu être vérifié.");
}

#ifdef TMB_LOGIN
// The first non-empty line of a server file (online\server.txt beside the game or server.txt in the user folder),
// trimmed and checked with ServerAddress::parse. False: no file, an empty file or a bad line. Never shown or logged.
static bool readServerLine(const std::string &file, std::string &line)
{
    std::ifstream in(plat::path(file));
    std::string text;
    while (std::getline(in, text))
    {
        if (!text.empty() && text.back() == '\r')
            text.pop_back();
        const size_t a = text.find_first_not_of(" \t");
        if (a == std::string::npos)
            continue;
        text = text.substr(a, text.find_last_not_of(" \t") - a + 1);
        tw::net::ServerAddress addr;
        if (!tw::net::ServerAddress::parse(text, addr))
            return false;
        line = text;
        return true;
    }
    return false;
}

// Writes the player's own server line (user folder\server.txt): beside it, then renamed over it.
static bool writeServerLine(const std::string &file, const std::string &line)
{
    const std::string tmp = file + ".tmp";
    {
        std::ofstream out(plat::path(tmp), std::ios::binary | std::ios::trunc);
        if (!out)
            return false;
        out << line << "\n";
        if (!out.good())
        {
            out.close();
            std::error_code ec;
            fs::remove(plat::path(tmp), ec);
            return false;
        }
    }
    std::error_code ec;
    fs::rename(plat::path(tmp), plat::path(file), ec);
    if (ec) // an existing server.txt on Windows is replaced, not overwritten by rename
    {
        fs::remove(plat::path(file), ec);
        fs::rename(plat::path(tmp), plat::path(file), ec);
    }
    return !ec;
}
#endif

static const char *stepTitle(const std::string &id)
{
    if (id == "verify")
        return L("Checking the disc", "Vérification du disque");
    if (id == "extract")
        return L("Reading the disc's files", "Lecture des fichiers du disque");
    if (id == "tools")
        return L("Preparing the recompiler", "Préparation du recompilateur");
    if (id == "recompile")
        return L("Recompiling the game's code", "Recompilation du code du jeu");
    if (id == "packs")
        return L("Converting textures and models", "Conversion des textures et modèles");
    if (id == "configure")
        return L("Configuring the build", "Configuration de la compilation");
    if (id == "compile")
        return L("Compiling (the long part)", "Compilation (la partie longue)");
    if (id == "stage")
        return L("Assembling the game folder", "Assemblage du dossier du jeu");
    return id.c_str();
}

static std::string fmtDuration(double seconds)
{
    const int s = std::max(0, static_cast<int>(std::lround(seconds)));
    char buf[32];
    if (s >= 3600)
        std::snprintf(buf, sizeof(buf), "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else
        std::snprintf(buf, sizeof(buf), "%d:%02d", s / 60, s % 60);
    return buf;
}

static std::string fileName(const std::string &path)
{
    return plat::str(plat::path(path).filename());
}

static bool exists(const std::string &path)
{
    std::error_code ec;
    return fs::exists(plat::path(path), ec);
}

// ---- versions and the update check ----

// "v1.2.3-rc.1" -> {1, 2, 3} and "rc.1"; false when it does not start with three numbers.
static bool parseVersion(std::string v, int (&num)[3], std::string &pre)
{
    if (!v.empty() && (v[0] == 'v' || v[0] == 'V'))
        v.erase(0, 1);
    const size_t plus = v.find('+'); // build metadata: ignored
    if (plus != std::string::npos)
        v.resize(plus);
    const size_t dash = v.find('-');
    pre = dash == std::string::npos ? "" : v.substr(dash + 1);
    const std::string core = v.substr(0, dash);
    return std::sscanf(core.c_str(), "%d.%d.%d", &num[0], &num[1], &num[2]) == 3;
}

// True when `remote` is a newer version than `local` (semantic versioning: 1.0.0-rc < 1.0.0).
static bool newerVersion(const std::string &remote, const std::string &local)
{
    int r[3], l[3];
    std::string rp, lp;
    if (!parseVersion(remote, r, rp))
        return false;
    if (!parseVersion(local, l, lp))
        return true; // a "dev" launcher: anything released is newer
    for (int i = 0; i < 3; ++i)
        if (r[i] != l[i])
            return r[i] > l[i];
    if (rp.empty() != lp.empty())
        return rp.empty();
    return rp > lp;
}

// The value of "key": "..." in a JSON text (the first one; GitHub's release object has tag_name at the top level).
static std::string jsonString(const std::string &json, const char *key)
{
    const std::string needle = std::string("\"") + key + "\"";
    size_t at = json.find(needle);
    if (at == std::string::npos)
        return {};
    at = json.find(':', at + needle.size());
    if (at == std::string::npos)
        return {};
    at = json.find_first_not_of(" \t\r\n", at + 1);
    if (at == std::string::npos || json[at] != '"')
        return {};
    const size_t end = json.find('"', at + 1);
    return end == std::string::npos ? std::string() : json.substr(at + 1, end - at - 1);
}

// Runs in a thread; the UI polls the result. Offline, a proxy refusing, GitHub's rate limit, no release yet (404):
// all "could not tell", said only when the player pressed the button.
struct UpdateCheck
{
    enum class State
    {
        Idle,
        Running,
        Latest,    // this is the newest release
        Available, // a newer one: version, page
        Failed     // could not tell
    };
    std::mutex mutex;
    State state = State::Idle;
    std::string version, page, error, tag;
    bool manual = false; // the button: say the outcome, even "you have the latest"
    std::thread worker;

    void start(const std::string &url, bool byHand)
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (state == State::Running)
                return;
            state = State::Running;
            manual = byHand;
        }
        if (worker.joinable())
            worker.join();
        worker = std::thread([this, url]
                             {
            std::string body, err;
            long status = 0;
            const bool ok = plat::httpGet(url, std::string("TMB-Launcher/") + kVersion, body, status, err);
            const std::string tag = ok && status == 200 ? jsonString(body, "tag_name") : std::string();
            // Only a plain tag goes into the page's address (the link is ours, never one read from the response).
            const bool plain = !tag.empty() && tag.size() < 64 &&
                               tag.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-+") == std::string::npos;
            std::lock_guard<std::mutex> lock(mutex);
            if (!plain)
            {
                state = State::Failed;
                error = !ok ? err : status == 404 ? "no release published yet" : "HTTP " + std::to_string(status);
                return;
            }
            version = tag[0] == 'v' || tag[0] == 'V' ? tag.substr(1) : tag;
            this->tag = tag;
            page = kReleasePagePrefix + tag;
            state = newerVersion(tag, kVersion) ? State::Available : State::Latest; });
    }

    State get(std::string *v = nullptr, std::string *p = nullptr, std::string *e = nullptr, bool *byHand = nullptr,
              std::string *t = nullptr)
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (t)
            *t = tag;
        if (v)
            *v = version;
        if (p)
            *p = page;
        if (e)
            *e = error;
        if (byHand)
            *byHand = manual;
        return state;
    }

    ~UpdateCheck()
    {
        if (worker.joinable())
            worker.detach(); // a check still waiting on the network does not hold the launcher's exit
    }
};

// name = value lines (source\release.ini from tools/make_release.py, game\built_from.ini from tmb_build).
static std::string iniValue(const std::string &file, const char *name)
{
    std::ifstream in(plat::path(file));
    std::string line;
    const std::string key = name;
    while (std::getline(in, line))
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        const size_t eq = line.find('=');
        if (eq == std::string::npos || line[0] == '#')
            continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        while (!k.empty() && (k.back() == ' ' || k.back() == '\t'))
            k.pop_back();
        const size_t first = v.find_first_not_of(" \t");
        v = first == std::string::npos ? "" : v.substr(first);
        if (k == key)
            return v;
    }
    return {};
}

// The section of a Keep a Changelog file for a version ("## [0.1.0] - date" up to the next "## "), without its
// heading and link references; "" when the file or the section is missing.
static std::string changelogSection(const std::string &file, std::string version)
{
    if (!version.empty() && (version[0] == 'v' || version[0] == 'V'))
        version.erase(0, 1);
    std::ifstream in(plat::path(file));
    std::string line, out;
    bool inside = false;
    while (std::getline(in, line))
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.rfind("## ", 0) == 0)
        {
            if (inside)
                break;
            std::string v = line.substr(3);
            v.erase(0, v.find_first_not_of(" ["));
            v = v.substr(0, v.find_first_of("] \t"));
            if (!v.empty() && (v[0] == 'v' || v[0] == 'V'))
                v.erase(0, 1);
            inside = v == version;
            continue;
        }
        if (inside && !(line.size() > 1 && line[0] == '[' && line.find("]: ") != std::string::npos))
            out += line + "\n";
    }
    const size_t first = out.find_first_not_of(" \t\n"), last = out.find_last_not_of(" \t\n");
    return first == std::string::npos ? std::string() : out.substr(first, last - first + 1);
}

// Markdown's emphasis and code marks out of a changelog line (the launcher draws plain text).
static std::string plainMarkdown(std::string s)
{
    std::string out;
    for (size_t i = 0; i < s.size(); ++i)
    {
        if (s[i] == '`' || (s[i] == '*' && i + 1 < s.size() && s[i + 1] == '*'))
        {
            if (s[i] == '*')
                ++i;
            continue;
        }
        // [text](url) -> text
        if (s[i] == '[')
        {
            const size_t close = s.find("](", i);
            const size_t end = close == std::string::npos ? close : s.find(')', close);
            if (end != std::string::npos)
            {
                out += s.substr(i + 1, close - i - 1);
                i = end;
                continue;
            }
        }
        out += s[i];
    }
    return out;
}

// ---- the launcher ----

enum class Tab
{
    Play,
    Settings,
    Maintenance
};

enum class Phase
{
    Incomplete, // source\ or kit\ missing
    Welcome,    // no disc yet
    Ready,      // a disc: prepare or play
    Building,
    Failed,
};

struct Paths
{
    std::string release, source, kit, python, script, buildOut, buildLogs, game, gameExe, elf, iso;
    std::string releaseIni, builtFrom; // the source's release stamp, and the one of the code the game was built from
    std::string user, launcherIni, videoIni, logs, crashes;
};

struct App
{
    Paths p;
    LauncherConfig cfg;
    char playerNameEdit[40] = ""; // the Settings field's text; cfg.playerName holds the last valid saved name
    VideoConfig video;
    // The Discord log-in (net/login.h), Windows only: one Login for the launcher's life, only when online\server.txt
    // beside the game holds a good server line.
#ifdef TMB_LOGIN
    std::unique_ptr<tw::net::Login> login;
    std::string loginServer; // the server line in use (the user's own or the package's), also handed to the game as TMB_SERVER
    tw::net::ServerAddress loginAddress{}; // its parsed form: certificate is the fingerprint
    bool loginAddressValid = false, loginOwn = false, loginPackage = false;
    char serverEdit[600] = ""; // the Settings field; cleared after use, masked while typing (never in screenshots)
    std::string serverNotice;   // saved / error words, never the address
    bool loginFake = false;  // selftest: show a made-up state
    tw::net::Login::State loginFakeState;
    tw::net::Login::State loginState() const { return loginFake ? loginFakeState : login ? login->state() : tw::net::Login::State{}; }
    bool loggedIn() const { return loginState().where == tw::net::Login::Where::In; }
    std::string discordName() const { return loggedIn() ? loginState().name : std::string(); }
#else
    std::string discordName() const { return {}; }
#endif
    // PLAY waiting for the pass (at most 5 s) before the game starts.
    bool playWaiting = false;
    double playWaitStart = 0;
    Phase phase = Phase::Welcome;
    Tab tab = Tab::Play;
    std::string missingPart; // Incomplete: what is not there
    bool missingPython = false; // Linux: no python3 on the PATH

    // The disc check (tmb_build.py --check).
    plat::Process checker;
    bool checking = false;
    std::string checkingPath, discError, discErrorDetail;
    std::string discLog; // <user>\logs\disc-check.log, written when the check fails (the way to the log)

    // The build.
    plat::Process builder;
    BuildModel model;
    bool building = false, cancelled = false;
    bool playAfterBuild = false; // Play pressed while the game rebuilds (new code): the game starts once the build is done
    std::string notice; // a line under the Play card (done, stopped)
    unsigned noticeColor = ui::color::good;

    // The game.
    plat::Process game;
    bool gameRunning = false, hidden = false;
    std::set<std::string> crashesBefore;
    std::string crashReport;
    long gameExit = 0;
    bool gameProblem = false;
    std::string launchError;

    // The code the game was built from (a newer source tree over the release: Rebuild is offered).

    // The update check, and the code the game was built from (an update unzipped over the release: Rebuild).
    UpdateCheck updates;
    std::string updateUrl = kLatestReleaseApi;

    // Installing an update (the Update button): the release's zip and .sha256 downloaded into the update folder (a
    // thread), then source/tools/apply_update.py (the kit's Python) checks and installs them, and the launcher starts
    // its new self.
    enum class UpdateStep
    {
        Idle,
        Downloading,
        Installing,
        Restarting,
        Failed
    };
    UpdateStep updateStep = UpdateStep::Idle;
    std::string updateVersion, updateError, updatePhase; // updatePhase: apply_update's step (verify, extract...)
    std::string downloadPrefix = kReleaseDownloadPrefix;
    std::vector<std::string> restartArgs; // this launcher's arguments, given to the new one
    std::atomic<uint64_t> updateDone{0}, updateTotal{0};
    std::atomic<bool> updateCancel{false}, downloadFinished{false};
    std::mutex downloadMutex;
    bool downloadOk = false;
    std::string downloadError;
    std::thread downloader;
    plat::Process installer;

    // -- enhanced textures: an AI-upscaled texture pack made on this PC from the player's own disc
    // (tools/tmb_texture_enhance.py: the staged headless game dumps the textures, tmb-texture-pack upscales them with the
    // kit's Real-ESRGAN into <user>\texture_pack). Nothing is downloaded or shipped.
    plat::Process enhancer;
    bool enhancing = false, enhanceRemoving = false, enhanceFinished = false; // finished: its "done" line seen
    std::string enhanceStep, enhanceError, enhanceNotice;
    unsigned long long enhanceDone = 0, enhanceTotal = 0;
    int packFiles = -1; // texture_pack's replacements (-1: not counted yet)

    ~App()
    {
        updateCancel = true;
        if (downloader.joinable())
            downloader.join();
    }
    std::string sourceCommit, sourceVersion, builtCommit;
    bool runCounted = false; // this build run's time is already in cfg.pendingSeconds
    // "What's new": CHANGELOG.md's section for the installed version (the release's top folder, else source\).
    std::string whatsNew, whatsNewVersion;
    bool openWhatsNew = false;

    bool wantQuit = false, quit = false;
    double time = 0;
    std::string pendingShot; // the selftest's screenshot of this frame

    // -- paths and state

    void init(const std::string &releaseDir)
    {
        const fs::path r = plat::path(releaseDir);
        p.release = plat::str(r);
        p.source = plat::str(r / L"source");
        p.kit = plat::str(r / L"kit");
#ifdef _WIN32
        p.python = plat::str(r / L"kit" / L"python" / L"python.exe");
#else
        p.python = plat::str(r / L"kit" / L"toolchain" / L"bin" / L"python3"); // the AppImage's kit has all the build needs
        if (!exists(p.python))
            p.python = plat::findProgram("python3");
#endif
        p.script = plat::str(r / L"source" / L"tools" / L"tmb_build.py");
        p.buildOut = plat::str(r / L"build");
        p.buildLogs = plat::str(r / L"build" / L"logs");
        p.game = plat::str(r / L"game");
        p.gameExe = plat::str(r / L"game" / kGameExeName);
        p.elf = plat::str(r / L"game" / L"SCUS_971.01");
        p.iso = plat::str(r / L"game" / L"disc.iso");
        p.releaseIni = plat::str(r / L"source" / L"release.ini");
        p.builtFrom = plat::str(r / L"game" / L"built_from.ini");
        p.user = plat::userDirectory();
        const fs::path u = plat::path(p.user);
        p.launcherIni = plat::str(u / L"launcher.ini");
        p.videoIni = plat::str(u / L"video.ini");
        p.logs = plat::str(u / L"logs");
        p.crashes = plat::str(u / L"crashes");

        cfg.load(p.launcherIni);
        std::snprintf(playerNameEdit, sizeof(playerNameEdit), "%s", cfg.playerName.c_str());
        g_fr = (cfg.language.empty() ? plat::systemLanguage() : cfg.language) == "fr";
        video.load(p.videoIni);

        if (!exists(p.script))
            missingPart = plat::str(fs::path(L"source") / L"tools" / L"tmb_build.py");
#ifdef _WIN32
        else if (!exists(p.python) || !exists(plat::str(r / L"kit" / L"kit_manifest.json")))
#else
        else if (!exists(plat::str(r / L"kit" / L"kit_manifest.json")))
#endif
            missingPart = plat::str(fs::path(L"kit") / L"");
        else if (p.python.empty())
        {
            missingPart = "python3";
            missingPython = true;
        }
        phase = !missingPart.empty() ? Phase::Incomplete : cfg.disc.empty() ? Phase::Welcome : Phase::Ready;
        readStamps();
        cleanUpdateLeftovers();
        startLogin();
    }

#ifdef TMB_LOGIN
    // Reads the server line (REVIEW_10 1): the player's own server.txt in the user folder before the package's
    // online\server.txt beside the game. No file or a bad package line: no log-in ("There is no server yet"); a bad or
    // missing own line is ignored (the package's is used). Starts the one Login (net/login.h) the launcher keeps for its
    // life. The line and the address are never shown or logged. The kept secret is login.bin in the user folder,
    // encrypted for this Windows user; unreadable (another user, damage): as if there were none.
    void startLogin()
    {
        login.reset();
        loginServer.clear();
        loginOwn = loginPackage = loginAddressValid = false;
        const std::string ownFile = plat::str(plat::path(p.user) / L"server.txt");
        const std::string pkgFile = plat::str(plat::path(p.game) / L"online" / L"server.txt");
        std::string own, pkg;
        const bool ownOk = readServerLine(ownFile, own);
        const bool pkgOk = readServerLine(pkgFile, pkg);
        if (pkgOk)
            loginPackage = true;
        if (ownOk)
        {
            loginServer = own;
            loginOwn = true;
        }
        else if (pkgOk)
            loginServer = pkg;
        own.assign(own.size(), '\0');
        pkg.assign(pkg.size(), '\0');
        if (loginServer.empty())
            return;
        tw::net::ServerAddress addr;
        if (!tw::net::ServerAddress::parse(loginServer, addr))
        {
            loginServer.clear();
            return;
        }
        loginAddress = addr;
        loginAddressValid = true;
        const std::string bin = plat::str(plat::path(p.user) / L"login.bin");
        std::string kept;
        {
            std::ifstream f(plat::path(bin), std::ios::binary);
            const std::string enc((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            if (!enc.empty() && !plat::unprotectForUser(enc, kept))
                kept.clear(); // wrong Windows user or damaged: as if there were none
        }
        tw::net::Login::Options o;
        o.server = addr;
        o.kept = kept;
        o.keep = [bin](const std::string &token)
        {
            // On the login's own thread. Encrypted with CryptProtectData for this Windows user, written beside
            // login.bin and renamed over it; empty: login.bin is deleted.
            if (token.empty())
            {
                std::error_code ec;
                fs::remove(plat::path(bin), ec);
                return;
            }
            std::string enc;
            if (!plat::protectForUser(token, enc))
                return;
            const std::string tmp = bin + ".tmp";
            {
                std::ofstream f(plat::path(tmp), std::ios::binary | std::ios::trunc);
                if (!f)
                    return;
                f.write(enc.data(), static_cast<std::streamsize>(enc.size()));
                if (!f.good())
                {
                    f.close();
                    std::error_code ec;
                    fs::remove(plat::path(tmp), ec);
                    return;
                }
            }
            std::error_code ec;
            fs::rename(plat::path(tmp), plat::path(bin), ec);
            if (ec) // an existing login.bin on Windows is replaced, not overwritten by rename
            {
                fs::remove(plat::path(bin), ec);
                fs::rename(plat::path(tmp), plat::path(bin), ec);
            }
        };
        o.browser = [](const std::string &url) { plat::open(url); };
        login = std::make_unique<tw::net::Login>(std::move(o));
        kept.assign(kept.size(), '\0');
    }

    // Saves the player's own line in <user>\server.txt (own = true), or removes it to go back to the package's
    // (own = false), then starts the Login again. A line with another fingerprint is another server: login.bin is
    // forgotten then; the same fingerprint keeps it. Only "from the package" / "your own line" is ever shown.
    void setServerLine(const std::string &line, bool own)
    {
        tw::net::ServerAddress next;
        if (own && !tw::net::ServerAddress::parse(line, next))
        {
            serverNotice = L("That is not a server line. Paste the whole line you were given.",
                             "Ce n'est pas une ligne serveur. Collez toute la ligne qu'on vous a donnée.");
            return;
        }
        const std::string file = plat::str(plat::path(p.user) / L"server.txt");
        std::error_code ec;
        if (own)
        {
            if (!writeServerLine(file, line))
            {
                serverNotice = L("The line could not be saved.", "La ligne n'a pas pu être enregistrée.");
                return;
            }
        }
        else
        {
            std::string pkg;
            if (readServerLine(plat::str(plat::path(p.game) / L"online" / L"server.txt"), pkg))
            {
                tw::net::ServerAddress a;
                if (tw::net::ServerAddress::parse(pkg, a))
                    next = a;
            }
            pkg.assign(pkg.size(), '\0');
            fs::remove(plat::path(file), ec);
        }
        const bool nextValid = own || !next.host.empty();
        if (nextValid && loginAddressValid && loginAddress.certificate != next.certificate)
            fs::remove(plat::path(p.user) / L"login.bin", ec);
        startLogin();
        if (own)
            serverNotice = L("Saved. Your own line is used from now on.", "Enregistré. Votre propre ligne est utilisée dorénavant.");
        else if (nextValid)
            serverNotice = L("Back to the server line from the package.", "Retour à la ligne serveur du paquet.");
        else
            serverNotice = L("No server line from the package.", "Le paquet n'a pas de ligne serveur.");
    }
#endif

    // -- updates

    std::string updateDir() const { return plat::str(plat::path(p.release) / L"update"); }

    // An update's leftovers: the files apply_update.py set aside because they were in use (this launcher's old exe,
    // the kit's Python), listed in update/old_files.txt; deleted now, or at a later start if still in use.
    void cleanUpdateLeftovers()
    {
        const fs::path list = plat::path(updateDir()) / L"old_files.txt";
        std::error_code ec;
        if (!fs::exists(list, ec))
            return;
        std::ifstream in(list);
        std::string line, kept;
        while (std::getline(in, line))
        {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            // Only what it set aside in this release folder.
            if (line.rfind(p.release, 0) != 0 || line.find(".tmb-old") == std::string::npos)
                continue;
            const fs::path file = plat::path(line);
            if (!fs::remove(file, ec) && fs::exists(file, ec))
                kept += line + "\n";
        }
        in.close();
        if (kept.empty())
        {
            fs::remove(list, ec);
            fs::remove(plat::path(updateDir()), ec); // only when empty (a stopped download's files stay)
        }
        else if (std::ofstream out{list, std::ios::trunc})
            out << kept;
    }

    bool updating() const
    {
        return updateStep == UpdateStep::Downloading || updateStep == UpdateStep::Installing || updateStep == UpdateStep::Restarting;
    }

    void startUpdate(const std::string &tag, const std::string &version)
    {
        if (updating() || building || gameRunning || checking || tag.empty() || version.empty())
            return;
        std::error_code ec;
        fs::create_directories(plat::path(updateDir()), ec);
        updateVersion = version;
        updateError.clear();
        updatePhase.clear();
        updateCancel = false;
        downloadFinished = false;
        updateDone = 0;
        updateTotal = 0;
        updateStep = UpdateStep::Downloading;
        if (downloader.joinable())
            downloader.join();
        const std::string name = releaseZipName(version);
        const std::string url = downloadPrefix + tag + "/" + name;
        const std::string zip = plat::str(plat::path(updateDir()) / plat::path(name));
        downloader = std::thread([this, url, zip]
                                 {
            const std::string agent = std::string("TMB-Launcher/") + kVersion;
            std::atomic<uint64_t> shaDone{0}, shaTotal{0};
            std::string error;
            const bool ok = plat::httpDownload(url + ".sha256", agent, zip + ".sha256", shaDone, shaTotal, updateCancel, error, 4096) &&
                            plat::httpDownload(url, agent, zip, updateDone, updateTotal, updateCancel, error);
            {
                std::lock_guard<std::mutex> lock(downloadMutex);
                downloadOk = ok;
                downloadError = error;
            }
            downloadFinished = true; });
    }

    void cancelUpdate()
    {
        if (updateStep == UpdateStep::Downloading)
            updateCancel = true;
    }

    void pollUpdate()
    {
        if (updateStep == UpdateStep::Downloading && downloadFinished)
        {
            downloader.join();
            bool ok;
            std::string error;
            {
                std::lock_guard<std::mutex> lock(downloadMutex);
                ok = downloadOk;
                error = downloadError;
            }
            if (!ok)
            {
                updateStep = updateCancel ? UpdateStep::Idle : UpdateStep::Failed;
                updateError = std::string(L("The download failed: ", "Le téléchargement a échoué : ")) + error + ".";
                return;
            }
            const std::string zip = plat::str(plat::path(updateDir()) / plat::path(releaseZipName(updateVersion)));
            const std::vector<std::string> args = {"-I", "-X", "utf8", plat::str(plat::path(p.source) / L"tools" / L"apply_update.py"),
                                                   "--zip", zip, "--sha256", zip + ".sha256", "--version", updateVersion,
                                                   "--install", p.release};
            updateDone = 0;
            updateTotal = 0;
            std::string startError;
            if (!installer.start(p.python, args, p.release, true, startError))
            {
                updateStep = UpdateStep::Failed;
                updateError = std::string(L("The update could not start: ", "La mise à jour n'a pas pu démarrer : ")) + startError;
                return;
            }
            updateStep = UpdateStep::Installing;
            return;
        }
        if (updateStep != UpdateStep::Installing)
            return;
        auto feed = [&](const std::string &line)
        {
            unsigned long long a = 0, b = 0;
            if (line.rfind("step ", 0) == 0)
            {
                updatePhase = line.substr(5);
                updateDone = 0;
                updateTotal = 0;
            }
            else if (line.rfind("progress ", 0) == 0 && std::sscanf(line.c_str() + 9, "%llu %llu", &a, &b) == 2)
            {
                updateDone = a;
                updateTotal = b;
            }
            else if (line.rfind("error ", 0) == 0)
                updateError = line.substr(6);
            else if (line.rfind("done ", 0) == 0)
                updatePhase = "done";
        };
        for (const std::string &line : installer.takeLines())
            feed(line);
        if (installer.running())
            return;
        installer.drain(2000);
        for (const std::string &line : installer.takeLines())
            feed(line);
        if (installer.exitCode() != 0 || updatePhase != "done")
        {
            updateStep = UpdateStep::Failed;
            if (updateError.empty())
                updateError = std::string(L("The update stopped (exit code ", "La mise à jour s'est arrêtée (code ")) +
                              std::to_string(installer.exitCode()) + ").";
            return;
        }
        // Installed: the new launcher (now at this exe's path) takes over, and offers Rebuild.
        plat::Process next;
        std::string startError;
        if (next.start(plat::exePath(), restartArgs, p.release, false, startError))
        {
            updateStep = UpdateStep::Restarting;
            quit = true;
            return;
        }
        updateStep = UpdateStep::Failed;
        updateError = std::string(L("Version ", "La version ")) + updateVersion +
                      L(" is installed: start the launcher again. ", " est installée : relancez le lanceur. ") + startError;
    }

    // The source's commit (source\release.ini, else the launcher's own) and the one the game was built from.
    void readStamps()
    {
        sourceCommit = iniValue(p.releaseIni, "commit");
        sourceVersion = iniValue(p.releaseIni, "version");
        if (sourceCommit.empty())
            sourceCommit = kCommit;
        builtCommit = iniValue(p.builtFrom, "commit");
        whatsNewVersion = sourceVersion.empty() ? std::string(kVersion) : sourceVersion;
        const fs::path r = plat::path(p.release);
        whatsNew = changelogSection(plat::str(r / L"CHANGELOG.md"), whatsNewVersion);
        if (whatsNew.empty())
            whatsNew = changelogSection(plat::str(r / L"source" / L"CHANGELOG.md"), whatsNewVersion);
    }

    // The code changed since the game was built (a new release unzipped over this one): offer Rebuild. A game built
    // before the stamp existed counts as changed when the source has one.
    bool codeChanged() const { return built() && !sourceCommit.empty() && builtCommit != sourceCommit; }

    bool built() const { return exists(p.gameExe) && exists(p.elf); }
    void saveConfig() { cfg.save(p.launcherIni); }

    std::vector<std::string> pythonArgs() const { return {"-I", "-X", "utf8", p.script}; }

    // -- enhanced textures

    std::string packDir() const { return plat::str(plat::path(p.user) / L"texture_pack"); }
    bool hasRealEsrgan() const
    {
#ifdef _WIN32
        const wchar_t *program = L"realesrgan-ncnn-vulkan.exe";
#else
        const wchar_t *program = L"realesrgan-ncnn-vulkan";
#endif
        return exists(plat::str(plat::path(p.kit) / L"realesrgan" / program)) &&
               exists(plat::str(plat::path(p.source) / L"tools" / L"tmb_texture_enhance.py"));
    }
    void countPack()
    {
        packFiles = 0;
        std::error_code ec;
        for (fs::directory_iterator it(plat::path(packDir()), ec), end; !ec && it != end; it.increment(ec))
            if (it->path().extension() == L".png")
                ++packFiles;
    }

    void startEnhance(bool remove)
    {
        if (enhancing || building)
            return;
        std::vector<std::string> args = {"-I", "-X", "utf8", plat::str(plat::path(p.source) / L"tools" / L"tmb_texture_enhance.py"),
                                         "--user", p.user};
        if (remove)
            args.push_back("--remove");
        else
            args.insert(args.end(), {"--game", p.game, "--kit", p.kit});
        enhanceStep.clear();
        enhanceError.clear();
        enhanceNotice.clear();
        enhanceDone = enhanceTotal = 0;
        enhanceFinished = false;
        std::string error;
        if (!enhancer.start(p.python, args, p.source, true, error))
        {
            enhanceError = std::string(L("It could not start: ", "Impossible de démarrer : ")) + error;
            return;
        }
        enhancing = true;
        enhanceRemoving = remove;
    }

    void cancelEnhance()
    {
        if (!enhancing)
            return;
        enhancer.kill();
        enhancing = false;
        enhanceNotice = L("Stopped. Make them again to go on where it stopped.",
                          "Arrêté. Relancez pour reprendre là où ça s'est arrêté.");
    }

    void pollEnhance()
    {
        if (!enhancing)
            return;
        auto feed = [&](const std::string &line)
        {
            unsigned long long a = 0, b = 0;
            if (line.rfind("step ", 0) == 0)
            {
                enhanceStep = line.substr(5);
                enhanceDone = enhanceTotal = 0;
            }
            else if (line.rfind("progress ", 0) == 0 && std::sscanf(line.c_str() + 9, "%llu %llu", &a, &b) == 2)
            {
                enhanceDone = a;
                enhanceTotal = b;
            }
            else if (line.rfind("error ", 0) == 0)
                enhanceError = line.substr(6);
            else if (line.rfind("done ", 0) == 0)
                enhanceFinished = true;
        };
        for (const std::string &line : enhancer.takeLines())
            feed(line);
        if (enhancer.running())
            return;
        enhancer.drain(2000);
        for (const std::string &line : enhancer.takeLines())
            feed(line);
        enhancing = false;
        countPack();
        if (enhancer.exitCode() == 0 && enhanceFinished)
        {
            enhanceNotice = enhanceRemoving ? L("Removed: the game uses its own textures.", "Supprimées : le jeu utilise ses propres textures.")
                                            : L("Done. The game uses them the next time it starts.",
                                                "Terminé. Le jeu les utilisera au prochain démarrage.");
            enhanceError.clear();
        }
        else if (enhanceError.empty())
            enhanceError = std::string(L("It stopped (exit code ", "Arrêt (code ")) + std::to_string(enhancer.exitCode()) + ").";
    }

    // -- the disc

    void pickDisc()
    {
        const std::string file = plat::pickDiscImage(win::nativeHandle(), L("Select your Twisted Metal: Black disc image",
                                                                        "Choisir l'image disque de Twisted Metal: Black"),
                                                     L("Disc images", "Images disque"), L("All files", "Tous les fichiers"));
        if (!file.empty())
            checkDisc(file);
    }

    // Writes the disc check's own words to <user>\logs\disc-check.log: the way to the log when it fails.
    void writeCheckLog(const std::string &text)
    {
        std::error_code ec;
        fs::create_directories(plat::path(p.logs), ec);
        discLog = plat::str(plat::path(p.logs) / L"disc-check.log");
        std::ofstream out(plat::path(discLog), std::ios::binary | std::ios::trunc);
        out << text;
    }

    void checkDisc(const std::string &file)
    {
        if (checking)
            return;
        std::vector<std::string> args = pythonArgs();
        args.insert(args.end(), {"--check", "--disc", file});
        std::string error;
        discError.clear();
        discErrorDetail.clear();
        discLog.clear();
        if (!checker.start(p.python, args, p.source, true, error))
        {
            discError = L("The disc could not be checked.", "Le disque n'a pas pu être vérifié.");
            discErrorDetail = error;
            writeCheckLog(std::string("The check could not start: ") + error + "\n");
            return;
        }
        checking = true;
        checkingPath = file;
    }

    void pollCheck()
    {
        if (!checking || checker.running())
            return;
        checker.drain(1000);
        std::string ok, err, raw;
        for (const std::string &line : checker.takeLines())
        {
            raw += line + "\n";
            if (line.rfind("OK", 0) == 0)
                ok = line;
            else if (line.rfind("ERROR verify ", 0) == 0)
                err = line.substr(13);
            else if (err.empty() && !line.empty() && line.rfind("INFO", 0) != 0)
                err = line;
        }
        checking = false;
        if (!ok.empty() && checker.exitCode() == 0)
        {
            cfg.disc = checkingPath; // a new disc: tmb_build's verify key changes, the rest follows
            saveConfig();
            phase = Phase::Ready;
            tab = Tab::Play;
            notice.clear();
            discLog.clear();
            return;
        }
        // In plain words, with tmb_build's own words under it and the check's log on disk (REVIEW_10 1). Only the
        // script's "not an ISO9660 disc image" is "not a PS2 disc image"; any other failure (a check that itself
        // failed, a truncated or unreadable file) is "could not be checked".
        if (err.empty())
            err = "tmb_build --check said nothing (exit code " + std::to_string(checker.exitCode()) + ")";
        discErrorDetail = err;
        discError = discErrorTitle(err);
        writeCheckLog(raw.empty() ? err + "\n" : raw);
    }

    // -- the build

    void startBuild()
    {
        if (building || cfg.disc.empty())
            return;
        std::vector<std::string> args = pythonArgs();
        args.insert(args.end(), {"--disc", cfg.disc, "--out", p.buildOut, "--game", p.game});
        model.reset(plat::now());
        std::string error;
        cancelled = false;
        runCounted = false;
        if (!cfg.buildPending)
            cfg.pendingSeconds = 0; // a new build, not a resumed one
        notice.clear();
        if (!builder.start(p.python, args, p.source, true, error))
        {
            model.errorStep = "verify";
            model.errorMessage = L("The build could not start: ", "La préparation n'a pas pu démarrer : ") + error;
            phase = Phase::Failed;
            return;
        }
        building = true;
        cfg.buildPending = true;
        saveConfig();
        phase = Phase::Building;
        tab = Tab::Play;
    }

    void cancelBuild()
    {
        if (!building)
            return;
        cancelled = true;
        builder.kill();
        countRun(plat::now()); // quitting during a build: pollBuild will not see the end
    }

    // This run's time into the unfinished build's total, once.
    void countRun(double now)
    {
        if (runCounted)
            return;
        runCounted = true;
        cfg.pendingSeconds += now - model.startedAt;
        saveConfig();
    }

    void pollBuild()
    {
        if (!building)
            return;
        const double t = plat::now();
        for (const std::string &line : builder.takeLines())
            model.feed(line, t);
        if (builder.running())
            return;
        builder.drain(2000);
        for (const std::string &line : builder.takeLines())
            model.feed(line, t);
        building = false;
        const long code = builder.exitCode();
        countRun(t);
        if (model.finished && code == 0)
        {
            // Every run of this build, a stop and a resume included.
            cfg.built = true;
            cfg.buildPending = false;
            cfg.lastBuildSeconds = cfg.pendingSeconds;
            cfg.pendingSeconds = 0;
            saveConfig();
            readStamps();
            phase = Phase::Ready;
            notice = std::string(L("The game is ready. Prepared in ", "Le jeu est prêt. Préparé en ")) + fmtDuration(cfg.lastBuildSeconds) + ".";
            noticeColor = ui::color::good;
            if (playAfterBuild && !codeChanged())
                play();
            playAfterBuild = false;
        }
        else if (cancelled)
        {
            playAfterBuild = false;
            phase = Phase::Ready;
            notice = L("Stopped. Preparing continues from there next time.",
                       "Arrêté. La préparation reprendra à partir de là.");
            noticeColor = ui::color::wip;
        }
        else
        {
            if (model.errorMessage.empty())
            {
                model.errorStep = model.current() >= 0 ? model.steps[model.current()].id : "";
                model.errorMessage = std::string(L("The build stopped unexpectedly (exit code ", "La préparation s'est arrêtée (code ")) +
                                     std::to_string(code) + ").";
            }
            playAfterBuild = false;
            phase = Phase::Failed;
        }
    }

    std::string stepLog() const
    {
        const std::string step = model.errorStep.empty() ? "verify" : model.errorStep;
        return plat::str(plat::path(p.buildLogs) / plat::path(step + ".log"));
    }

    std::string details() const
    {
        std::string out = std::string("TMB Launcher ") + kVersion + (*kCommit ? std::string(" (") + kCommit + ")" : "") + "\n";
        out += "Source: " + sourceVersion + " " + sourceCommit + ", game built from: " + builtCommit + "\n";
        out += "Step: " + model.errorStep + "\nMessage: " + model.errorMessage + "\n";
        out += "Disc: " + cfg.disc + "\nRelease folder: " + p.release + "\n\n--- tmb_build output ---\n";
        const size_t from = model.details.size() > 60 ? model.details.size() - 60 : 0;
        for (size_t i = from; i < model.details.size(); ++i)
            out += model.details[i] + "\n";
        std::ifstream log(plat::path(stepLog()));
        if (log)
        {
            std::vector<std::string> lines;
            std::string line;
            while (std::getline(log, line))
                lines.push_back(line);
            out += "\n--- " + fileName(stepLog()) + " (last lines) ---\n";
            for (size_t i = lines.size() > 60 ? lines.size() - 60 : 0; i < lines.size(); ++i)
                out += lines[i] + "\n";
        }
        return out;
    }

    // -- the game

    // The Play button. After an update the game folder still holds the old version's game: it is built again first
    // (only what changed), then started. Playing the old build would keep the bugs the update fixed.
    void playOrRebuild()
    {
        if (gameRunning || building || playWaiting || updating() || !built())
            return;
        if (!codeChanged())
        {
            play();
            return;
        }
        startBuild();
        playAfterBuild = building;
    }

    // PLAY: with a Discord log-in it asks for a pass and waits for it (see pollPlay) at most 5 s, then starts the game
    // either way. Without a log-in the game starts at once, as before (story, split screen, LAN).
    void play()
    {
        if (gameRunning || building || playWaiting || updating() || !built())
            return;
#ifdef TMB_LOGIN
        if (login && login->state().where == tw::net::Login::Where::In)
        {
            login->askPass();
            playWaiting = true;
            playWaitStart = plat::now();
            return;
        }
#endif
        startGame(std::string());
    }

    // In the launcher's loop while PLAY waits: take the pass when it is there; start at once when the fetch is over
    // (state().passing false) or after 5 s, either way.
    void pollPlay()
    {
        if (!playWaiting)
            return;
        std::string pass;
#ifdef TMB_LOGIN
        const bool got = login && login->takePass(pass);
        if (!got)
        {
            const bool passing = login && login->state().passing;
            if (passing && plat::now() - playWaitStart < 5.0)
                return;
        }
#endif
        playWaiting = false;
        startGame(pass);
    }

    // Starts the game. pass: the one-time pass from the log-in (empty: none). TMB_SERVER and TMB_PASS go into the
    // child's own environment block only, never into the launcher's environment or the arguments.
    void startGame(const std::string &pass)
    {
        crashesBefore.clear();
        for (const auto &f : plat::listFiles(p.crashes, ".txt"))
            crashesBefore.insert(f.first);
        crashReport.clear();
        gameProblem = false;
        launchError.clear();
        notice.clear();
        std::string error;
        // The game on BozoEngine: its ELF and disc image beside it (the packs too, found beside the ELF).
        std::vector<std::string> args{"--elf", p.elf, "--iso", p.iso};
        std::string name = cfg.playerName;
#ifdef TMB_LOGIN
        if (loggedIn())
            name = loginState().name; // the Discord name
#endif
        if (!name.empty())
        {
            args.push_back("--name");
            args.push_back(name);
        }
        // The player's own pedestrians switch (online and LAN matches only; offline stays retail).
        args.push_back("--pedestrians");
        args.push_back(cfg.pedestrians ? "1" : "0");
        plat::Process::Env env;
#ifdef TMB_LOGIN
        if (!loginServer.empty() && !pass.empty())
        {
            env.emplace_back("TMB_SERVER", loginServer);
            env.emplace_back("TMB_PASS", pass);
        }
#else
        (void)pass;
#endif
        if (!game.start(p.gameExe, args, p.game, false, error, env))
        {
            launchError = error;
            return;
        }
        gameRunning = true;
        win::hide();
        hidden = true;
    }

    // The game's own settings window (controls, video, memory cards), without the game.
    void openSettingsWindow()
    {
        if (gameRunning || building || updating() || !built())
            return;
        launchError.clear();
        std::string error;
        if (!game.start(p.gameExe, {"--settings"}, p.game, false, error, plat::Process::Env{}))
        {
            launchError = error;
            return;
        }
        for (const auto &f : plat::listFiles(p.crashes, ".txt"))
            crashesBefore.insert(f.first);
        gameRunning = true;
        win::hide();
        hidden = true;
    }

    void pollGame()
    {
        if (!gameRunning || game.running())
            return;
        gameRunning = false;
        gameExit = game.exitCode();
        uint64_t newest = 0;
        for (const auto &f : plat::listFiles(p.crashes, ".txt"))
            if (!crashesBefore.count(f.first) && f.second >= newest)
            {
                newest = f.second;
                crashReport = f.first;
            }
        gameProblem = crashReport.empty() && gameExit != 0;
        win::show();
        hidden = false;
    }
};

// ---- drawing ----

static void heading(const char *s, unsigned rgb = ui::color::ink)
{
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ui::glowText(pos, s, 30, rgb, 0.5f, true, 0.5f);
    ImGui::Dummy(ui::measure(s, 30, 0.5f, true));
}

static void gap(float px) { ImGui::Dummy(ImVec2(1, S(px))); }

static void drawRail(App &app, float H)
{
    ui::drawRailPanel(H);
    ui::glowText(ImVec2(S(28), S(38)), "Twisted", 34, ui::color::ink, 0.5f, true, 0.6f);
    ui::glowText(ImVec2(S(28), S(72)), "Engine", 34, ui::color::cross, 0.5f, true, 0.6f);

    const ImVec2 item(S(ui::railWidth) - S(1), S(50));
    if (app.phase == Phase::Incomplete || app.phase == Phase::Welcome)
    {
        // Nothing to go to yet: only the language.
        ImGui::SetCursorScreenPos(ImVec2(0, S(140)));
        if (ui::railItem(g_fr ? "English##lang" : "Français##lang", false, item))
        {
            g_fr = !g_fr;
            app.cfg.language = g_fr ? "fr" : "en";
            app.saveConfig();
        }
    }
    else
    {
        const char *names[3] = {L("Play", "Jouer"), L("Settings", "Réglages"), L("Maintenance", "Maintenance")};
        for (int i = 0; i < 3; ++i)
        {
            ImGui::SetCursorScreenPos(ImVec2(0, S(140) + S(54) * i));
            char id[64];
            std::snprintf(id, sizeof(id), "%s##tab%d", names[i], i);
            if (ui::railItem(id, static_cast<int>(app.tab) == i, item))
                app.tab = static_cast<Tab>(i);
        }
    }

    // The build's progress, seen from the other pages too; the changelog and the version.
    if (app.building && app.tab != Tab::Play)
    {
        char buf[96];
        std::snprintf(buf, sizeof(buf), L("Preparing\xE2\x80\xA6 %d %%", "Préparation\xE2\x80\xA6 %d %%"), static_cast<int>(app.model.fraction() * 100));
        ImGui::SetCursorScreenPos(ImVec2(S(28), H - S(132)));
        ui::text(buf, 16, ui::color::cross);
        ImGui::SetCursorScreenPos(ImVec2(S(28), H - S(106)));
        ui::progressBar(static_cast<float>(app.model.fraction()), ImVec2(S(ui::railWidth - 56), S(6)), app.time);
    }
    if (!app.whatsNew.empty())
    {
        ImGui::SetCursorScreenPos(ImVec2(S(26), H - S(80)));
        if (ui::button(L("What's new##whatsnew-footer", "Nouveautés##whatsnew-footer"), ImVec2(0, 0), ui::Kind::Quiet, true, 16))
            app.openWhatsNew = true;
    }
    std::string ver = std::string("Version ") + kVersion;
    if (*kCommit)
        ver += std::string("  \xC2\xB7  ") + std::string(kCommit).substr(0, 7);
    if (app.updates.get() == UpdateCheck::State::Available)
        ver = L("Update available", "Mise à jour disponible");
    ImGui::SetCursorScreenPos(ImVec2(S(28), H - S(46)));
    ui::text(ver.c_str(), 15, ui::color::inkFaint);
}

static void drawTitle(float x, float y)
{
    ui::glowText(ImVec2(x, y), "Twisted Metal: Black", 50, ui::color::ink, 0.5f, true, 0.7f);
}

static void noteBox(const char *title, const std::string &detail, unsigned rgb, float width);

// The disc check's error box and the way to its log (REVIEW_10 1).
static void drawDiscError(class App &app, float inner);

static void noteBox(const char *title, const std::string &detail, unsigned rgb, float width)
{
    // Measured first, then drawn: it sits inside a card, whose draw list is already split in channels.
    const float padX = S(18), padY = S(14), dot = S(20), wrap = width - 2 * padX - dot;
    const ImVec2 titleSz = ui::fonts.text->CalcTextSizeA(S(19), FLT_MAX, wrap, title);
    const ImVec2 detailSz = detail.empty() ? ImVec2(0, 0) : ui::fonts.mono->CalcTextSizeA(S(15), FLT_MAX, wrap, detail.c_str());
    const float h = padY * 2 + titleSz.y + (detail.empty() ? 0 : S(6) + detailSz.y);
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + width, a.y + h);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, b, IM_COL32(17, 13, 11, 225), S(4));
    dl->AddRectFilled(a, b, ui::rgba(rgb, 0.08f), S(4));
    dl->AddRectFilled(a, ImVec2(a.x + S(3), b.y), ui::rgba(rgb, 0.9f), S(2));
    dl->AddRect(a, b, ui::rgba(rgb, 0.30f), S(4), 0, S(1));
    dl->AddCircleFilled(ImVec2(a.x + padX + S(5), a.y + padY + S(19) * 0.5f), S(5), ui::rgba(rgb));
    dl->AddText(ui::fonts.text, S(19), ImVec2(a.x + padX + dot, a.y + padY), ui::rgba(rgb), title, nullptr, wrap);
    if (!detail.empty())
        dl->AddText(ui::fonts.mono, S(15), ImVec2(a.x + padX + dot, a.y + padY + titleSz.y + S(6)), ui::rgba(ui::color::inkDim),
                    detail.c_str(), nullptr, wrap);
    ImGui::Dummy(ImVec2(width, h));
}

static void drawDiscError(App &app, float inner)
{
    gap(6);
    noteBox(app.discError.c_str(), app.discErrorDetail, ui::color::early, inner);
    if (!app.discLog.empty() && exists(app.discLog))
    {
        gap(6);
        if (ui::button(L("Open log", "Ouvrir le journal"), ImVec2(0, S(40)), ui::Kind::Normal, true, 16))
            plat::open(app.discLog);
    }
}

static void drawWelcome(App &app, float inner)
{
    heading(L("Welcome", "Bienvenue"));
    gap(4);
    ui::textWrapped(L("This launcher turns your own copy of Twisted Metal: Black into a PC game. No game files "
                      "come with it: the game is built here, on your PC, from your disc.",
                      "Ce lanceur transforme votre propre copie de Twisted Metal: Black en jeu PC. Aucun fichier du jeu "
                      "n'est fourni : le jeu est construit ici, sur votre PC, à partir de votre disque."),
                    19, ui::color::ink, 0.92f);
    gap(2);
    ui::textWrapped(L("You need a disc image of the USA release (SCUS-97101): a .iso, or a .bin with its .cue. "
                      "The European disc is not supported.",
                      "Il vous faut une image disque de la version américaine (SCUS-97101) : un .iso, ou un .bin avec "
                      "son .cue. Le disque européen n'est pas pris en charge."),
                    19, ui::color::inkDim);
    gap(10);
    if (app.checking)
    {
        const ImVec2 c = ImGui::GetCursorScreenPos();
        ui::spinner(ImVec2(c.x + S(14), c.y + S(14)), 11, app.time);
        ImGui::SetCursorScreenPos(ImVec2(c.x + S(40), c.y + S(2)));
        ui::text(L("Checking the disc\xE2\x80\xA6", "Vérification du disque\xE2\x80\xA6"), 20, ui::color::ink);
        ui::text(fileName(app.checkingPath).c_str(), 16, ui::color::inkFaint);
    }
    else
    {
        if (ui::button(L("Select your disc image\xE2\x80\xA6", "Choisir votre image disque\xE2\x80\xA6"), ImVec2(0, S(56)),
                       ui::Kind::Primary, true, 21))
            app.pickDisc();
        ImGui::SetItemDefaultFocus();
    }
    if (!app.discError.empty())
        drawDiscError(app, inner);
}

static void drawBuilding(App &app, float inner)
{
    const BuildModel &m = app.model;
    heading(L("Preparing the game", "Préparation du jeu"));
    ui::textWrapped(L("This happens once. You can keep using your PC meanwhile.",
                      "Cela n'arrive qu'une fois. Vous pouvez continuer à utiliser votre PC."),
                    18, ui::color::inkDim);
    gap(8);
    const float fraction = static_cast<float>(m.fraction());
    const float barW = inner - S(90);
    ui::progressBar(fraction, ImVec2(barW, S(18)), app.time);
    ImGui::SameLine(0, S(16));
    char pct[16];
    std::snprintf(pct, sizeof(pct), "%d %%", static_cast<int>(fraction * 100));
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - S(6));
    ui::text(pct, 22, ui::color::ink);
    const double now = plat::now();
    std::string times = std::string(L("Elapsed ", "Écoulé ")) + fmtDuration(now - m.startedAt);
    const double left = m.secondsLeft(now);
    if (left >= 0)
    {
        // Ninja's count runs ahead of the time (the small files compile first): a margin.
        const int minutes = static_cast<int>(std::ceil(left * 1.3 / 60.0));
        char buf[96];
        if (minutes <= 1)
            std::snprintf(buf, sizeof(buf), "%s", L("about a minute left", "environ une minute restante"));
        else
            std::snprintf(buf, sizeof(buf), L("about %d min left", "environ %d min restantes"), minutes);
        times += std::string("  \xC2\xB7  ") + buf;
    }
    ui::text(times.c_str(), 17, ui::color::inkDim);
    gap(8);

    // The steps, in two columns.
    const float colW = (inner - S(20)) / 2;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float rowH = S(34);
    const int perCol = 5;
    for (size_t i = 0; i < m.steps.size(); ++i)
    {
        const BuildStep &s = m.steps[i];
        const float x = origin.x + (i < perCol ? 0 : colW + S(20));
        const float y = origin.y + rowH * (i % perCol);
        const int state = static_cast<int>(s.state);
        ui::statusDot(ImVec2(x + S(10), y + rowH / 2), state, app.time);
        const bool running = s.state == BuildStep::State::Running;
        const unsigned c = running ? ui::color::ink : s.state == BuildStep::State::Pending ? ui::color::inkFaint
                                                       : s.state == BuildStep::State::Failed ? ui::color::early
                                                                                             : ui::color::inkDim;
        ImDrawList *dl = ImGui::GetWindowDrawList();
        dl->AddText(ui::fonts.text, S(18), ImVec2(x + S(30), y + (rowH - S(18)) / 2 - S(2)), ui::rgba(c), stepTitle(s.id));
        char right[32] = "";
        if (running && s.percent > 0)
            std::snprintf(right, sizeof(right), "%d %%", s.percent);
        else if (s.state == BuildStep::State::Done && s.seconds >= 1)
            std::snprintf(right, sizeof(right), "%s", fmtDuration(s.seconds).c_str());
        else if (s.state == BuildStep::State::Skipped)
            std::snprintf(right, sizeof(right), "%s", L("done before", "déjà fait"));
        if (*right)
        {
            const float tw = ui::fonts.text->CalcTextSizeA(S(15), FLT_MAX, 0, right).x;
            dl->AddText(ui::fonts.text, S(15), ImVec2(x + colW - tw, y + (rowH - S(15)) / 2 - S(1)),
                        ui::rgba(running ? ui::color::cross : ui::color::inkFaint), right);
        }
    }
    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + rowH * perCol + S(10)));
    if (ui::button(app.cancelled ? L("Stopping\xE2\x80\xA6", "Arrêt\xE2\x80\xA6") : L("Stop", "Arrêter"), ImVec2(S(150), S(48)),
                   ui::Kind::Danger, !app.cancelled))
        app.cancelBuild();
    ImGui::SameLine(0, S(16));
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + S(12));
    ui::text(L("Stopping is safe: it continues from there next time.", "Arrêter est sans risque : la suite reprendra plus tard."),
             16, ui::color::inkFaint);
}

static void drawFailed(App &app, float inner)
{
    heading(L("Preparing stopped", "La préparation s'est arrêtée"), ui::color::early);
    gap(2);
    std::string at = std::string(L("At: ", "Étape : ")) + stepTitle(app.model.errorStep);
    ui::text(at.c_str(), 18, ui::color::inkDim);
    gap(4);
    const std::string &msg = app.model.errorMessage;
    const bool space = msg.find("free space") != std::string::npos || msg.find("No space") != std::string::npos;
    const bool gone = app.model.errorStep == "verify" && msg.find("does not exist") != std::string::npos;
    noteBox(space  ? L("The drive is full. Free some space and try again.", "Le disque est plein. Libérez de la place et réessayez.")
            : gone ? L("The disc image is no longer where it was. Select it again.",
                       "L'image disque n'est plus à son emplacement. Choisissez-la à nouveau.")
                   : L("Try again. If it stops at the same place, copy the details and send them to us.",
                       "Réessayez. Si cela s'arrête au même endroit, copiez les détails et envoyez-les nous."),
            msg, ui::color::early, inner);
    gap(10);
    if (ui::button(L("Try again", "Réessayer"), ImVec2(0, S(52)), ui::Kind::Primary))
        app.startBuild();
    ImGui::SetItemDefaultFocus();
    ImGui::SameLine(0, S(12));
    if (ui::button(L("Open log", "Ouvrir le journal"), ImVec2(0, S(52))))
        plat::open(exists(app.stepLog()) ? app.stepLog() : app.p.buildLogs);
    ImGui::SameLine(0, S(12));
    static double copiedAt = -10;
    if (ui::button(app.time - copiedAt < 2 ? L("Copied", "Copié") : L("Copy details", "Copier les détails"), ImVec2(0, S(52))))
    {
        ImGui::SetClipboardText(app.details().c_str());
        copiedAt = app.time;
    }
    ImGui::SameLine(0, S(12));
    if (ui::button(L("Change disc image", "Changer d'image disque"), ImVec2(0, S(52))))
        app.pickDisc();
}

// The player's name, saved in launcher.ini as it is typed (once it is valid). While logged in, the name comes from
// Discord: the field stays for LAN and shows that name, greyed, and is not used.
static void drawPlayerName(App &app)
{
    ui::text(L("Player name", "Nom du joueur"), 16, ui::color::inkDim);
    const std::string discord = app.discordName();
    if (!discord.empty())
    {
        char shown[64];
        std::snprintf(shown, sizeof(shown), "%s", discord.c_str());
        ImGui::SetNextItemWidth(S(310));
        ImGui::PushFont(ui::fonts.text, S(21));
        ImGui::BeginDisabled();
        ImGui::InputText("##player_name_discord", shown, sizeof(shown), ImGuiInputTextFlags_ReadOnly);
        ImGui::EndDisabled();
        ImGui::PopFont();
        ui::text(L("From Discord. Log out to choose a name for LAN.", "De Discord. Déconnectez-vous pour choisir un nom pour le LAN."), 15,
                 ui::color::inkFaint);
        return;
    }
    ImGui::SetNextItemWidth(S(310));
    ImGui::PushFont(ui::fonts.text, S(21));
    const bool edited = ImGui::InputTextWithHint("##player_name", L("Choose a name", "Choisissez un nom"), app.playerNameEdit,
                                                 sizeof(app.playerNameEdit),
                                                 ImGuiInputTextFlags_AutoSelectAll | ImGuiInputTextFlags_CharsNoBlank);
    ImGui::PopFont();
    const std::string typed = app.playerNameEdit;
    const bool valid = validPlayerName(typed);
    if (edited && valid)
    {
        app.cfg.playerName = typed;
        app.saveConfig();
    }
    ui::text(valid ? L("Other players will see this name when online opens.", "Les autres joueurs verront ce nom quand le jeu en ligne ouvrira.")
                   : L("3 to 16 letters, digits or -, starting with a letter or a digit.",
                       "3 à 16 lettres, chiffres ou -, en commençant par une lettre ou un chiffre."),
             15, valid || typed.empty() ? ui::color::inkFaint : ui::color::early);
}

// The Discord log-in on the Play page (net/login.h): one state and at most one main button, per State::where.
static void drawLogin(App &app, float inner)
{
    gap(12);
    ui::text(L("Online", "En ligne"), 16, ui::color::inkDim);
#ifdef TMB_LOGIN
    if (app.loginFake || app.login)
    {
        using Where = tw::net::Login::Where;
        const tw::net::Login::State s = app.loginState();
        auto act = [&app](const std::function<void(tw::net::Login &)> &f)
        {
            if (app.login)
                f(*app.login);
        };
        if (!s.notice.empty())
        {
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + inner);
            ui::textWrapped(s.notice.c_str(), 17, ui::color::inkDim); // as the server sent it
            ImGui::PopTextWrapPos();
            gap(2);
        }
        switch (s.where)
        {
        case Where::Checking:
            ui::text(L("Checking your log-in…", "Vérification de votre connexion…"), 17, ui::color::inkDim);
            break;
        case Where::Out:
            if (ui::button(L("LOG IN WITH DISCORD", "SE CONNECTER AVEC DISCORD"), ImVec2(S(310), S(48)), ui::Kind::Primary,
                           !app.gameRunning && !app.playWaiting, 19))
                act([](tw::net::Login &l) { l.start(); });
            break;
        case Where::Browser:
            ui::text(L("Waiting for your browser", "En attente de votre navigateur"), 17, ui::color::ink);
            gap(4);
            if (ui::button(L("CANCEL", "ANNULER"), ImVec2(S(180), S(44)), ui::Kind::Normal, true, 18))
                act([](tw::net::Login &l) { l.cancel(); });
            break;
        case Where::In:
        {
            const std::string who = std::string(L("Logged in as ", "Connecté en tant que ")) + s.name;
            ui::text(who.c_str(), 18, ui::color::good);
            gap(4);
            if (ui::button(L("LOG OUT", "SE DÉCONNECTER"), ImVec2(S(180), S(44)), ui::Kind::Normal, true, 18))
                act([](tw::net::Login &l) { l.logout(); });
            if (!s.news.empty())
            {
                gap(4);
                ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + inner);
                ui::textWrapped(s.news.c_str(), 16, ui::color::inkDim); // plain text, no links
                ImGui::PopTextWrapPos();
            }
            break;
        }
        case Where::Offline:
            if (ui::button(L("TRY AGAIN", "RÉESSAYER"), ImVec2(S(180), S(44)), ui::Kind::Normal, true, 18))
                act([](tw::net::Login &l) { l.retry(); });
            break;
        }
        if (!s.invite.empty() &&
            ui::button(L("JOIN OUR DISCORD SERVER", "REJOINDRE NOTRE SERVEUR DISCORD"), ImVec2(0, S(44)), ui::Kind::Normal, true, 18))
            plat::open(s.invite);
    }
    else
        ui::text(L("There is no server yet", "Il n'y a pas encore de serveur"), 17, ui::color::inkDim);
#else
    (void)app;
    (void)inner;
    ui::text(L("ONLINE needs Windows for now", "ONLINE nécessite Windows pour le moment"), 17, ui::color::inkDim);
#endif
}

static void drawReady(App &app, float inner)
{
    const bool built = app.built();
    if (built && !app.cfg.buildPending)
    {
        const bool stale = app.codeChanged();
        ui::text(stale ? L("Play rebuilds the game first, then starts it.", "Jouer reconstruit d'abord le jeu, puis le lance.")
                       : L("Ready to play.", "Prêt à jouer."),
                 21, stale ? ui::color::wip : ui::color::good);
        gap(6);
        if (ui::button(L("PLAY##play", "JOUER##play"), ImVec2(S(310), S(82)), ui::Kind::Primary,
                       !app.gameRunning && !app.playWaiting, 36))
            app.playOrRebuild();
        ImGui::SetItemDefaultFocus();
        gap(16);
        drawPlayerName(app);
        drawLogin(app, inner);
        gap(12);
        const std::string disc = std::string(L("Disc: ", "Disque : ")) + fileName(app.cfg.disc);
        ui::text(disc.c_str(), 16, ui::color::inkDim);
        gap(8);
        if (ui::button(L("CONTROLS AND VIDEO", "COMMANDES ET VIDÉO"), ImVec2(S(310), S(44)), ui::Kind::Normal, !app.gameRunning && !app.building && !app.updating(), 18))
            app.openSettingsWindow();
    }
    else
    {
        heading(app.cfg.buildPending ? L("Preparing was stopped", "La préparation a été interrompue")
                                     : L("Your disc is ready", "Votre disque est prêt"));
        std::string line = std::string(L("USA disc (SCUS-97101)", "Disque américain (SCUS-97101)")) + "  \xC2\xB7  " + fileName(app.cfg.disc);
        ui::text(line.c_str(), 17, ui::color::good);
        gap(4);
        ui::textWrapped(app.cfg.buildPending
                            ? L("It continues where it left off.", "Elle reprend là où elle s'était arrêtée.")
                            : L("The game is built once, from your disc. It takes a few minutes and about 10 GB of free space.",
                                "Le jeu est construit une seule fois, à partir de votre disque. Cela prend quelques minutes "
                                "et environ 10 Go d'espace libre."),
                        19, ui::color::ink, 0.92f);
        const double freeGb = plat::freeBytes(app.p.release) / 1073741824.0;
        if (freeGb > 0 && freeGb < 5)
        {
            char buf[160];
            std::snprintf(buf, sizeof(buf), L("Only %.1f GB free on this drive.", "Seulement %.1f Go libres sur ce disque."), freeGb);
            ui::text(buf, 17, ui::color::wip);
        }
        gap(10);
        if (!exists(app.cfg.disc))
        {
            noteBox(L("The disc image is no longer where it was. Select it again.",
                      "L'image disque n'est plus à son emplacement. Choisissez-la à nouveau."),
                    app.cfg.disc, ui::color::wip, inner);
            gap(8);
            if (ui::button(L("Select your disc image\xE2\x80\xA6", "Choisir votre image disque\xE2\x80\xA6"), ImVec2(0, S(56)), ui::Kind::Primary))
                app.pickDisc();
        }
        else
        {
            if (ui::button(app.cfg.buildPending ? L("Continue preparing", "Reprendre la préparation") : L("Prepare the game", "Préparer le jeu"),
                           ImVec2(S(300), S(64)), ui::Kind::Primary, true, 24))
                app.startBuild();
            ImGui::SetItemDefaultFocus();
        }
        if (app.checking)
            ui::text(L("Checking the disc\xE2\x80\xA6", "Vérification du disque\xE2\x80\xA6"), 17, ui::color::inkDim);
        if (!app.discError.empty())
            drawDiscError(app, inner);
    }
    if (!app.notice.empty())
    {
        gap(10);
        ui::text(app.notice.c_str(), 18, app.noticeColor);
    }
    if (built && !app.cfg.buildPending && app.codeChanged() && !app.building)
    {
        // A new release unzipped over this one: the game is still the old code until it is built again.
        gap(12);
        std::string what = app.sourceVersion.empty() ? std::string(L("New code is installed.", "Un nouveau code est installé."))
                                                     : std::string(L("Version ", "La version ")) + app.sourceVersion +
                                                           L(" is installed.", " est installée.");
        noteBox(what.c_str(),
                L("The game is built again before it starts (Play or Rebuild now): only what changed. Your saves and settings are kept.",
                  "Le jeu est reconstruit avant de démarrer (Jouer ou Reconstruire maintenant) : seul ce qui a changé. Vos sauvegardes et réglages sont conservés."),
                ui::color::wip, inner);
        gap(6);
        if (ui::button(L("Rebuild now", "Reconstruire maintenant"), ImVec2(0, S(48)), ui::Kind::Primary, !app.gameRunning))
            app.startBuild();
        if (!app.whatsNew.empty())
        {
            ImGui::SameLine(0, S(12));
            if (ui::button(L("What's new", "Nouveautés"), ImVec2(0, S(48))))
                app.openWhatsNew = true;
        }
    }
    std::string newVersion, page;
    // One note at a time (both do not fit the card at the window's smallest size): Rebuild first; the footer and
    // Maintenance still say a newer release is out.
    const bool rebuildShown = built && !app.cfg.buildPending && app.codeChanged() && !app.building;
    std::string newTag;
    if (app.updating())
    {
        // Downloading, then apply_update.py's steps, each with its bar.
        gap(12);
        const std::string what = std::string(L("Updating to version ", "Mise à jour vers la version ")) + app.updateVersion + "\xE2\x80\xA6";
        const uint64_t done = app.updateDone, total = app.updateTotal;
        char detail[160];
        if (app.updateStep == App::UpdateStep::Downloading)
            std::snprintf(detail, sizeof(detail), L("Downloading: %.0f of %.0f MB.", "Téléchargement : %.0f sur %.0f Mo."), done / 1e6, total / 1e6);
        else
            std::snprintf(detail, sizeof(detail), "%s",
                          app.updatePhase == "verify"    ? L("Checking the download.", "Vérification du téléchargement.")
                          : app.updatePhase == "extract" ? L("Unpacking.", "Décompression.")
                          : app.updatePhase == "install" ? L("Installing.", "Installation.")
                                                         : L("Finishing.", "Finalisation."));
        noteBox(what.c_str(), detail, ui::color::wip, inner);
        gap(6);
        ui::progressBar(total ? static_cast<float>(static_cast<double>(done) / static_cast<double>(total)) : 0.0f, ImVec2(inner, S(18)), app.time);
        if (app.updateStep == App::UpdateStep::Downloading)
        {
            gap(6);
            if (ui::button(L("Stop", "Arrêter"), ImVec2(0, S(48))))
                app.cancelUpdate();
        }
    }
    else if (!rebuildShown && app.updates.get(&newVersion, &page, nullptr, nullptr, &newTag) == UpdateCheck::State::Available &&
             newVersion != app.sourceVersion)
    {
        gap(12);
        const bool failed = app.updateStep == App::UpdateStep::Failed;
        std::string what = std::string(L("Version ", "La version ")) + newVersion + L(" is available.", " est disponible.");
        noteBox(what.c_str(),
                failed ? app.updateError
                       : std::string(L("Update downloads and installs it here, then the launcher restarts and Rebuild prepares the game again "
                                       "(only what changed). Your saves and settings stay.",
                                       "Mettre à jour la télécharge et l'installe ici, puis le lanceur redémarre et Reconstruire prépare "
                                       "à nouveau le jeu (seulement ce qui a changé). Vos sauvegardes et réglages restent.")),
                failed ? ui::color::early : ui::color::cross, inner);
        gap(6);
        if (ui::button(failed ? L("Try again", "Réessayer") : L("Update", "Mettre à jour"), ImVec2(0, S(48)), ui::Kind::Primary,
                       !app.building && !app.gameRunning))
            app.startUpdate(newTag, newVersion);
        ImGui::SameLine(0, S(12));
        if (ui::button(L("Open the release page", "Ouvrir la page de la version"), ImVec2(0, S(48))))
            plat::open(page);
    }
    if (!app.crashReport.empty() || app.gameProblem || !app.launchError.empty())
    {
        gap(10);
        std::string detail = !app.crashReport.empty() ? app.crashReport : !app.launchError.empty() ? app.launchError
                                                                                                      : "exit code " + std::to_string(app.gameExit);
        noteBox(!app.launchError.empty() ? L("The game could not start.", "Le jeu n'a pas pu démarrer.")
                                         : L("The game closed unexpectedly.", "Le jeu s'est fermé de façon inattendue."),
                detail, ui::color::early, inner);
        gap(8);
        if (!app.crashReport.empty())
        {
            if (ui::button(L("Open crash report", "Ouvrir le rapport de plantage"), ImVec2(0, S(48)), ui::Kind::Danger))
                plat::open(app.crashReport);
            ImGui::SameLine(0, S(12));
        }
        if (ui::button(L("Open log", "Ouvrir le journal"), ImVec2(0, S(48))))
            plat::open(app.p.logs);
    }
}

// Enhanced textures: make (or remove) the AI texture pack, and turn it on or off (video.ini's texture_pack).
static void drawEnhancedTextures(App &app, float inner)
{
    if (app.packFiles < 0)
        app.countPack();
    ui::text(L("Enhanced textures (AI)", "Textures améliorées (IA)"), 17, ui::color::inkFaint);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + inner);
    ui::textWrapped(L("Every arena and car upscaled with Real-ESRGAN, on this PC, from your own disc: about 15 minutes "
                      "(up to an hour on older graphics cards), 700 MB, Vulkan needed. Nothing is downloaded or sent.",
                      "Chaque arène et véhicule agrandis avec Real-ESRGAN, sur ce PC, depuis votre disque : environ 15 minutes "
                      "(jusqu'à une heure sur les cartes anciennes), 700 Mo, Vulkan requis. Rien n'est téléchargé ni envoyé."),
                    15, ui::color::inkDim);
    ImGui::PopTextWrapPos();
    gap(6);
    if (app.enhancing)
    {
        const char *what = app.enhanceRemoving               ? L("Removing\xE2\x80\xA6", "Suppression\xE2\x80\xA6")
                           : app.enhanceStep == "dump"       ? L("Reading the textures of every arena and car\xE2\x80\xA6",
                                                                 "Lecture des textures de chaque arène et véhicule\xE2\x80\xA6")
                           : app.enhanceStep == "upscale"    ? L("Upscaling with Real-ESRGAN\xE2\x80\xA6", "Agrandissement avec Real-ESRGAN\xE2\x80\xA6")
                           : app.enhanceStep == "finish"     ? L("Writing the textures\xE2\x80\xA6", "Écriture des textures\xE2\x80\xA6")
                                                             : L("Preparing\xE2\x80\xA6", "Préparation\xE2\x80\xA6");
        ui::text(what, 17, ui::color::ink);
        ui::progressBar(app.enhanceTotal ? static_cast<float>(static_cast<double>(app.enhanceDone) / static_cast<double>(app.enhanceTotal)) : 0.0f,
                        ImVec2(inner, S(14)), app.time);
        if (!app.enhanceRemoving && ui::button(L("Stop##enhance", "Arrêter##enhance"), ImVec2(S(160), S(36)), ui::Kind::Danger, true, 17))
            app.cancelEnhance();
        return;
    }
    const bool ready = app.built() && !app.building && !app.gameRunning && app.hasRealEsrgan();
    if (ui::button(app.packFiles > 0 ? L("Make again##enhance", "Refaire##enhance") : L("Make enhanced textures##enhance", "Créer les textures améliorées##enhance"),
                   ImVec2(app.packFiles > 0 ? S(130) : S(290), S(36)), app.packFiles > 0 ? ui::Kind::Normal : ui::Kind::Primary, ready, 17))
        app.startEnhance(false);
    if (app.packFiles > 0)
    {
        ImGui::SameLine(0, S(10));
        if (ui::button(L("Remove##enhance", "Supprimer##enhance"), ImVec2(S(130), S(36)), ui::Kind::Normal, !app.gameRunning, 17))
            app.startEnhance(true);
        ImGui::SameLine(0, S(12));
        const bool on = !app.video.texturePackOff();
        char id[96];
        std::snprintf(id, sizeof(id), "%s##packon", on ? L("In the game: on", "Dans le jeu : oui") : L("In the game: off", "Dans le jeu : non"));
        if (ui::pill(id, on, 17))
        {
            app.video.setTexturePackOff(on);
            app.video.save(app.p.videoIni);
            app.video.exists = true;
        }
    }
    if (!app.hasRealEsrgan())
        ui::text(L("This release's build kit has no Real-ESRGAN.", "Le kit de cette version n'a pas Real-ESRGAN."), 15, ui::color::inkFaint);
    else if (!app.built())
        ui::text(L("Prepare the game first.", "Préparez d'abord le jeu."), 15, ui::color::inkFaint);
    else if (app.packFiles > 0 && app.enhanceError.empty() && app.enhanceNotice.empty()) // a result replaces the count
    {
        const std::string count = std::to_string(app.packFiles) + L(" enhanced textures, in your user folder.",
                                                                    " textures améliorées, dans votre dossier utilisateur.");
        ui::text(count.c_str(), 15, ui::color::inkFaint);
    }
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + inner);
    if (!app.enhanceError.empty())
        ui::textWrapped(app.enhanceError.c_str(), 15, ui::color::early);
    else if (!app.enhanceNotice.empty())
        ui::textWrapped(app.enhanceNotice.c_str(), 15, ui::color::good);
    ImGui::PopTextWrapPos();
}

#ifdef TMB_LOGIN
// The Server heading of Settings (REVIEW_10 1): the player's own server line in <user>\server.txt, used before the
// package's online\server.txt. Only "from the package" or "your own line" is shown, never the address (people send
// screenshots); the input field is masked and cleared after use.
static void drawServerSettings(App &app, float inner)
{
    ui::text(L("Server", "Serveur"), 17, ui::color::inkFaint);
    const char *what = app.loginOwn ? L("From your own line", "Votre propre ligne")
                       : app.loginPackage ? L("From the package", "Celle du paquet")
                                          : L("There is no server line yet.", "Il n'y a pas encore de ligne serveur.");
    ui::text(what, 16, app.loginOwn || app.loginPackage ? ui::color::inkDim : ui::color::inkFaint);
    gap(4);
    ImGui::SetNextItemWidth(S(230));
    ImGui::PushFont(ui::fonts.text, S(17));
    const bool entered = ImGui::InputTextWithHint("##server_line", L("Paste a server line", "Collez une ligne serveur"), app.serverEdit,
                                                  sizeof(app.serverEdit), ImGuiInputTextFlags_Password | ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::PopFont();
    ImGui::SameLine(0, S(8));
    const bool use = ui::button(L("Use this line", "Utiliser cette ligne"), ImVec2(0, S(36)), ui::Kind::Normal, app.serverEdit[0] != '\0', 16) ||
                     (entered && app.serverEdit[0] != '\0');
    if (use)
    {
        std::string line = app.serverEdit;
        const size_t first = line.find_first_not_of(" \t\r\n");
        const size_t last = line.find_last_not_of(" \t\r\n");
        line = first == std::string::npos ? std::string() : line.substr(first, last - first + 1);
        if (!line.empty())
        {
            app.setServerLine(line, true);
            line.assign(line.size(), '\0');
        }
        std::memset(app.serverEdit, 0, sizeof(app.serverEdit)); // the address stays in no screenshot
    }
    if (app.loginOwn)
    {
        if (ui::button(L("Use the package's line", "Utiliser la ligne du paquet"), ImVec2(0, S(34)), ui::Kind::Normal, true, 15))
            app.setServerLine(std::string(), false);
    }
    ui::textWrapped(L("Kept in your user folder, used before the one from the package. Another fingerprint is another "
                      "server: the kept log-in is forgotten.",
                      "Gardée dans votre dossier utilisateur, utilisée avant celle du paquet. Une autre empreinte est un "
                      "autre serveur : la connexion gardée est oubliée."),
                    15, ui::color::inkFaint);
    if (!app.serverNotice.empty())
        ui::textWrapped(app.serverNotice.c_str(), 15, ui::color::inkDim);
    (void)inner;
}
#endif

static void drawSettings(App &app, float inner)
{
    heading(L("Settings", "Réglages"));
    gap(2);
    ui::textWrapped(L("Controls, video, sound and memory cards have a window of their own.",
                      "Les commandes, la vidéo, le son et les cartes mémoire ont leur propre fenêtre."),
                    18, ui::color::inkDim);
    gap(10);
    const ImVec2 columns = ImGui::GetCursorPos();
    const float half = inner * 0.5f; // each column
    if (ui::button(L("CONTROLS AND VIDEO", "COMMANDES ET VIDÉO"), ImVec2(S(310), S(44)), ui::Kind::Normal, !app.gameRunning && !app.building && !app.updating(), 18))
        app.openSettingsWindow();
    if (!app.built())
        ui::text(L("Prepare the game first.", "Préparez d'abord le jeu."), 15, ui::color::inkFaint);
    const float leftBottom = ImGui::GetCursorPosY();
    ImGui::SetCursorPos(ImVec2(columns.x + half + S(12), columns.y));
    ImGui::BeginGroup();
    drawEnhancedTextures(app, half - S(12));
#ifdef TMB_LOGIN
    gap(12);
    drawServerSettings(app, half - S(12));
#endif
    ImGui::EndGroup();
    ImGui::SetCursorPos(ImVec2(columns.x, std::max(leftBottom, ImGui::GetItemRectMax().y - ImGui::GetWindowPos().y + ImGui::GetScrollY())));
    gap(12);
    ui::text(L("Launcher", "Lanceur"), 17, ui::color::inkFaint);
    if (ui::pill("English##en", !g_fr, 18))
    {
        g_fr = false;
        app.cfg.language = "en";
        app.saveConfig();
    }
    ImGui::SameLine(0, S(8));
    if (ui::pill("Français##fr", g_fr, 18))
    {
        g_fr = true;
        app.cfg.language = "fr";
        app.saveConfig();
    }
    ImGui::SameLine(0, S(28));
    char id[96];
    std::snprintf(id, sizeof(id), "%s##motion", app.cfg.motion ? L("Background motion: on", "Animation du fond : oui")
                                                               : L("Background motion: off", "Animation du fond : non"));
    if (ui::pill(id, app.cfg.motion, 18))
    {
        app.cfg.motion = !app.cfg.motion;
        app.saveConfig();
    }
    ImGui::SameLine(0, S(12));
    char updId[96];
    std::snprintf(updId, sizeof(updId), "%s##updates", app.cfg.updateCheck ? L("Look for updates: on", "Mises à jour : oui") : L("Look for updates: off", "Mises à jour : non"));
    if (ui::pill(updId, app.cfg.updateCheck, 18))
    {
        app.cfg.updateCheck = !app.cfg.updateCheck;
        app.saveConfig();
    }
    gap(4);
    char pedId[96];
    std::snprintf(pedId, sizeof(pedId), "%s##pedestrians",
                  app.cfg.pedestrians ? L("Pedestrians: on", "Piétons : oui") : L("Pedestrians: off", "Piétons : non"));
    if (ui::pill(pedId, app.cfg.pedestrians, 18))
    {
        app.cfg.pedestrians = !app.cfg.pedestrians;
        app.saveConfig();
    }
    gap(2);
    ui::text(L("Pedestrians are for your online and LAN matches only. Offline games stay as in the original.",
               "Les piétons concernent vos parties en ligne et en LAN seulement. Hors ligne, rien ne change."),
             15, ui::color::inkFaint);
    (void)inner;
}

static void drawMaintenance(App &app, float inner)
{
    heading(L("Maintenance", "Maintenance"));
    gap(6);
    const float bw = S(236);
    auto row = [&](const char *label, const char *what, bool enabled, ui::Kind kind = ui::Kind::Normal)
    {
        // Fixed rows (the button's height and a small gap, more only when the text wraps): six rows fit the card at
        // the window's smallest size.
        const float y0 = ImGui::GetCursorPosY();
        const bool pressed = ui::button(label, ImVec2(bw, S(42)), kind, enabled, 18);
        ImGui::SameLine(0, S(18));
        ImGui::SetCursorPosY(y0 + S(9));
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + inner - bw - S(20));
        ui::textWrapped(what, 17, ui::color::inkDim);
        ImGui::PopTextWrapPos();
        const float textBottom = ImGui::GetCursorPosY();
        ImGui::SetCursorPosY(std::max(y0 + S(42), textBottom - ImGui::GetStyle().ItemSpacing.y));
        ImGui::Dummy(ImVec2(1, 0));
        return pressed;
    };
    const bool idle = !app.building && !app.gameRunning && !app.cfg.disc.empty();
    if (row(L("Rebuild", "Reconstruire"), L("Builds the game again after its code changed (only what changed).",
                                            "Reconstruit le jeu après un changement de code (seulement ce qui a changé)."),
            idle))
        app.startBuild();
    if (row(L("Change disc image", "Changer d'image disque"), L("Use another copy of your disc.", "Utiliser une autre copie de votre disque."),
            !app.building))
        app.pickDisc();
    std::string saves = std::string(L("Memory cards and settings: ", "Cartes mémoire et réglages : ")) + app.p.user;
    if (row(L("Open saves folder", "Dossier des sauvegardes"), saves.c_str(), true))
        plat::open(app.p.user);
    if (row(L("Open game logs", "Journaux du jeu"), L("What the game wrote, and crash reports.", "Ce que le jeu a écrit, et les rapports de plantage."),
            true))
        plat::open(exists(app.p.logs) ? app.p.logs : app.p.user);
    if (row(L("Open build logs", "Journaux de préparation"), L("One file per step of preparing the game.", "Un fichier par étape de la préparation."),
            exists(app.p.buildLogs)))
        plat::open(app.p.buildLogs);
    std::string version, page, error;
    bool byHand = false;
    const UpdateCheck::State st = app.updates.get(&version, &page, &error, &byHand);
    std::string status = std::string(L("This is version ", "Version installée : ")) + kVersion + ".";
    if (st == UpdateCheck::State::Running)
        status += L(" Checking\xE2\x80\xA6", " Vérification\xE2\x80\xA6");
    else if (st == UpdateCheck::State::Available)
        status += std::string(L(" Version ", " La version ")) + version + L(" is available (Play tab).", " est disponible (onglet Jouer).");
    else if (st == UpdateCheck::State::Latest)
        status += L(" It is the latest.", " C'est la plus récente.");
    else if (st == UpdateCheck::State::Failed && byHand)
        status += std::string(L(" Could not check: ", " Vérification impossible : ")) + error + ".";
    if (row(L("Check for updates", "Vérifier les mises à jour"), status.c_str(), st != UpdateCheck::State::Running))
        app.updates.start(app.updateUrl, true);
}

static void drawIncomplete(App &app)
{
    heading(L("Some files are missing", "Des fichiers manquent"), ui::color::early);
    gap(4);
    std::string text = app.missingPython
                           ? std::string(L("Python 3 is not installed. Install your distribution's python3 package, then start "
                                           "the launcher again.",
                                           "Python 3 n'est pas installé. Installez le paquet python3 de votre distribution, puis "
                                           "relancez le lanceur."))
                           : std::string(L("The launcher did not find ", "Le lanceur ne trouve pas ")) + app.missingPart +
                                 L(" next to it. Unzip the whole download again, keeping its folders together.",
                                   " à côté de lui. Décompressez à nouveau tout le téléchargement, en gardant ses dossiers ensemble.");
    ui::textWrapped(text.c_str(), 19, ui::color::ink);
    ui::text(app.p.release.c_str(), 15, ui::color::inkFaint);
}

static void drawFrame(App &app)
{
    const float W = static_cast<float>(win::width()), H = static_cast<float>(win::height());
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2(W, H));
    ImGui::Begin("##root", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoBringToFrontOnFocus);
    drawRail(app, H);
    // The page: open (on the background) for playing, on a plate for reading and settings.
    const float gutter = S(46), left = S(ui::railWidth) + gutter;
    const float cardW = std::min(W - left - gutter, S(860));
    const bool play = app.tab == Tab::Play || app.phase == Phase::Welcome || app.phase == Phase::Incomplete;
    const bool open = app.tab == Tab::Play && app.phase == Phase::Ready && app.built() && !app.cfg.buildPending;
    if (play)
        drawTitle(left, S(46));
    const float pad = open ? 0 : 30;
    const float inner = cardW - 2 * S(pad);
    ImGui::SetCursorScreenPos(ImVec2(left, play ? S(open ? 122 : 130) : S(46)));
    if (open)
        ImGui::BeginGroup();
    else
        ui::beginCard(cardW, pad);
    switch (app.phase)
    {
    case Phase::Incomplete:
        drawIncomplete(app);
        break;
    case Phase::Welcome:
        drawWelcome(app, inner);
        break;
    default:
        if (app.tab == Tab::Settings)
            drawSettings(app, inner);
        else if (app.tab == Tab::Maintenance)
            drawMaintenance(app, inner);
        else if (app.phase == Phase::Building)
            drawBuilding(app, inner);
        else if (app.phase == Phase::Failed)
            drawFailed(app, inner);
        else
            drawReady(app, inner);
        break;
    }
    if (open)
        ImGui::EndGroup();
    else
        ui::endCard();

    // Credit to The Bozos (no link to their pages).
    ImGui::SetCursorScreenPos(ImVec2(left, H - S(46)));
    ui::text(kCredit, 15, ui::color::inkFaint);

    // Esc: back to Play from the other tabs.
    if (ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) && app.tab != Tab::Play)
        app.tab = Tab::Play;

    // Closing while the build runs: ask.
    if (app.wantQuit)
    {
        ImGui::OpenPopup("##quit");
        app.wantQuit = false;
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(28), S(24)));
    ImGui::SetNextWindowPos(ImVec2(W / 2, H / 2), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("##quit", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize))
    {
        heading(L("Stop preparing and quit?", "Arrêter la préparation et quitter ?"));
        ui::text(L("It continues from there next time.", "Elle reprendra à partir de là."), 18, ui::color::inkDim);
        gap(8);
        if (ui::button(L("Keep going", "Continuer"), ImVec2(S(200), S(48)), ui::Kind::Primary))
            ImGui::CloseCurrentPopup();
        ImGui::SetItemDefaultFocus();
        ImGui::SameLine(0, S(12));
        if (ui::button(L("Stop and quit", "Arrêter et quitter"), ImVec2(S(220), S(48)), ui::Kind::Danger))
        {
            app.cancelBuild();
            app.quit = true;
        }
        ImGui::EndPopup();
    }

    // "What's new": the changelog's section for the installed version (shipped CHANGELOG.md), as plain text.
    if (app.openWhatsNew)
    {
        ImGui::OpenPopup("##whatsnew");
        app.openWhatsNew = false;
    }
    ImGui::SetNextWindowPos(ImVec2(W / 2, H / 2), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    const float popupW = std::min(W - 2 * S(40), S(820));
    ImGui::SetNextWindowSize(ImVec2(popupW, 0));
    if (ImGui::BeginPopupModal("##whatsnew", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize))
    {
        const std::string title = std::string(L("What's new in ", "Nouveautés de la version ")) + app.whatsNewVersion;
        heading(title.c_str());
        const float boxW = popupW - 2 * S(28);
        ImGui::BeginChild("##whatsnew-text", ImVec2(boxW, std::min(H - S(260), S(420))), ImGuiChildFlags_None);
        ImGui::PushTextWrapPos(boxW - S(16));
        // Lines, a bullet's indented continuation lines joined to it (the text wraps to the box instead).
        std::vector<std::string> lines;
        for (size_t at = 0; at <= app.whatsNew.size();)
        {
            size_t end = app.whatsNew.find('\n', at);
            if (end == std::string::npos)
                end = app.whatsNew.size();
            std::string line = app.whatsNew.substr(at, end - at);
            at = end + 1;
            const size_t text = line.find_first_not_of(' ');
            if (text != std::string::npos && text >= 2 && !lines.empty() && !lines.back().empty())
                lines.back() += " " + line.substr(text);
            else
                lines.push_back(text == std::string::npos ? std::string() : line);
        }
        for (std::string &line : lines)
        {
            if (line.empty())
            {
                gap(4);
                continue;
            }
            if (line.rfind("### ", 0) == 0)
            {
                gap(4);
                ui::text(plainMarkdown(line.substr(4)).c_str(), 19, ui::color::cross);
                continue;
            }
            if (line.rfind("- ", 0) == 0)
                line = "\xE2\x80\xA2 " + line.substr(2);
            ui::textWrapped(plainMarkdown(line).c_str(), 17, ui::color::ink);
        }
        ImGui::PopTextWrapPos();
        ImGui::EndChild();
        gap(8);
        if (ui::button(L("Close", "Fermer"), ImVec2(S(160), S(44)), ui::Kind::Primary) || ImGui::IsKeyPressed(ImGuiKey_Escape))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    ImGui::End();
}

// ---- the selftest ----

struct Selftest
{
    std::string iso, shots, wrong;
    bool errorDemo = false, cancel = false, screensOnly = false, rebuildTest = false, enhanceOnly = false;
    bool failed = false;
    double playSeconds = 40, crashSeconds = 0;
    std::FILE *log = nullptr;

    struct Step
    {
        std::string name;
        std::function<bool(App &, double)> run; // (app, seconds in this step) -> done
    };
    std::vector<Step> steps;
    size_t index = 0;
    double stepStart = 0;
    double buildStart = 0;

    void say(const char *fmt, const std::string &a = "", const std::string &b = "")
    {
        if (!log)
            return;
        std::fprintf(log, "[%8.1f] ", plat::now() - t0);
        std::fprintf(log, fmt, a.c_str(), b.c_str());
        std::fputc('\n', log);
        std::fflush(log);
    }
    double t0 = 0;

    // A step that takes a screenshot once the screen has settled.
    Step shot(const std::string &name, double settle = 0.8)
    {
        return {"shot " + name, [this, name, settle, asked = false](App &app, double t) mutable
                {
                    if (t < settle)
                        return false;
                    if (!asked)
                    {
                        app.pendingShot = plat::str(plat::path(shots) / plat::path(name + ".png"));
                        asked = true;
                        return false;
                    }
                    if (!app.pendingShot.empty())
                        return false;
                    say("screenshot %s", name);
                    return true;
                }};
    }

    // --enhance (a test): Settings, then Make enhanced textures, its progress and its end, then quit.
    void buildEnhance()
    {
        steps.push_back({"settings", [](App &app, double) { app.tab = Tab::Settings; return true; }});
        steps.push_back(shot("e1-settings", 0.5));
        steps.push_back({"make", [this](App &app, double)
                         {
                             app.startEnhance(false);
                             say("enhance started: %s", app.enhancing ? "yes" : app.enhanceError);
                             return true;
                         }});
        steps.push_back({"dumping", [](App &app, double t) { return (app.enhanceStep == "dump" && app.enhanceDone > 0) || !app.enhancing || t > 600; }});
        steps.push_back(shot("e2-dumping"));
        steps.push_back({"upscaling", [](App &app, double t) { return app.enhanceStep == "upscale" || !app.enhancing || t > 3600; }});
        steps.push_back(shot("e3-upscaling", 3.0));
        steps.push_back({"finished", [](App &app, double t) { return !app.enhancing || t > 3600; }});
        steps.push_back(shot("e4-done", 0.5));
        steps.push_back({"quit", [this](App &app, double)
                         {
                             say("enhance: %s textures, %s", std::to_string(app.packFiles), app.enhanceError.empty() ? "ok: " + app.enhanceNotice : "error: " + app.enhanceError);
                             app.quit = true;
                             return true;
                         }});
    }

    // --screens: the three tabs as they are now (a layout check at a --ui-scale), then quit.
    void buildScreens()
    {
        steps.push_back({"settle", [](App &, double t) { return t > 0.6; }});
        steps.push_back(shot("s1-play", 0.5));
        steps.push_back({"settings", [](App &app, double) { app.tab = Tab::Settings; return true; }});
        steps.push_back(shot("s2-settings"));
        steps.push_back({"maintenance", [](App &app, double) { app.tab = Tab::Maintenance; return true; }});
        steps.push_back(shot("s3-maintenance"));
        steps.push_back({"french", [](App &app, double) { g_fr = true; app.tab = Tab::Play; return true; }});
        steps.push_back(shot("s4-play-fr"));
        steps.push_back({"french maintenance", [](App &app, double) { app.tab = Tab::Maintenance; return true; }});
        steps.push_back(shot("s5-maintenance-fr"));
        steps.push_back({"what's new", [](App &app, double)
                         {
                             g_fr = false;
                             app.tab = Tab::Play;
                             app.openWhatsNew = !app.whatsNew.empty();
                             return true;
                         }});
        steps.push_back(shot("s6-whats-new"));
#ifdef TMB_LOGIN
        // The log-in card of the Play page, with a made-up state for each Where (no server, no pass fetched).
        steps.push_back({"log in out", [](App &app, double)
                         {
                             ImGui::ClosePopupsOverWindow(nullptr, false);
                             g_fr = false;
                             app.tab = Tab::Play;
                             app.loginFake = true;
                             app.loginFakeState = {};
                             app.loginFakeState.where = tw::net::Login::Where::Out;
                             return true;
                         }});
        steps.push_back(shot("s6-login-out"));
        steps.push_back({"log in browser", [](App &app, double)
                         {
                             app.loginFakeState = {};
                             app.loginFakeState.where = tw::net::Login::Where::Browser;
                             return true;
                         }});
        steps.push_back(shot("s6-login-browser"));
        steps.push_back({"log in in", [](App &app, double)
                         {
                             app.loginFakeState = {};
                             app.loginFakeState.where = tw::net::Login::Where::In;
                             app.loginFakeState.name = "Arkada64";
                             app.loginFakeState.news = "Testers: thank you for helping. Please write what went wrong in a report.";
                             return true;
                         }});
        steps.push_back(shot("s6-login-in"));
        steps.push_back({"log in offline", [](App &app, double)
                         {
                             app.loginFakeState = {};
                             app.loginFakeState.where = tw::net::Login::Where::Offline;
                             app.loginFakeState.notice = "The server does not answer.";
                             app.loginFakeState.invite = "https://discord.gg/twisted";
                             return true;
                         }});
        steps.push_back(shot("s6-login-offline"));
        steps.push_back({"log in checking", [](App &app, double)
                         {
                             app.loginFakeState = {};
                             app.loginFakeState.where = tw::net::Login::Where::Checking;
                             return true;
                         }});
        steps.push_back(shot("s6-login-checking"));
        steps.push_back({"log in in french", [](App &app, double)
                         {
                             g_fr = true;
                             app.loginFakeState = {};
                             app.loginFakeState.where = tw::net::Login::Where::In;
                             app.loginFakeState.name = "Arkada64";
                             app.loginFakeState.news = "Testeurs : merci de votre aide. Écrivez ce qui a mal tourné dans un rapport.";
                             return true;
                         }});
        steps.push_back(shot("s6-login-in-fr"));
#endif
        // The pages of a first run, with made-up progress (nothing is built or changed).
        steps.push_back({"welcome", [](App &app, double)
                         {
                             ImGui::ClosePopupsOverWindow(nullptr, false);
                             g_fr = false;
#ifdef TMB_LOGIN
                             app.loginFake = false; // back to the real log-in, if any
#endif
                             app.phase = Phase::Welcome;
                             app.discError = L("This is not the USA disc.", "Ce n'est pas le disque américain.");
                             app.discErrorDetail = "SCES-50360 (Europe)";
                             return true;
                         }});
        steps.push_back(shot("s7-welcome"));
        steps.push_back({"building", [](App &app, double)
                         {
                             app.discError.clear();
                             app.phase = Phase::Building;
                             app.model.startedAt = plat::now() - 95;
                             for (size_t i = 0; i < app.model.steps.size(); ++i)
                             {
                                 app.model.steps[i].state = i < 5 ? BuildStep::State::Done : i == 5 ? BuildStep::State::Running : BuildStep::State::Pending;
                                 app.model.steps[i].seconds = 7.0 * static_cast<double>(i + 1);
                                 app.model.steps[i].percent = i == 5 ? 42 : 0;
                             }
                             return true;
                         }});
        steps.push_back(shot("s8-building"));
        steps.push_back({"failed", [](App &app, double)
                         {
                             g_fr = true;
                             app.phase = Phase::Failed;
                             app.model.errorStep = "compile";
                             app.model.errorMessage = "ninja: build stopped: subcommand failed (a made-up error for this test).";
                             return true;
                         }});
        steps.push_back(shot("s9-failed-fr"));
        steps.push_back({"quit", [this](App &app, double)
                         {
                             say("updater: our own repository");
                             say("source %s, built from %s", app.sourceCommit, app.builtCommit);
                             say("screens done");
                             app.quit = true;
                             return true;
                         }});
    }

    // --rebuild-test: the game folder was built from an older release (an update unzipped over it). Play must build
    // the game again first, then start it: never the old build.
    void buildRebuildTest()
    {
        steps.push_back(shot("r1-stale", 1.0));
        steps.push_back({"play after an update", [this](App &app, double t)
                         {
                             if (t == 0.0)
                             {
                                 say("source %s, built from %s", app.sourceCommit, app.builtCommit);
                                 if (!app.codeChanged())
                                 {
                                     say("FAIL the game is not seen as built from older code");
                                     failed = true;
                                     app.quit = true;
                                     return true;
                                 }
                                 app.playOrRebuild();
                                 if (!app.building || app.gameRunning)
                                 {
                                     say("FAIL Play did not rebuild first (building %s, game running %s)",
                                         app.building ? "yes" : "no", app.gameRunning ? "yes" : "no");
                                     failed = true;
                                     app.quit = true;
                                     return true;
                                 }
                                 say("Play started the rebuild");
                                 return false;
                             }
                             if (app.building)
                                 return false;
                             if (!app.gameRunning)
                             {
                                 say("FAIL the game did not start after the rebuild (phase %s, notice: %s)",
                                     std::to_string(static_cast<int>(app.phase)), app.notice);
                                 failed = true;
                                 app.quit = true;
                                 return true;
                             }
                             say("rebuilt, then the game started; built from %s", app.builtCommit);
                             return true;
                         }});
        steps.push_back({"game exits", [this](App &app, double t)
                         {
                             if (app.gameRunning && t < 30)
                                 return false;
                             if (app.gameRunning)
                                 app.game.kill();
                             return !app.gameRunning;
                         }});
        steps.push_back(shot("r2-after", 1.0));
        steps.push_back({"quit", [this](App &app, double)
                         {
                             if (app.codeChanged())
                             {
                                 say("FAIL still seen as built from older code");
                                 failed = true;
                             }
                             say("rebuild test done");
                             app.quit = true;
                             return true;
                         }});
    }

    void build()
    {
        if (screensOnly)
        {
            buildScreens();
            return;
        }
        if (rebuildTest)
        {
            buildRebuildTest();
            return;
        }
        if (enhanceOnly)
        {
            buildEnhance();
            return;
        }
        steps.push_back(shot("01-welcome", 1.5));
        steps.push_back({"french welcome", [](App &app, double) { g_fr = true; (void)app; return true; }});
        steps.push_back(shot("02-welcome-fr"));
        steps.push_back({"english", [](App &, double) { g_fr = false; return true; }});
        if (!wrong.empty())
        {
            steps.push_back({"check the wrong disc", [this](App &app, double t)
                             {
                                 if (t == 0.0)
                                     app.checkDisc(wrong);
                                 return t > 0.2 && !app.checking;
                             }});
            steps.push_back(shot("03-wrong-disc"));
        }
        // Both disc messages (REVIEW_10 1): a file with no ISO9660 descriptor is "not a PS2 disc image"; a file whose
        // check fails (truncated before the descriptor: tmb_build's own error words) is "could not be checked".
        {
            const std::string noDisc = plat::str(plat::path(shots) / L"not-a-disc-image.iso");
            steps.push_back({"check no disc image", [this, noDisc](App &app, double t)
                             {
                                 if (t == 0.0)
                                 {
                                     std::error_code ec;
                                     fs::create_directories(plat::path(shots), ec);
                                     std::ofstream f(plat::path(noDisc), std::ios::binary | std::ios::trunc);
                                     const std::string zeros(17 * 2048, '\0');
                                     f.write(zeros.data(), static_cast<std::streamsize>(zeros.size()));
                                     app.checkDisc(noDisc);
                                 }
                                 return t > 0.2 && !app.checking;
                             }});
            steps.push_back({"no disc image message", [this](App &app, double)
                             {
                                 const bool ok = app.discError ==
                                                 L("This file is not a PS2 disc image.", "Ce fichier n'est pas une image disque PS2.");
                                 say("disc check (no ISO9660 image): %s -> %s", ok ? "OK" : "FAIL", app.discError);
                                 if (!ok)
                                     failed = true;
                                 return true;
                             }});
            steps.push_back(shot("03b-not-a-disc-image"));
            const std::string cut = plat::str(plat::path(shots) / L"truncated-disc.iso");
            steps.push_back({"check a failed check", [this, cut](App &app, double t)
                             {
                                 if (t == 0.0)
                                 {
                                     std::ofstream f(plat::path(cut), std::ios::binary | std::ios::trunc);
                                     const std::string zeros(4096, '\0');
                                     f.write(zeros.data(), static_cast<std::streamsize>(zeros.size()));
                                     app.checkDisc(cut);
                                 }
                                 return t > 0.2 && !app.checking;
                             }});
            steps.push_back({"failed check message", [this](App &app, double)
                             {
                                 const bool ok = app.discError ==
                                                     L("The disc could not be checked.", "Le disque n'a pas pu être vérifié.") &&
                                                 !app.discErrorDetail.empty();
                                 say("disc check (a failed check): %s -> %s", ok ? "OK" : "FAIL",
                                     app.discError + " / " + app.discErrorDetail);
                                 if (!ok)
                                     failed = true;
                                 return true;
                             }});
            steps.push_back(shot("03c-check-failed"));
        }
        if (errorDemo)
        {
            // A hard link to the ISO, checked, then removed before the build: tmb_build's verify fails.
            const std::string link = plat::str(plat::path(shots) / L"vanishing-disc.iso");
            steps.push_back({"check a disc that then vanishes", [this, link](App &app, double t)
                             {
                                 if (t == 0.0)
                                 {
                                     std::error_code ec;
                                     fs::remove(plat::path(link), ec);
                                     fs::create_hard_link(plat::path(iso), plat::path(link), ec);
                                     app.checkDisc(link);
                                 }
                                 if (t < 0.2 || app.checking)
                                     return false;
                                 std::error_code ec;
                                 fs::remove(plat::path(link), ec); // the link only; the ISO stays
                                 say("disc check: %s", app.discError.empty() ? "ok" : app.discError);
                                 app.startBuild();
                                 return true;
                             }});
            steps.push_back({"wait for the error", [](App &app, double) { return !app.building; }});
            steps.push_back(shot("04-build-error"));
        }
        steps.push_back({"check the disc", [this](App &app, double t)
                         {
                             if (t == 0.0)
                                 app.checkDisc(iso);
                             if (t < 0.2 || app.checking)
                                 return false;
                             say("disc check: %s", app.discError.empty() ? "ok" : app.discError);
                             return true;
                         }});
        steps.push_back(shot("05-ready"));
        steps.push_back({"build", [this, seen = std::set<std::string>(), cancelled = false, half = false,
                                   stoppedShot = 0](App &app, double t) mutable
                         {
                             if (t == 0.0)
                             {
                                 buildStart = plat::now();
                                 app.startBuild();
                                 say("build started");
                                 return false;
                             }
                             if (!app.pendingShot.empty())
                                 return false;
                             if (stoppedShot == 1) // the stopped screen was shot: resume
                             {
                                 stoppedShot = 2;
                                 say("build resumed");
                                 app.startBuild();
                                 return false;
                             }
                             if (app.building)
                             {
                                 const int cur = app.model.current();
                                 if (cur >= 0)
                                 {
                                     const BuildStep &s = app.model.steps[cur];
                                     if (!seen.count(s.id) && plat::now() - s.startedAt > 1.0)
                                     {
                                         seen.insert(s.id);
                                         say("step %s", s.id);
                                         app.pendingShot = plat::str(plat::path(shots) / plat::path("06-build-" + std::to_string(cur + 1) + "-" + s.id + ".png"));
                                     }
                                     if (s.id == "compile" && cancel && !cancelled && s.percent >= 40)
                                     {
                                         cancelled = true;
                                         say("stop at compile %s %%", std::to_string(s.percent));
                                         app.cancelBuild();
                                     }
                                     if (s.id == "compile" && !half && s.percent >= 50)
                                     {
                                         half = true;
                                         app.pendingShot = plat::str(plat::path(shots) / L"07-build-compile-half.png");
                                     }
                                 }
                                 return false;
                             }
                             if (app.phase == Phase::Ready && cancelled && stoppedShot == 0)
                             {
                                 app.pendingShot = plat::str(plat::path(shots) / L"08-stopped.png");
                                 stoppedShot = 1;
                                 return false;
                             }
                             for (const BuildStep &s : app.model.steps)
                                 say("  %s", s.id + " " + (s.state == BuildStep::State::Skipped ? std::string("skipped") : std::to_string(s.seconds) + " s"));
                             say("build ended after %s s: %s", std::to_string(plat::now() - buildStart),
                                 app.phase == Phase::Ready ? "ready" : "failed: " + app.model.errorMessage);
                             say("notice: %s (launcher.ini last_build_seconds %s)", app.notice, std::to_string(app.cfg.lastBuildSeconds));
                             if (!errorDemo && (app.phase != Phase::Ready || !app.built()))
                             {
                                 say("FAIL build did not produce a playable game");
                                 failed = true;
                                 app.quit = true;
                             }
                             return true;
                         }});
        steps.push_back(shot("09-built", 1.0));
        steps.push_back({"settings", [](App &app, double) { app.tab = Tab::Settings; return true; }});
        steps.push_back(shot("10-settings"));
        steps.push_back({"video change", [](App &app, double)
                         {
                             app.video.mode = "windowed";
                             app.video.width = 1280;
                             app.video.height = 960;
                             VideoConfig v = app.video;
                             v.save(app.p.videoIni);
                             app.video.exists = true;
                             return true;
                         }});
        steps.push_back(shot("11-settings-saved"));
        steps.push_back({"maintenance", [](App &app, double) { app.tab = Tab::Maintenance; return true; }});
        steps.push_back(shot("12-maintenance"));
        steps.push_back({"french", [](App &app, double) { g_fr = true; app.tab = Tab::Play; return true; }});
        steps.push_back(shot("13-play-fr"));
        steps.push_back({"french settings", [](App &app, double) { app.tab = Tab::Settings; return true; }});
        steps.push_back(shot("14-settings-fr"));
        steps.push_back({"english", [](App &app, double) { g_fr = false; app.tab = Tab::Play; return true; }});
        steps.push_back({"play", [this](App &app, double t)
                         {
                             if (t == 0.0)
                             {
                                 captureInto("play");
                                 app.play();
                                 say("game started (pid %s)", std::to_string(app.game.pid()));
                                 if (!errorDemo && !app.gameRunning)
                                 {
                                     say("FAIL game did not start");
                                     failed = true;
                                     app.quit = true;
                                 }
                                 return false;
                             }
                             if (app.gameRunning && t >= playSeconds && t < playSeconds + 0.1)
                                 say("asking the game to close");
                             if (app.gameRunning && t >= playSeconds)
                                 app.game.requestClose();
                             if (app.gameRunning && t >= playSeconds + 30)
                             {
                                 say("the game did not close: ending it");
                                 app.game.kill();
                             }
                             if (app.gameRunning)
                                 return false;
                             say("game exited, code %s, crash report: %s", std::to_string(app.gameExit), app.crashReport.empty() ? "none" : app.crashReport);
                             if (!errorDemo && app.gameExit != 0)
                                 failed = true;
                             return true;
                         }});
        steps.push_back(shot("15-after-play", 1.5));
        if (crashSeconds > 0)
        {
            steps.push_back({"crash", [this](App &app, double t)
                             {
                                 if (t == 0.0)
                                 {
                                     captureInto("crash");
                                     plat::setEnv("PS2X_TEST_CRASH", std::to_string(static_cast<int>(crashSeconds)));
                                     plat::setEnv("PS2X_NO_DIALOGS", "1");
                                     app.play();
                                     plat::setEnv("PS2X_TEST_CRASH", "");
                                     plat::setEnv("PS2X_NO_DIALOGS", "");
                                     say("game started to crash (pid %s)", std::to_string(app.game.pid()));
                                     if (!errorDemo && !app.gameRunning)
                                     {
                                         failed = true;
                                         app.quit = true;
                                         say("FAIL crash-test game did not start");
                                     }
                                     return false;
                                 }
                                 if (app.gameRunning && t > crashSeconds + 90)
                                     app.game.kill();
                                 if (app.gameRunning)
                                     return false;
                                 say("game exited, code %s, crash report: %s", std::to_string(app.gameExit), app.crashReport.empty() ? "none" : app.crashReport);
                                 if (!errorDemo && (app.gameExit == 0 || app.crashReport.empty()))
                                     failed = true;
                                 return true;
                             }});
            steps.push_back(shot("16-crash", 1.5));
        }
        steps.push_back({"quit", [this](App &app, double)
                         {
                             say("selftest done");
                             app.quit = true;
                             return true;
                         }});
    }

    // The game's window captures (PS2X_CAPTURE_WINDOW_DIR, when set) of each run in a folder of their own.
    std::string captureRoot;
    void captureInto(const char *name)
    {
        if (captureRoot.empty())
            captureRoot = plat::getEnv("PS2X_CAPTURE_WINDOW_DIR");
        if (captureRoot.empty())
            return;
        const fs::path dir = plat::path(captureRoot) / plat::path(name);
        std::error_code ec;
        fs::create_directories(dir, ec);
        plat::setEnv("PS2X_CAPTURE_WINDOW_DIR", plat::str(dir));
    }

    void tick(App &app)
    {
        if (index >= steps.size())
            return;
        const double now = plat::now();
        if (stepStart == 0)
            stepStart = now;
        const double t = now - stepStart;
        if (steps[index].run(app, t == 0 ? 0.0 : std::max(t, 1e-6)))
        {
            ++index;
            stepStart = 0;
        }
    }
};

// ---- the self-check ----

// --version / --self-check <file> [--report <path>]: no window (the release workflow runs it with no display and no
// disc). Writes the version and commit, then with --self-check: the release folder is complete (source, the kit's
// Python and manifest), CHANGELOG.md has the version's section (a release build), and the disc check of <file> (any
// file that is not a disc, e.g. zeros) runs through the kit's Python and tmb_build.py and is refused as not a disc.
// Exit 0 when all of that holds. The report goes to --report, else to stdout (inherited handles; the exe is a GUI one).
static int selfCheck(const std::string &release, const std::string &file, const std::string &reportPath)
{
    std::string report;
    auto say = [&](const std::string &line) { report += line + "\n"; };
    say(std::string("version ") + kVersion);
    say(std::string("commit ") + (*kCommit ? kCommit : "(none)"));
    bool ok = true;
    {
        // Our player name rule and its launcher.ini round trip (no window needed).
        LauncherConfig trial;
        const std::string temp = plat::str(fs::temp_directory_path() / L"twisted-engine-selfcheck.ini");
        trial.playerName = "Player-1";
        trial.pedestrians = false;
        const bool saved = trial.save(temp);
        LauncherConfig back;
        const bool loaded = back.load(temp);
        std::error_code ec;
        fs::remove(plat::path(temp), ec);
        // An edited or old launcher.ini with a name that breaks the rule: it is dropped, not written back.
        trial.playerName = "bad name";
        const bool badSaved = trial.save(temp);
        LauncherConfig badBack;
        const bool badLoaded = badBack.load(temp);
        fs::remove(plat::path(temp), ec);
        const bool rule = validPlayerName("Arkada64") && validPlayerName("Player-1") && validPlayerName("abc") &&
                          !validPlayerName("ab") && !validPlayerName("-abc") && !validPlayerName("a b c") &&
                          !validPlayerName("this-name-is-too-long") && !validPlayerName("");
        const bool round = saved && loaded && back.playerName == "Player-1" && !back.pedestrians && badSaved && badLoaded &&
                           badBack.playerName.empty();
        say(std::string("player name: ") + (rule && round ? "OK" : "FAIL"));
        if (!(rule && round))
            ok = false;
    }
    {
        // The two disc check messages (REVIEW_10 1): only tmb_build's "not an ISO9660 disc image" is "not a PS2 disc
        // image"; everything else is "could not be checked".
        const bool messages =
            discErrorTitle("garbage.iso is not an ISO9660 disc image (no primary volume descriptor)") ==
                "This file is not a PS2 disc image." &&
            discErrorTitle("cut.iso: the image ends at sector 16 (truncated download or copy?)") ==
                "The disc could not be checked.";
        say(std::string("disc messages: ") + (messages ? "OK" : "FAIL"));
        if (!messages)
            ok = false;
    }
    if (!file.empty())
    {
        App app;
        app.init(release);
        say("release " + app.p.release);
        say("source version " + (app.sourceVersion.empty() ? std::string("(no release.ini)") : app.sourceVersion));
        if (!app.missingPart.empty())
        {
            say("FAIL missing " + app.missingPart);
            ok = false;
        }
        const bool released = std::strcmp(kVersion, "dev") != 0;
        say("whats_new " + std::to_string(app.whatsNew.size()) + " bytes for " + app.whatsNewVersion);
        if (released && app.whatsNew.empty())
        {
            say("FAIL CHANGELOG.md has no section for " + app.whatsNewVersion);
            ok = false;
        }
        if (released && app.sourceVersion != kVersion)
        {
            say("FAIL " + plat::str(fs::path(L"source") / L"release.ini") + " says " + app.sourceVersion + ", the launcher " + kVersion);
            ok = false;
        }
        if (app.missingPart.empty())
        {
            app.checkDisc(file);
            const double t0 = plat::now();
            while (app.checking && plat::now() - t0 < 120)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                app.pollCheck();
            }
            if (app.checking)
            {
                app.checker.kill();
                say("FAIL the disc check did not finish in 120 s");
                ok = false;
            }
            else
            {
                say("disc check: " + (app.discError.empty() ? std::string("accepted") : app.discError) + " / " +
                    app.discErrorDetail);
                // Refused as not a disc: the launcher ran the kit's Python and tmb_build and read its answer.
                if (app.discErrorDetail.find("not an ISO9660 disc image") == std::string::npos)
                {
                    say("FAIL expected tmb_build's \"not an ISO9660 disc image\"");
                    ok = false;
                }
            }
        }
        say(ok ? "self-check OK" : "self-check FAILED");
    }
    if (!reportPath.empty())
    {
        std::ofstream out(plat::path(reportPath), std::ios::binary);
        out << report;
    }
    else
    {
        std::fputs(report.c_str(), stdout);
        std::fflush(stdout);
    }
    return ok ? 0 : 1;
}

// ---- main ----

int main(int argc, char **argv)
{
    plat::hardenDllSearch(); // system DLLs only, before SDL, ImGui and WinHTTP (SECURITY_REVIEW S7)
    std::string release, selftestIso, shots, wrong;
    bool errorDemo = false, cancel = false, screensOnly = false, rebuildTest = false, enhanceOnly = false;
    double playSeconds = 40, crashSeconds = 0;
    float uiScale = 0;
    std::string selfCheckFile, reportPath;
    bool versionOnly = false, hiddenWindow = false;
    double quitAfter = 0;
    (void)argc;
    (void)argv;
    const std::vector<std::string> args = plat::arguments(); // UTF-8, from the wide command line
    for (size_t i = 0; i < args.size(); ++i)
    {
        const std::string &a = args[i];
        auto next = [&] { return i + 1 < args.size() ? args[++i] : std::string(); };
        if (a == "--release")
            release = next();
        else if (a == "--selftest")
            selftestIso = next();
        else if (a == "--shots")
            shots = next();
        else if (a == "--wrong")
            wrong = next();
        else if (a == "--error-demo")
            errorDemo = true;
        else if (a == "--cancel")
            cancel = true;
        else if (a == "--play-seconds")
            playSeconds = std::atof(next().c_str());
        else if (a == "--crash-seconds")
            crashSeconds = std::atof(next().c_str());
        else if (a == "--screens")
            screensOnly = true;
        else if (a == "--rebuild-test") // a built game whose built_from.ini is an older release's: Play rebuilds, then plays
            rebuildTest = true;
        else if (a == "--enhance") // a test (with --selftest): Settings' Make enhanced textures, to its end
            enhanceOnly = true;
        else if (a == "--ui-scale") // a test: the layout at another DPI scale (1.5 = Windows' 150 %)
            uiScale = static_cast<float>(std::atof(next().c_str()));
        else if (a == "--hidden-window") // a test: drawn as usual, never shown
            hiddenWindow = true;
        else if (a == "--quit-after") // a test: closes after so many seconds and prints the frames drawn
            quitAfter = std::atof(next().c_str());
        else if (a == "--self-check") // no window: the release folder and the disc check on a file (see selfCheck)
            selfCheckFile = next();
        else if (a == "--report")
            reportPath = next();
        else if (a == "--version")
            versionOnly = true;
    }
    if (release.empty())
        release = plat::exeDirectory();
    if (versionOnly || !selfCheckFile.empty())
        return selfCheck(release, selfCheckFile, reportPath);

    App app;
    app.init(release);

    std::string error;
    if (!win::open("Twisted Engine Launcher", 1120, 760, uiScale, hiddenWindow, error))
    {
        plat::messageBox("Twisted Engine Launcher", error);
        return 1;
    }
    win::setMinimumSize(static_cast<int>(980 * ui::scale), static_cast<int>(700 * ui::scale));
    ImGui::StyleColorsDark();
    ui::setup();

    // The update check at start (setting "update_check"): not for a development launcher.
    app.restartArgs = args;
    if (app.cfg.updateCheck && selftestIso.empty() && std::strcmp(kVersion, "dev") != 0)
        app.updates.start(app.updateUrl, false);

    Selftest test;
    if (!selftestIso.empty())
    {
        test.iso = selftestIso;
        test.shots = shots.empty() ? plat::str(plat::path(release) / L"selftest") : shots;
        std::error_code ec;
        fs::create_directories(plat::path(test.shots), ec);
        test.wrong = wrong;
        test.errorDemo = errorDemo;
        test.cancel = cancel;
        test.playSeconds = playSeconds;
        test.crashSeconds = crashSeconds;
        test.screensOnly = screensOnly;
        test.rebuildTest = rebuildTest;
        test.enhanceOnly = enhanceOnly;
#ifdef _WIN32
        test.log = _wfopen((plat::path(test.shots) / L"selftest.log").c_str(), L"w");
#else
        test.log = std::fopen((plat::path(test.shots) / "selftest.log").c_str(), "w");
#endif
        test.t0 = plat::now();
        test.say("release %s, user folder %s", app.p.release, app.p.user);
        test.build();
    }

    const double t0 = plat::now();
    uint64_t frames = 0;
    while (!app.quit)
    {
        if (quitAfter > 0 && plat::now() - t0 > quitAfter)
            break;
        if (win::pollEvents()) // the window's close button (or Alt+F4)
        {
            if (app.building)
                app.wantQuit = true;
            else
                break;
        }
        app.time = plat::now() - t0;
        app.pollCheck();
        app.pollBuild();
        app.pollUpdate();
        app.pollEnhance();
        app.pollGame();
        app.pollPlay();
        if (!selftestIso.empty())
            test.tick(app);
        if (app.hidden || (win::minimized() && selftestIso.empty()))
        {
            win::idle(0.1);
            continue;
        }
        win::beginFrame();
        ui::drawBackground(app.time, app.cfg.motion);
        drawFrame(app);
        // Everything on the screen moves slowly (the towers, a progress bar's shine): 20 frames a second show it, 4 a still
        // window. The selftest keeps its 60: its steps count frames.
        const bool working = app.building || app.checking || app.enhancing;
        win::endFrame(app.pendingShot, !selftestIso.empty() ? 60 : working || app.cfg.motion ? 20 : 4);
        app.pendingShot.clear();
        ++frames;
    }
    if (quitAfter > 0)
        std::printf("%llu frames in %.1f s\n", static_cast<unsigned long long>(frames), plat::now() - t0);
    app.cancelBuild();
    win::close();
    if (test.log)
        std::fclose(test.log);
    const bool incomplete = !selftestIso.empty() && test.index < test.steps.size();
    return test.failed || incomplete ? 1 : 0;
}
