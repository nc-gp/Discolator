#include "simulator.h"

#include "../config/paths.h"

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cwctype>
#include <fstream>
#include <iterator>
#include <set>

#pragma comment(lib, "advapi32.lib")

namespace fs = std::filesystem;

namespace
{
    constexpr int kDetectionGraceSeconds = 6;   // allow a few seconds for Discord to notice the fake exe and update its status

    // The exe may still be locked for a moment after the process ended.
    void RemoveWithRetry(const fs::path& dir)
    {
        for (int attempt = 0; attempt < 10; ++attempt)
        {
            std::error_code ec;
            fs::remove_all(dir, ec);
            if (!fs::exists(dir, ec))
                return;
            Sleep(50);
        }
    }

    fs::path NormalizeDir(const fs::path& p)
    {
        std::wstring s = p.lexically_normal().wstring();
        while (s.size() > 1 && (s.back() == L'\\' || s.back() == L'/'))
        {
            if (s.size() == 3 && s[1] == L':')   // "C:\\" drive root
                break;
            s.pop_back();
        }
        return fs::path(s);
    }

    std::wstring LowerPathKey(const fs::path& p)
    {
        std::wstring key = NormalizeDir(p).wstring();
        std::transform(key.begin(), key.end(), key.begin(),
            [](wchar_t c) { return (wchar_t)towlower(c); });
        return key;
    }

    // ---- tiny libraryfolders.vdf reader (quoted keys/values and "{}" blocks)
    void SkipVdfSpace(const std::string& s, size_t& i)
    {
        for (;;)
        {
            while (i < s.size() && (unsigned char)s[i] <= ' ')
                ++i;
            if (i + 1 < s.size() && s[i] == '/' && s[i + 1] == '/')
            {
                i += 2;
                while (i < s.size() && s[i] != '\n')
                    ++i;
                continue;
            }
            break;
        }
    }

    bool ReadVdfString(const std::string& s, size_t& i, std::string& out)
    {
        SkipVdfSpace(s, i);
        if (i >= s.size() || s[i] != '"')
            return false;
        ++i;
        out.clear();
        while (i < s.size() && s[i] != '"')
        {
            char c = s[i++];
            if (c == '\\' && i < s.size())
            {
                const char e = s[i++];
                switch (e)
                {
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                case 'r': out += '\r'; break;
                case '\\': out += '\\'; break;
                case '"': out += '"';  break;
                default:  out += '\\'; out += e; break;   // tolerate unescaped backslashes
                }
            }
            else
                out += c;
        }
        if (i >= s.size() || s[i] != '"')
            return false;
        ++i;
        return true;
    }

    bool IsDigitsKey(const std::string& s)
    {
        return !s.empty() && std::all_of(s.begin(), s.end(),
            [](char c) { return c >= '0' && c <= '9'; });
    }

    void ParseVdfObject(const std::string& s, size_t& i, std::vector<std::string>& libraryPaths, int depth)
    {
        if (depth > 16)
            return;
        for (;;)
        {
            SkipVdfSpace(s, i);
            if (i >= s.size())
                return;
            if (s[i] == '}')
            {
                ++i;
                return;
            }
            std::string key;
            if (!ReadVdfString(s, i, key))
            {
                ++i;                            // tolerate an unexpected character
                continue;
            }
            SkipVdfSpace(s, i);
            if (i >= s.size())
                return;
            if (s[i] == '{')
            {
                ++i;
                ParseVdfObject(s, i, libraryPaths, depth + 1);
                continue;
            }
            std::string value;
            if (!ReadVdfString(s, i, value))
                continue;
            if (ToLowerAscii(key) == "path" && !value.empty())
                libraryPaths.push_back(value);  // current format: "path" "D:\\SteamLibrary"
            else if (IsDigitsKey(key) && value.find(':') != std::string::npos)
                libraryPaths.push_back(value);  // old format: "1" "D:\\SteamLibrary"
        }
    }

    std::vector<std::string> ParseLibraryFolderPaths(const std::string& text)
    {
        std::vector<std::string> paths;
        size_t i = 0;
        SkipVdfSpace(text, i);
        std::string rootKey;
        if (!ReadVdfString(text, i, rootKey))
            return paths;
        SkipVdfSpace(text, i);
        if (i >= text.size() || text[i] != '{')
            return paths;
        ++i;
        ParseVdfObject(text, i, paths, 0);
        return paths;
    }

    void AddSteamLibrary(std::vector<fs::path>& out, std::set<std::wstring>& seen, const fs::path& library)
    {
        fs::path lib = NormalizeDir(library);
        if (lib.empty() || !lib.is_absolute())
            return;

        fs::path steamApps = lib;
        if (LowerPathKey(steamApps.filename()) != L"steamapps")
            steamApps = steamApps / L"steamapps";

        std::error_code ec;
        if (!fs::is_directory(steamApps, ec))
            return;

        const std::wstring key = LowerPathKey(steamApps);
        if (seen.insert(key).second)
            out.push_back(steamApps);
    }

