#include "games.h"
#include "../config/paths.h"

#include "json.hpp"

#include <algorithm>
#include <fstream>

using json = nlohmann::json;

std::string ToLowerAscii(std::string s)
{
    for (char& c : s)
        if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');
    return s;
}

namespace
{
    // Removes characters Windows doesn't allow in file names.
    std::string SafeFolderName(const std::string& name)
    {
        std::string out;
        for (char c : name)
            if (std::string("<>:\"/\\|?*").find(c) == std::string::npos && (unsigned char)c >= 32)
                out += c;
        while (!out.empty() && (out.back() == ' ' || out.back() == '.'))
            out.pop_back();
        while (!out.empty() && out.front() == ' ')
            out.erase(out.begin());
        return out.empty() ? "game" : out;
    }
}

bool IsDigits(const std::string& s)
{
    return !s.empty() && s.size() <= 10 &&
        std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

std::filesystem::path Game::FolderName() const
{
    if (exeHasFolder && !executables.empty())
    {
        std::string exe = executables.front();
        const size_t slash = exe.find_first_of("/\\");
        if (slash != std::string::npos && slash > 0)
            return paths::FromUtf8(exe.substr(0, slash));
    }
    return paths::FromUtf8(SafeFolderName(name));
}

std::string Game::DefaultManifest() const
{
    // FolderName() has no quotes in it (they are illegal in file names), so this stays valid.
    const std::string folder = paths::ToUtf8(FolderName());
    return "\"AppState\"\n{\n"
        "    \"appid\"     \"" + steamAppId + "\"\n"
        "    \"name\"      \"" + folder + "\"\n"
        "    \"installdir\"        \"" + folder + "\"\n"
        "}\n";
}

std::filesystem::path Game::RelativeExePath() const
{
    if (executables.empty())
        return {};

    std::string exe = executables.front();
    if (!exe.empty() && exe.front() == '>')   // '>' = "must match exactly", not part of the name
        exe.erase(exe.begin());

    // the exe path already contains the game folder: use it as it is.
    if (exeHasFolder && exe.find_first_of("/\\") != std::string::npos)
        return paths::FromUtf8(exe).make_preferred();

    // entries can contain sub folders ("bf1/bf1.exe"); path handles the '/' for us.
    std::filesystem::path p = FolderName() / paths::FromUtf8(exe);
    return p.make_preferred();
}

bool Game::MatchesSearch(const std::string& lowerQuery) const
{
    return lowerQuery.empty() || nameLower.find(lowerQuery) != std::string::npos;
}

GameListResult LoadGameList(const std::filesystem::path& file)
{
    GameListResult result;

    std::error_code sizeError;
    const auto bytes = std::filesystem::file_size(file, sizeError);
    if (!sizeError)
        result.fileBytes = bytes;

    std::ifstream in(file, std::ios::binary);
    if (!in)
    {
        result.error = "Game list not found: " + paths::ToUtf8(file);
        return result;
    }

    try
    {
        // Skip a UTF-8 byte order mark if the file has one.
        if (in.peek() == 0xEF)
        {
            char bom[3] = {};
            in.read(bom, 3);
        }

        const json root = json::parse(in);
        if (!root.is_array())
        {
            result.error = "Unexpected format: the game list must be a JSON array.";
            return result;
        }

        result.entryCount = root.size();

        for (const json& item : root)
        {
            if (!item.is_object() || !item.contains("name") || !item["name"].is_string())
                continue;
            if (!item.contains("executables") || !item["executables"].is_array())
                continue;

            Game g;
            g.name = item["name"].get<std::string>();
            for (const json& e : item["executables"])
            {
                if (e.is_string())                       // simple format: "game.exe"
                {
                    g.executables.push_back(e.get<std::string>());
                }
                else if (e.is_object() && e.contains("name") && e["name"].is_string())
                {
                    // Discord's raw format: {"name": "game.exe", "os": "win32", ...}
                    const std::string os = e.value("os", std::string("win32"));
                    if (os == "win32")
                        g.executables.push_back(e["name"].get<std::string>());
                }
            }
            if (item.contains("steam_appid"))
            {
                const json& a = item["steam_appid"];
                if (a.is_string())
                    g.steamAppId = a.get<std::string>();
                else if (a.is_number_unsigned())
                    g.steamAppId = std::to_string(a.get<unsigned long long>());
                if (!IsDigits(g.steamAppId))      // it ends up in a file name: digits only
                    g.steamAppId.clear();
            }
            if (!g.steamAppId.empty() && item.contains("manifest") && item["manifest"].is_string())
                g.manifest = item["manifest"].get<std::string>();

            if (item.contains("exe_includes_folder") && item["exe_includes_folder"].is_boolean())
                g.exeHasFolder = item["exe_includes_folder"].get<bool>();

            if (g.name.empty() || g.executables.empty())
                continue;

            g.nameLower = ToLowerAscii(g.name);
            result.games.push_back(std::move(g));
        }

        if (result.games.empty())
        {
            std::string sample = root.empty() ? "(file is an empty list)" : root.front().dump();
            if (sample.size() > 160)
                sample = sample.substr(0, 160) + "...";
            result.error = "No usable games found in " + std::to_string(root.size()) +
                " entries. First entry: " + sample;
        }
    }
    catch (const std::exception& e)
    {
        result.games.clear();
        result.error = std::string("Could not read game list: ") + e.what();
        return result;
    }

    std::stable_sort(result.games.begin(), result.games.end(),
        [](const Game& a, const Game& b) { return a.nameLower < b.nameLower; });
    return result;
}

void AddCustomGames(GameListResult& result, const std::filesystem::path& file)
{
    std::ifstream in(file, std::ios::binary);
    if (!in)
        return;                                   // nothing to do; no custom file

    try
    {
        if (in.peek() == 0xEF)
        {
            char bom[3] = {};
            in.read(bom, 3);
        }

        const json root = json::parse(in);
        if (!root.is_array())
        {
            result.error = "custom_games.json must be a JSON array.";
            return;
        }

        for (const json& item : root)
        {
            if (!item.is_object() || !item.contains("name") || !item["name"].is_string() ||
                !item.contains("executables") || !item["executables"].is_array())
                continue;

            Game g;
            g.name = item["name"].get<std::string>();
            for (const json& e : item["executables"])
                if (e.is_string())
                    g.executables.push_back(e.get<std::string>());

            if (item.contains("exe_includes_folder") && item["exe_includes_folder"].is_boolean())
                g.exeHasFolder = item["exe_includes_folder"].get<bool>();

            // --- steam_appid + manifest (same as in LoadGameList) ---
            if (item.contains("steam_appid"))
            {
                const json& a = item["steam_appid"];
                if (a.is_string())
                    g.steamAppId = a.get<std::string>();
                else if (a.is_number_unsigned())
                    g.steamAppId = std::to_string(a.get<unsigned long long>());
                if (!IsDigits(g.steamAppId))
                    g.steamAppId.clear();
            }
            if (!g.steamAppId.empty() && item.contains("manifest") && item["manifest"].is_string())
                g.manifest = item["manifest"].get<std::string>();

            if (g.name.empty() || g.executables.empty())
                continue;

            g.nameLower = ToLowerAscii(g.name);

            const auto same = std::find_if(result.games.begin(), result.games.end(),
                [&](const Game& other) { return other.nameLower == g.nameLower; });
            if (same != result.games.end())
                *same = std::move(g);             // custom entry wins
            else
                result.games.push_back(std::move(g));
        }
    }
    catch (const std::exception& e)
    {
        result.error = std::string("Could not read custom_games.json: ") + e.what();
    }

    std::stable_sort(result.games.begin(), result.games.end(),
        [](const Game& a, const Game& b) { return a.nameLower < b.nameLower; });
}

bool SaveCustomGame(const std::filesystem::path& file, std::string name, std::string exe,
    std::string steamAppId, std::string manifest, bool exeHasFolder, std::string& error)
{
    auto trim = [](std::string& s)
        {
            while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n'))
                s.pop_back();
            size_t i = 0;
            while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n'))
                ++i;
            s.erase(0, i);
        };
    trim(name);
    trim(exe);
    trim(steamAppId);
    trim(manifest);
    std::replace(exe.begin(), exe.end(), '\\', '/');

    if (name.empty())
    {
        error = "Enter a game name.";
        return false;
    }
    if (exe.empty())
    {
        error = "Enter the exe path, e.g. Marathon.exe or x64\\Marathon.exe.";
        return false;
    }
    if (exe.find_first_of("<>:\"|?*") != std::string::npos || exe.front() == '/')
    {
        error = "The exe path must be relative to the game folder (no drive letters or special characters).";
        return false;
    }
    const std::string lowerExe = ToLowerAscii(exe);
    if (lowerExe.size() < 5 || lowerExe.compare(lowerExe.size() - 4, 4, ".exe") != 0)
    {
        error = "The exe path must end with .exe.";
        return false;
    }

    // Every folder name must be a plain name: no "..", no empty parts, no trailing dot/space.
    for (size_t start = 0; start <= exe.size();)
    {
        size_t end = exe.find('/', start);
        if (end == std::string::npos)
            end = exe.size();
        const std::string part = exe.substr(start, end - start);
        if (part.empty() || part == "." || part == ".." || part.back() == ' ' || part.back() == '.')
        {
            error = "The exe path contains an invalid folder name.";
            return false;
        }
        start = end + 1;
    }

    if (exeHasFolder && exe.find('/') == std::string::npos)
    {
        error = "With this option the exe path must start with the game folder, e.g. STRANGER THAN HEAVEN\\game.exe.";
        return false;
    }

    if (!steamAppId.empty() && !IsDigits(steamAppId))
    {
        error = "The Steam AppID must be a number (e.g. 3065800).";
        return false;
    }
    if (steamAppId.empty())
        manifest.clear();                         // a manifest only makes sense with an AppID
    if (manifest.size() > 4000)
    {
        error = "The manifest text is too long.";
        return false;
    }

    // Load what is already in the file (a missing file is fine, a broken one is not overwritten).
    json root = json::array();
    {
        std::ifstream in(file, std::ios::binary);
        if (in)
        {
            try
            {
                if (in.peek() == 0xEF)
                {
                    char bom[3] = {};
                    in.read(bom, 3);
                }
                root = json::parse(in);
            }
            catch (const std::exception& e)
            {
                error = std::string("custom_games.json is not valid JSON: ") + e.what();
                return false;
            }
            if (!root.is_array())
            {
                error = "custom_games.json must be a JSON array.";
                return false;
            }
        }
    }

    json entry = { { "name", name }, { "executables", json::array({ exe }) } };
    if (exeHasFolder)
        entry["exe_includes_folder"] = true;
    if (!steamAppId.empty())
        entry["steam_appid"] = steamAppId;
    if (!manifest.empty())
        entry["manifest"] = manifest;

    const std::string lowerName = ToLowerAscii(name);
    bool replaced = false;
    for (json& item : root)
    {
        if (item.is_object() && item.contains("name") && item["name"].is_string() &&
            ToLowerAscii(item["name"].get<std::string>()) == lowerName)
        {
            item = entry;
            replaced = true;
            break;
        }
    }
    if (!replaced)
        root.push_back(entry);

    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out)
    {
        error = "Could not write " + paths::ToUtf8(file);
        return false;
    }
    out << root.dump(2);
    return true;
}

