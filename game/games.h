#pragma once

#include <filesystem>
#include <string>
#include <vector>

struct Game
{
    std::string              name;
    std::string              nameLower;     // ASCII-lowercased, for searching
    std::vector<std::string> executables;   // Windows exe names exactly as Discord lists them
    bool                     exeHasFolder = false;  // exe path already starts with the game folder ("FOLDER\game.exe")
    std::string              steamAppId;    // optional: create steamapps\appmanifest_<id>.acf while running
    std::string              manifest;      // optional custom manifest text (empty = default template)

    // Default manifest text built from the AppID and the game's folder name.
    std::string DefaultManifest() const;

    // Folder name made from the game name (illegal characters removed).
    std::filesystem::path FolderName() const;

    // <FolderName>\<first exe>, e.g. "Valorant\VALORANT.exe" or "Battlefield 1\bf1\bf1.exe".
    // Empty if the game has no executables.
    std::filesystem::path RelativeExePath() const;

    bool MatchesSearch(const std::string& lowerQuery) const;
};

struct GameListResult
{
    std::vector<Game> games;
    std::string       error;        // empty on success
    unsigned long long fileBytes = 0;  // size of the file on disk
    size_t            entryCount = 0;  // entries found in the file (usable or not)
};

GameListResult LoadGameList(const std::filesystem::path& file);

// Adds games from a user-made file (same format as the cache: name + exe names) to an already
// loaded list. An entry with the same name replaces the existing one. A missing file is fine.
void AddCustomGames(GameListResult& result, const std::filesystem::path& file);

// Validates one custom game and saves it to custom_games.json (an entry with the same name is
// replaced). `exe` is a path inside the game folder, e.g. "game.exe" or "x64\game.exe".
bool SaveCustomGame(const std::filesystem::path& file, std::string name, std::string exe,
    std::string steamAppId, std::string manifest, bool exeHasFolder, std::string& error);

// Turns the raw answer of Discord's "detectable applications" API into our small cache
// format (name + Windows exe names). Returns false and sets error if nothing usable.
bool ConvertDetectableList(const std::string& rawJson, std::string& cacheJson,
    size_t& gameCount, std::string& error);

// ASCII lowercase copy of a string.
std::string ToLowerAscii(std::string s);