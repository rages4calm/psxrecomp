/* Where caches and playtest recordings go, with and without an opt-in data folder. */
#include "host_data_dir.h"
#include "host_report_path.h"
#include "playtest_diagnostic_paths.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace fs = std::filesystem;

#if defined(_WIN32)
static void set_env(const wchar_t* name, const fs::path::value_type* value) {
    _wputenv_s(name, value ? value : L"");
}
#define TEXT_(text) L##text
#else
static void set_env(const char* name, const fs::path::value_type* value) {
    if (value) setenv(name, value, 1);
    else unsetenv(name);
}
#define TEXT_(text) text
#endif
/* The variable an existing launcher sets, and the neutral one that wins. */
static void set_data(const fs::path::value_type* value) { set_env(TEXT_("RECOMPLAUNCHER_DATA"), value); }
static void set_neutral(const fs::path::value_type* value) { set_env(TEXT_("RECOMP_DATA_DIR"), value); }

static int failures = 0;

static void expect(int line, const fs::path& got, const fs::path& want) {
    if (got == want) return;
    std::fprintf(stderr, "line %d: got '%s', want '%s'\n", line,
                 psx_playtest_diagnostic_utf8(got).c_str(),
                 psx_playtest_diagnostic_utf8(want).c_str());
    ++failures;
}
#define EXPECT(got, want) expect(__LINE__, (got), (want))