    // Every Steam library's steamapps folder: the main one from the registry first,
    // then the extra libraries listed in libraryfolders.vdf (new and old locations).
    bool FindSteamLibraries(std::vector<fs::path>& out)
    {
        out.clear();
        std::set<std::wstring> seen;

        wchar_t buf[1024] = {};
        DWORD   size = sizeof(buf);
        if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath",
            RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS)
            return false;

        const fs::path steamRoot = NormalizeDir(fs::path(buf));
        AddSteamLibrary(out, seen, steamRoot);

        const fs::path vdfFiles[] = {
            steamRoot / L"steamapps" / L"libraryfolders.vdf",
            steamRoot / L"config" / L"libraryfolders.vdf",
        };
        for (const fs::path& vdf : vdfFiles)
        {
            std::ifstream in(vdf, std::ios::binary);
            if (!in)
                continue;
            std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            if (text.size() >= 3 && (unsigned char)text[0] == 0xEF &&
                (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF)
                text.erase(0, 3);

            for (const std::string& entry : ParseLibraryFolderPaths(text))
                AddSteamLibrary(out, seen, paths::FromUtf8(entry));
        }
        return !out.empty();
    }

    // Removes only what Discolator created in the Steam folder. Never remove_all there.
    void CleanupSteamExe(const fs::path& exe, const fs::path& gameDir, bool createdFolder)
    {
        std::error_code ec;
        for (int attempt = 0; attempt < 10 && fs::exists(exe, ec); ++attempt)
        {
            fs::remove(exe, ec);
            if (fs::exists(exe, ec))
                Sleep(50);
        }

        // fs::remove only deletes EMPTY folders, so a real installation is never touched.
        // Only walk up while the exe is actually inside gameDir (guards against odd cached paths).
        const fs::path relParent = exe.parent_path().lexically_relative(gameDir);
        const bool insideGameDir = !relParent.empty() && *relParent.begin() != L"..";
        if (insideGameDir)
            for (fs::path p = exe.parent_path(); p != gameDir && p != p.parent_path(); p = p.parent_path())
                fs::remove(p, ec);
        if (createdFolder)
            fs::remove(gameDir, ec);
    }
}

std::string FormatHMS(long long seconds)
{
    if (seconds < 0)
        seconds = 0;
    char buf[32];
    snprintf(buf, sizeof(buf), "%02lld:%02lld:%02lld", seconds / 3600, seconds % 3600 / 60, seconds % 60);
    return buf;
}

Simulator::Simulator()
{
    // Job object: when our process ends (even by crash), Windows kills every process in it.
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job)
    {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info = {};
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof(info));
    }
    job_ = job;
}

Simulator::~Simulator()
{
    StopAll();
    if (job_)
        CloseHandle((HANDLE)job_);
}

void Simulator::SetStatus(std::string text, bool isError)
{
    status = std::move(text);
    statusIsError = isError;
}

bool Simulator::IsRunning(const std::string& gameName) const
{
    return std::any_of(sessions_.begin(), sessions_.end(),
        [&](const Session& s) { return s.gameName == gameName; });
}

// One master copy of ourselves lives in games\_stub; every game exe is a hardlink to it.
bool Simulator::EnsureMaster(fs::path& master, std::string& error)
{
    std::error_code ec;
    const fs::path dir = paths::GamesDir() / L"_stub";
    fs::create_directories(dir, ec);
    master = dir / L"stub.exe";

    const fs::path self = paths::ExePath();
    const bool upToDate = fs::exists(master, ec) &&
        fs::file_size(master, ec) == fs::file_size(self, ec) &&
        fs::last_write_time(master, ec) >= fs::last_write_time(self, ec);
    if (upToDate)
        return true;

    ec.clear();
    fs::copy_file(self, master, fs::copy_options::overwrite_existing, ec);
    if (ec)
    {
        error = "Could not update the stub (stop all games and try again): " + ec.message();
        return false;
    }
    return true;
}