bool ConvertDetectableList(const std::string& rawJson, std::string& cacheJson,
    size_t& gameCount, std::string& error)
{
    gameCount = 0;
    try
    {
        const json root = json::parse(rawJson);
        if (!root.is_array())
        {
            error = "unexpected answer from the server (not a list)";
            return false;
        }

        json out = json::array();
        for (const json& item : root)
        {
            if (!item.is_object() || !item.contains("name") || !item["name"].is_string() ||
                !item.contains("executables") || !item["executables"].is_array())
                continue;

            json exes = json::array();
            for (const json& e : item["executables"])
            {
                if (e.is_string())
                    exes.push_back(e.get<std::string>());
                else if (e.is_object() && e.contains("name") && e["name"].is_string() &&
                    e.value("os", std::string()) == "win32")
                    exes.push_back(e["name"].get<std::string>());
            }
            if (exes.empty() || item["name"].get<std::string>().empty())
                continue;

            json entry = { { "name", item["name"] }, { "executables", exes } };
            if (item.contains("steam_appid"))
            {
                std::string appId;
                const json& a = item["steam_appid"];
                if (a.is_string())
                    appId = a.get<std::string>();
                else if (a.is_number_unsigned())
                    appId = std::to_string(a.get<unsigned long long>());
                if (IsDigits(appId))
                    entry["steam_appid"] = appId;
            }
            out.push_back(std::move(entry));
        }

        if (out.empty())
        {
            error = "the server's list contained no Windows games";
            return false;
        }
        gameCount = out.size();
        cacheJson = out.dump();
        return true;
    }
    catch (const std::exception& e)
    {
        error = std::string("could not read the server's answer: ") + e.what();
        return false;
    }
}