int main() {
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path temp = fs::temp_directory_path() / ("psx-host-data-" + std::to_string(nonce));
    const fs::path data = temp / fs::u8path("Caf\xC3\xA9 data");
    const fs::path other = temp / "other";
    fs::create_directories(data);
    fs::create_directories(other);
    const fs::path missing = temp / "missing", file = temp / "file", blocked = temp / "blocked";
    std::ofstream(file) << "not a folder";
    fs::create_directories(blocked);
#if !defined(_WIN32)
    fs::permissions(blocked, fs::perms::owner_read | fs::perms::owner_exec);
#endif
    set_neutral(nullptr);

    // Without a usable folder nothing changes, whichever variable names it.
    for (int neutral = 0; neutral < 2; ++neutral)
    for (const fs::path::value_type* value : {(const fs::path::value_type*)nullptr,
                                              TEXT_(""), TEXT_("recompdata"),
                                              missing.c_str(), file.c_str()}) {
        set_data(neutral ? nullptr : value);
        set_neutral(neutral ? value : nullptr);
        EXPECT(psx_host_data_dir(), fs::path());
        EXPECT(psx_host_cache_dir(), fs::path());
        EXPECT(psx_playtest_diagnostic_directory(data, true), data / "saves" / "diagnostics");
        EXPECT(psx_playtest_diagnostic_directory(other, true), other / "saves" / "diagnostics");
        EXPECT(psx_playtest_diagnostic_directory(other, false), other / "saves" / "diagnostics");
    }

    set_neutral(nullptr);
    // A value that cannot be used never leaves anything behind.
    if (fs::exists(missing)) { std::fprintf(stderr, "missing folder was created\n"); ++failures; }
#if !defined(_WIN32)
    if (geteuid() != 0) {
        set_data(blocked.c_str());
        EXPECT(psx_host_data_dir(), fs::path());
    }
#endif

    // The neutral name wins, and an unusable one falls through.
    set_data(other.c_str());
    set_neutral(data.c_str());
    EXPECT(psx_host_data_dir(), data);
    set_neutral(missing.c_str());
    EXPECT(psx_host_data_dir(), other);
    set_neutral(nullptr);
    set_data(nullptr);
    set_neutral(data.c_str());
    EXPECT(psx_host_cache_dir(), data / "cache");
    set_neutral(nullptr);
    if (!fs::is_empty(data)) { std::fprintf(stderr, "write test left a file\n"); ++failures; }

    // With a usable folder: caches in <data>/cache. The runtime's own root
    // records to <data>/diagnostics, beside saves: the data folder on Linux,
    // the game's own folder (`other` here) on Windows.
    set_data(data.c_str());
    EXPECT(psx_host_data_dir(), data);
    EXPECT(psx_host_cache_dir(), data / "cache");
    EXPECT(psx_playtest_diagnostic_directory(data, true), data / "diagnostics");
    EXPECT(psx_playtest_diagnostic_directory(other, true), data / "diagnostics");
    EXPECT(psx_playtest_diagnostic_session_directory(other, "SLUS-00001", "session-1", true),
           data / "diagnostics" / "session-1");
    // A root a test or tool names keeps <root>/saves/diagnostics.
    EXPECT(psx_playtest_diagnostic_directory(data, false), data / "saves" / "diagnostics");
    EXPECT(psx_playtest_diagnostic_directory(other, false), other / "saves" / "diagnostics");
    EXPECT(psx_playtest_diagnostic_session_directory(other, "SLUS-00001", "session-2"),
           other / "saves" / "diagnostics" / "session-2");
#if defined(_WIN32)
    // Windows: the runtime's default root is the exe folder.
    const fs::path exe_folder = psx_playtest_diagnostic_application_directory();
    EXPECT(psx_playtest_diagnostic_directory(exe_folder, true), data / "diagnostics");
    EXPECT(psx_playtest_diagnostic_directory(exe_folder, false), exe_folder / "saves" / "diagnostics");
#endif

    // Settling the choice at startup. No option and no variable: as before.
    char report[1100];
    const auto in_use = [&]() { return psx_host_data_dir(); };
    const auto check = [&](int line, bool ok, const char* what) {
        if (!ok) { std::fprintf(stderr, "line %d: %s\n", line, what); ++failures; }
    };
    fs::path skipped;
    set_data(nullptr);
    set_neutral(nullptr);
    check(__LINE__, psx_host_data_dir_settle({}, &skipped) && skipped.empty(), "nothing asked");
    EXPECT(in_use(), fs::path());
    EXPECT(psx_host_report_path("report.json", report, sizeof report), fs::path("report.json"));

    // The launcher's variable: a missing folder is made, a trailing separator
    // is dropped, and C code sees the folder too.
    const fs::path fresh = temp / "fresh" / fs::u8path("d\xC3\xA9j\xC3\xA0");
    set_data((fresh / "").c_str());
    check(__LINE__, psx_host_data_dir_settle({}, &skipped) && skipped.empty(), "launcher variable");
    EXPECT(in_use(), fresh);
    check(__LINE__, fs::is_directory(fresh), "missing folder was not made");
    if (psx_playtest_diagnostic_utf8(fresh) == fresh.string())  // no UTF-8 code page: C sees "?"
        EXPECT(fs::path(psx_host_report_path("report.json", report, sizeof report)),
               fresh / "report.json");
    check(__LINE__, psx_host_report_path("report.json", report, 8) != report, "cut report path");

    // The option wins over both variables and is exported for child processes.
    const fs::path option = temp / "option";
    set_neutral(other.c_str());
    check(__LINE__, psx_host_data_dir_settle(option), "option");
    EXPECT(in_use(), option);
    // An option that cannot be used stops the start; nothing else is chosen.
    check(__LINE__, !psx_host_data_dir_settle(file / "below a file"), "unusable option accepted");
    check(__LINE__, !psx_host_data_dir_settle(fs::path("relative")), "relative option accepted");
    check(__LINE__, !fs::exists("relative"), "relative option made a folder");

    // Unusable variables are passed over, named, and leave no choice behind.
    set_neutral(TEXT_("relative"));
    check(__LINE__, psx_host_data_dir_settle({}, &skipped), "unusable variable");
    EXPECT(skipped, fs::path("relative"));
    EXPECT(in_use(), fresh);
    set_neutral((file / "x").c_str());
    set_data(nullptr);
    skipped.clear();
    check(__LINE__, psx_host_data_dir_settle({}, &skipped), "unusable variable alone");
    EXPECT(skipped, file / "x");
    EXPECT(in_use(), fs::path());
    EXPECT(psx_host_report_path("report.json", report, sizeof report), fs::path("report.json"));

    // Asked about before it is made, as main() does for the program's folder.
    for (const bool by_option : {true, false}) {
        const fs::path later = temp / (by_option ? "later-option" : "later-variable");
        set_neutral(nullptr);
        set_data(later.c_str());
        EXPECT(in_use(), fs::path());
        skipped.clear();
        check(__LINE__, psx_host_data_dir_settle(by_option ? later : fs::path(), &skipped),
              "folder asked about too early");
        EXPECT(skipped, fs::path());
        EXPECT(in_use(), later);
    }

    // The shipped files of a start script that runs a link in the folder it
    // unpacked them to are beside the link, else beside the program itself.
    const fs::path unpacked = temp / "unpacked", image = temp / "mount" / "bin" / "game";
    const fs::path set = temp / "set", links = temp / "links";
    for (const auto& folder : {unpacked, set, links}) fs::create_directories(folder);
    std::ofstream(unpacked / "game.toml") << "";
    std::ofstream(set / "leon.game.toml") << "";
    EXPECT(psx_host_shipped_dir(unpacked / ".game-runtime", image), unpacked);
    EXPECT(psx_host_shipped_dir(set / "leon", image), set);
    EXPECT(psx_host_shipped_dir(set / "claire", image), image.parent_path());
    EXPECT(psx_host_shipped_dir(links / "game", image), image.parent_path());
    EXPECT(psx_host_shipped_dir({}, image), image.parent_path());
    // A bare name was found through PATH, not in the working folder.
    fs::current_path(unpacked);
    EXPECT(psx_host_shipped_dir("game", image), image.parent_path());
    check(__LINE__, fs::equivalent(psx_host_shipped_dir(fs::path(".") / "game", image), unpacked),
          "a relative path counts from the working folder");
    fs::current_path(temp);

    // Files from before there was a data folder: told of only while the data
    // folder has none of its own.
    const fs::path program = temp / "program", empty = temp / "empty";
    fs::create_directories(program / "saves");
    fs::create_directories(empty / "saves");
    const auto old_files = [&]() { return psx_host_old_player_files(program, empty); };
    check(__LINE__, !old_files(), "nothing in either folder");
    std::ofstream(program / "keybinds.ini") << "";   // a release may ship this one
    check(__LINE__, !old_files(), "a shipped file is not the player's");
    std::ofstream(program / "saves" / "card1.mcd") << "";
    check(__LINE__, old_files(), "an old memory card");
    check(__LINE__, !psx_host_old_player_files(program, program), "one folder");
    for (const char* own : {"settings.toml", "keybinds.ini", "saves/card1.mcd", "card2.mcd"}) {
        std::ofstream(empty / own) << "";
        check(__LINE__, !old_files(), own);
        fs::remove(empty / own);
    }
    fs::remove(program / "saves" / "card1.mcd");
    std::ofstream(program / "settings.toml") << "";
    check(__LINE__, old_files(), "old settings");

    set_neutral(nullptr);
    set_data(nullptr);
    std::error_code error;
    fs::permissions(blocked, fs::perms::owner_all, error);
    fs::remove_all(temp, error);
    if (failures) return 1;
    std::printf("PASS host data folder\n");
    return 0;
}