bool Simulator::Start(const Game& game, int autoStopSeconds, bool hideTaskbar)
{
    if (IsRunning(game.name))
    {
        SetStatus(game.name + " is already running.");
        return false;
    }

    const fs::path relative = game.RelativeExePath();
    if (relative.empty())
    {
        SetStatus("This game has no executable.", true);
        return false;
    }

    fs::path master;
    std::string error;
    if (!EnsureMaster(master, error))
    {
        SetStatus(error, true);
        return false;
    }

    // Normal games live in <program folder>\games. Games with a Steam AppID go to
    // a Steam library's steamapps\common, with a small appmanifest in that library's steamapps.
    const bool steam = !game.steamAppId.empty();
    fs::path baseDir = paths::GamesDir();
    fs::path manifestPath;
    std::string manifestText;
    if (steam)
    {
        std::vector<fs::path> libraries;
        if (!FindSteamLibraries(libraries))
        {
            SetStatus("Steam folder not found (is Steam installed?).", true);
            return false;
        }

        manifestText = game.manifest.empty() ? game.DefaultManifest() : game.manifest;
        const std::wstring manifestName = L"appmanifest_" +
            std::wstring(game.steamAppId.begin(), game.steamAppId.end()) + L".acf";

        std::error_code sizeEc;
        const std::uintmax_t masterSize = fs::file_size(master, sizeEc);

        auto sameAsMaster = [&](const fs::path& file)
        {
            std::error_code e;
            return fs::exists(file, e) && !e && fs::file_size(file, e) == masterSize && !e;
        };

        // Prefer a library that already has our leftover (matching manifest or stub exe),
        // then the library that already has an appmanifest for this AppID (a real install:
        // don't create a duplicate manifest in another library), then the first free library.
        fs::path steamApps;
        fs::path manifestLibrary;
        fs::path leftoverLibrary;
        fs::path conflictingExe;
        for (const fs::path& lib : libraries)
        {
            const fs::path manifest = lib / manifestName;
            std::ifstream in(manifest, std::ios::binary);
            if (in)
            {
                const std::string existing((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                if (existing == manifestText)
                {
                    steamApps = lib;
                    break;
                }
                if (manifestLibrary.empty())
                    manifestLibrary = lib;
            }
            if (leftoverLibrary.empty() && sameAsMaster(lib / L"common" / relative))
                leftoverLibrary = lib;
        }
        if (steamApps.empty())
            steamApps = !manifestLibrary.empty() ? manifestLibrary : leftoverLibrary;
        if (steamApps.empty())
        {
            for (const fs::path& lib : libraries)
            {
                const fs::path exe = lib / L"common" / relative;
                std::error_code e;
                const bool exists = fs::exists(exe, e);
                if (!exists || sameAsMaster(exe))
                {
                    steamApps = lib;
                    break;
                }
                if (conflictingExe.empty())
                    conflictingExe = exe;
            }
        }
        if (steamApps.empty())
        {
            SetStatus("A different file already exists at " + paths::ToUtf8(conflictingExe) + " - not touching it.", true);
            return false;
        }

        baseDir = steamApps / L"common";
        manifestPath = steamApps / manifestName;
    }

    std::error_code ec;
    const fs::path gameDir = baseDir / game.FolderName();
    const fs::path exePath = baseDir / relative;

    // Never touch a real file in the Steam folder.
    if (steam && fs::exists(exePath, ec) && fs::file_size(exePath, ec) != fs::file_size(master, ec))
    {
        SetStatus("A different file already exists at " + paths::ToUtf8(exePath) + " - not touching it.", true);
        return false;
    }

    bool createdFolder = steam && !fs::exists(gameDir, ec);

    // Leftover of a crashed run: the folder holds only our stub exe -> it is ours.
    if (steam && !createdFolder && fs::exists(exePath, ec))
    {
        size_t files = 0;
        try
        {
            for (const auto& e : fs::recursive_directory_iterator(
                     gameDir, fs::directory_options::skip_permission_denied, ec))
                if (e.is_regular_file(ec))
                    ++files;
        }
        catch (...)
        {
            files = 0;   // unreadable folder: never claim it as ours
        }
        if (files == 1)
            createdFolder = true;
    }
    fs::create_directories(exePath.parent_path(), ec);

    // A leftover exe from an older version of the stub: replace it (normal games only).
    if (!steam && fs::exists(exePath, ec) && fs::file_size(exePath, ec) != fs::file_size(master, ec))
        fs::remove(exePath, ec);

    if (!fs::exists(exePath, ec))
    {
        if (!CreateHardLinkW(exePath.c_str(), master.c_str(), nullptr))   // no extra disk space
        {
            fs::copy_file(master, exePath, ec);                           // fallback: real copy
            if (ec)
            {
                if (steam)
                    CleanupSteamExe(exePath, gameDir, createdFolder);
                SetStatus("Could not create the game exe: " + ec.message(), true);
                return false;
            }
        }
    }

    // Steam manifest. A foreign one is never touched or deleted.
    bool createdManifest = false;
    if (steam)
    {
        const std::string& text = manifestText;
        if (!fs::exists(manifestPath, ec))
        {
            std::ofstream out(manifestPath, std::ios::binary | std::ios::trunc);
            if (!out)
            {
                CleanupSteamExe(exePath, gameDir, createdFolder);
                SetStatus("Could not write the Steam manifest: " + paths::ToUtf8(manifestPath), true);
                return false;
            }
            out << text;
            out.close();
            createdManifest = true;
        }
        else
        {
            // Same content as what we would write = leftover of ours, so we may delete it later.
            std::ifstream in(manifestPath, std::ios::binary);
            const std::string existing((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            if (existing == text)
                createdManifest = true;
        }
    }

    std::wstring cmd = L"\"" + exePath.wstring() + L"\" --stub --parent " +
        std::to_wstring(GetCurrentProcessId());
    if (hideTaskbar)
        cmd += L" --hidden";

    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    const std::wstring workDir = exePath.parent_path().wstring();

    // Start suspended so it can be put into the job before it runs.
    if (!CreateProcessW(exePath.c_str(), cmd.data(), nullptr, nullptr, FALSE,
        CREATE_SUSPENDED, nullptr, workDir.c_str(), &si, &pi))
    {
        if (steam)
        {
            CleanupSteamExe(exePath, gameDir, createdFolder);
            if (createdManifest)
                fs::remove(manifestPath, ec);
        }
        SetStatus("Could not start the game (error " + std::to_string(GetLastError()) + ").", true);
        return false;
    }
    if (job_)
        AssignProcessToJobObject((HANDLE)job_, pi.hProcess);   // failure is not fatal
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);

    Session s;
    s.gameName = game.name;
    s.gameDir = gameDir;
    s.process = pi.hProcess;
    s.pid = pi.dwProcessId;
    s.started = std::chrono::steady_clock::now();
    s.steam = steam;
    s.exePath = exePath;
    s.createdFolder = createdFolder;
    s.manifest = manifestPath;
    s.createdManifest = createdManifest;
    if (autoStopSeconds > 0)
    {
        s.hasEnd = true;
        s.endAt = s.started + std::chrono::seconds(autoStopSeconds + kDetectionGraceSeconds);
    }
    sessions_.push_back(std::move(s));

    SetStatus("Simulating " + game.name + " - Discord may need a few seconds.");
    return true;
}

void Simulator::Remove(size_t index, bool terminate)
{
    if (index >= sessions_.size())
        return;

    Session s = std::move(sessions_[index]);
    sessions_.erase(sessions_.begin() + (std::ptrdiff_t)index);

    HANDLE h = (HANDLE)s.process;
    if (h)
    {
        if (terminate)
            TerminateProcess(h, 0);
        WaitForSingleObject(h, 3000);
        CloseHandle(h);
    }
    if (deleteOnStop)
    {
        if (s.steam)
            CleanupSteamExe(s.exePath, s.gameDir, s.createdFolder);
        else
            RemoveWithRetry(s.gameDir);

        if (s.createdManifest)
        {
            std::error_code ec;
            fs::remove(s.manifest, ec);          // only the manifest we wrote ourselves
        }
    }
}

void Simulator::Stop(size_t index)
{
    if (index >= sessions_.size())
        return;
    const std::string name = sessions_[index].gameName;
    Remove(index, true);
    SetStatus("Stopped " + name + ".");
}

void Simulator::StopAll()
{
    const bool any = !sessions_.empty();
    while (!sessions_.empty())
        Remove(sessions_.size() - 1, true);
    if (any)
        SetStatus("Stopped all.");
}

void Simulator::Update()
{
    const auto now = std::chrono::steady_clock::now();
    for (size_t i = 0; i < sessions_.size();)
    {
        const Session& s = sessions_[i];
        if (WaitForSingleObject((HANDLE)s.process, 0) == WAIT_OBJECT_0)
        {
            const std::string name = s.gameName;
            Remove(i, false);                       // it exited on its own
            SetStatus(name + " stopped.");
        }
        else if (s.hasEnd && now >= s.endAt)
        {
            const std::string name = s.gameName;
            const long long   played = std::chrono::duration_cast<std::chrono::seconds>(now - s.started).count();
            Remove(i, true);
            SetStatus("Auto-stopped " + name + " after " + FormatHMS(played) + ".");
        }
        else
        {
            ++i;
        }
    }
}

int Simulator::CleanFolder()
{
    int removed = 0;
    std::error_code ec;
    for (const fs::directory_entry& entry : fs::directory_iterator(paths::GamesDir(), ec))
    {
        if (!entry.is_directory(ec) || entry.path().filename() == L"_stub")
            continue;

        const bool active = std::any_of(sessions_.begin(), sessions_.end(), [&](const Session& s) {
            std::error_code e;
            return fs::equivalent(s.gameDir, entry.path(), e);
            });
        if (active)
            continue;

        fs::remove_all(entry.path(), ec);
        ++removed;
    }
    SetStatus("Cleaned " + std::to_string(removed) + " game folder(s).");
    return removed;
}