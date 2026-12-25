#pragma once

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <system_error>

/* Opt-in data folder for one run, named by whoever starts the game: a script,
 * a package or an external launcher. --data-dir names it on the command line.
 * RECOMP_DATA_DIR is the variable; RECOMPLAUNCHER_DATA, which one launcher
 * already sets, is accepted after it.
 *
 * Everything the runtime writes for a player goes there: settings, saves, key
 * binds, mods, caches, reports. Shipped files stay in the program folder. With
 * none of the three every caller keeps its usual places. Nothing is moved
 * between the two (docs/DATA_FOLDER.md).
 *
 * main() settles the choice once (psx_host_data_dir_settle). After that a
 * folder is used only when it is absolute, exists and can be written. */

/* 1 when a file can be created in `folder`. Remembered per folder, so one run
 * does not change its mind half way. A folder that is not there yet is not
 * remembered: settling the choice may make it. */
inline bool psx_host_data_dir_usable(const std::filesystem::path& folder) {
    static std::mutex mutex;
    static std::map<std::filesystem::path, bool> known;
    if (!folder.is_absolute()) return false;
    std::lock_guard<std::mutex> lock(mutex);
    const auto found = known.find(folder);
    if (found != known.end()) return found->second;
    std::error_code error;
    if (!std::filesystem::is_directory(folder, error) || error) return false;
    bool& usable = known[folder];
    const auto probe = folder / (".write-test-" + std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count()));
#if defined(_WIN32)
    std::FILE* file = _wfopen(probe.c_str(), L"wb");
#else
    std::FILE* file = std::fopen(probe.c_str(), "wb");
#endif
    if (!file) return false;
    std::fclose(file);
    std::filesystem::remove(probe, error);
    return usable = true;
}

/* The run's own data folder, or an empty path: keep the usual places. */
inline std::filesystem::path psx_host_data_dir() {
#if defined(_WIN32)
    const wchar_t* named[] = {_wgetenv(L"RECOMP_DATA_DIR"), _wgetenv(L"RECOMPLAUNCHER_DATA")};
#else
    const char* named[] = {std::getenv("RECOMP_DATA_DIR"), std::getenv("RECOMPLAUNCHER_DATA")};
#endif
    for (const auto* value : named) {
        if (!value || !*value) continue;
        const std::filesystem::path folder(value);
        if (psx_host_data_dir_usable(folder)) return folder;
    }
    return {};
}

/* Name `folder` in RECOMP_DATA_DIR for this process and the ones it starts;
 * an empty path removes the variable. */
inline void psx_host_data_dir_export(const std::filesystem::path& folder) {
#if defined(_WIN32)
    _wputenv_s(L"RECOMP_DATA_DIR", folder.c_str());
#else
    if (folder.empty()) unsetenv("RECOMP_DATA_DIR");
    else setenv("RECOMP_DATA_DIR", folder.c_str(), 1);
#endif
}

/* Choose the data folder for this run, before the first player file is read.
 * `asked` is the absolute --data-dir path, empty when the option is not given;
 * then the variables decide. A missing folder is made. On return
 * RECOMP_DATA_DIR names the folder in use, or is unset when there is none:
 * child processes and the C code (host_report_path.h) read it there.
 *
 * False: the folder asked for by option cannot be used. The caller must stop,
 * since the usual places are not where the player's files were asked to go.
 * A variable that cannot be used is passed over instead and named in
 * `skipped`: it may be left over from another program. */
inline bool psx_host_data_dir_settle(std::filesystem::path asked,
                                     std::filesystem::path* skipped = nullptr) {
    const auto tidy = [](std::filesystem::path folder) {
        folder = folder.lexically_normal();
        /* "data/" and "data" are one folder; keep "/" and "C:\\". */
        if (!folder.has_filename() && folder != folder.root_path()) folder = folder.parent_path();
        return folder;
    };
    const auto prepare = [](const std::filesystem::path& folder) {
        if (!folder.is_absolute()) return false;
        std::error_code error;
        if (!std::filesystem::is_directory(folder, error))
            std::filesystem::create_directories(folder, error);
        return psx_host_data_dir_usable(folder);
    };
    if (!asked.empty()) {
        asked = tidy(asked);
        if (!prepare(asked)) return false;
        psx_host_data_dir_export(asked);
        return true;
    }
#if defined(_WIN32)
    const wchar_t* named[] = {_wgetenv(L"RECOMP_DATA_DIR"), _wgetenv(L"RECOMPLAUNCHER_DATA")};
#else
    const char* named[] = {std::getenv("RECOMP_DATA_DIR"), std::getenv("RECOMPLAUNCHER_DATA")};
#endif
    std::filesystem::path chosen;
    for (const auto* value : named) {
        if (!value || !*value) continue;
        const auto folder = tidy(value);
        if (prepare(folder)) { chosen = folder; break; }
        if (skipped && skipped->empty()) *skipped = folder;
    }
    psx_host_data_dir_export(chosen);
    return true;
}

/* Where the shipped files are when a run has a data folder (Linux). `started`
 * is argv[0], `image` the program file itself. A start script may run the
 * program through a link in the folder it has unpacked the files to; without a
 * game config there, the link is only a link. */
inline std::filesystem::path psx_host_shipped_dir(const std::filesystem::path& started,
                                                  const std::filesystem::path& image) {
    std::error_code error;
    if (started.has_parent_path()) {   /* a bare name was found through PATH */
        const auto folder = std::filesystem::absolute(started, error).parent_path();
        if (std::filesystem::is_regular_file(folder / "game.toml", error) ||
            std::filesystem::is_regular_file(
                folder / (started.filename().string() + ".game.toml"), error))
            return folder;
    }
    return image.parent_path();
}

/* 1 when `program` holds settings or memory cards from before the player had a
 * data folder, and `data` has nothing of the player's yet. */
inline bool psx_host_old_player_files(const std::filesystem::path& program,
                                      const std::filesystem::path& data) {
    const auto has = [](const std::filesystem::path& folder) {
        std::error_code error;
        if (std::filesystem::exists(folder / "settings.toml", error)) return true;
        for (const auto& cards : {folder, folder / "saves"})
            for (std::filesystem::directory_iterator file(cards, error), end;
                 !error && file != end; file.increment(error))
                if (file->path().extension() == ".mcd") return true;
        return false;
    };
    std::error_code error;
    /* keybinds.ini is written at the first start; a release may ship one. */
    return !std::filesystem::exists(data / "keybinds.ini", error) && !has(data) && has(program);
}

/* Rebuildable files go in <data>/cache, apart from saves and settings. */
inline std::filesystem::path psx_host_cache_dir() {
    const auto data = psx_host_data_dir();
    return data.empty() ? data : data / "cache";
}
