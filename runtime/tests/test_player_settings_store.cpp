/* The saved player settings over the title's own values, in a build without
 * RECOMP_LAUNCHER (the in-game menu of such a build shows and saves them). */
#ifdef RECOMP_LAUNCHER
#error "this test covers the build without the launcher"
#endif
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "config_loader.h"
#include "player_settings.h"
#include "psx_path_utf8.h"
#include <cassert>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <iterator>
#include <sstream>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <csignal>
#include <sys/resource.h>
#include <unistd.h>
#endif
#include "../src/player_settings_store.inc"

static int failures = 0;
static void expect(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "FAIL %s\n", what);
    ++failures;
}
static std::string bytes(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
static void put(const std::filesystem::path& p, const std::string& text) {
    std::ofstream(p, std::ios::binary | std::ios::trunc) << text;
}

/* While it lives, a file cannot be read; `writes` instead: it can be read, but
 * a write into it fails after the file was opened, as on a full disk. */
struct Held {
#ifdef _WIN32
    HANDLE handle;
    Held(const std::filesystem::path& p, bool writes)
        : handle(CreateFileW(p.c_str(), GENERIC_READ | GENERIC_WRITE,
                             writes ? FILE_SHARE_READ | FILE_SHARE_WRITE : 0, nullptr, OPEN_EXISTING, 0, nullptr)) {
        if (writes) LockFile(handle, 0, 0, 0x10000, 0);
    }
    ~Held() { CloseHandle(handle); }
    static bool works() { return true; }
#else
    std::filesystem::path path;
    bool writes;
    rlimit before{};
    Held(const std::filesystem::path& p, bool w) : path(p), writes(w) {
        if (!writes) { std::filesystem::permissions(p, std::filesystem::perms::none); return; }
        std::signal(SIGXFSZ, SIG_IGN);
        getrlimit(RLIMIT_FSIZE, &before);
        rlimit small = before;
        small.rlim_cur = 16;
        setrlimit(RLIMIT_FSIZE, &small);
    }
    ~Held() {
        if (writes) setrlimit(RLIMIT_FSIZE, &before);
        else std::filesystem::permissions(path, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);
    }
    static bool works() { return geteuid() != 0; }   /* root reads everything */
#endif
};

/* settings.toml keeps what it holds when it cannot be read or written. */
static void never_lost(const std::filesystem::path& path) {
    const std::string good = "settings_format = 2\n[audio]\nvolume = 40\n[memcard]\ndir = \"cards\"\n";
    put(path, good);
    PlayerPreferences prefs = PSXRecompV4::load_user_settings(path);
    prefs.volume = 41;
    {
        Held held(path, true);
        expect(!PSXRecompV4::save_user_settings(path, prefs), "a write that fails is reported");
    }
    expect(bytes(path) == good, "a write that fails leaves the old settings");
    expect(PSXRecompV4::save_user_settings(path, prefs) && PSXRecompV4::load_user_settings(path).volume == 41,
           "the next save works");
    const std::string stem = path.filename().string();
    for (const auto& entry : std::filesystem::directory_iterator(path.parent_path())) {
        const std::string name = entry.path().filename().string();
        expect(name == stem || name.compare(0, stem.size(), stem) != 0, "no temporary file stays");
    }

    if (Held::works()) {
        put(path, good);
        {
            Held held(path, false);
            prefs = PSXRecompV4::load_user_settings(path);
        }
        expect(!prefs.parse_error, "a file that cannot be opened is not a broken file");
        expect(prefs.unreadable, "a file that cannot be opened is reported");
        prefs.volume = 41;
        prefs.has_volume = true;
        expect(!PSXRecompV4::save_user_settings(path, prefs) && bytes(path) == good,
               "settings that were not read do not replace the file");
    }

    const std::string title = "[game]\nname = \"A game\"\n[controller]\nmultitap_analog = true\n";
    const auto upsert = [&] { return PSXRecompV4::upsert_game_toml_controller_bool(path, "multitap_analog", false); };
    put(path, title);
    {
        Held held(path, true);
        expect(!upsert(), "a game.toml that cannot be written is reported");
    }
    expect(bytes(path) == title, "and keeps its text");
    if (Held::works()) {
        {
            Held held(path, false);
            expect(!upsert(), "a game.toml that cannot be read is not a missing one");
        }
        expect(bytes(path) == title, "and is not replaced");
    }
    expect(upsert() && bytes(path).find("multitap_analog = false") != std::string::npos, "then it is changed");

    /* A file the player made read-only stays as it is; other modes stay too. */
    using Perms = std::filesystem::perms;
    const auto mode = [&](Perms p) { std::filesystem::permissions(path, p); };
    put(path, good);
    prefs = PSXRecompV4::load_user_settings(path);
    prefs.volume = 41;
    if (Held::works()) {
        mode(Perms::owner_read | Perms::group_read | Perms::others_read);
        expect(!PSXRecompV4::save_user_settings(path, prefs), "a save into a read-only file is reported");
        expect(bytes(path) == good, "a read-only file keeps its text");
        expect((std::filesystem::status(path).permissions() & Perms::owner_write) == Perms::none, "and stays read-only");
    }
    mode(Perms::owner_read | Perms::owner_write);
    const Perms before = std::filesystem::status(path).permissions();
    expect(PSXRecompV4::save_user_settings(path, prefs) && PSXRecompV4::load_user_settings(path).volume == 41,
           "writable again, it is saved");
    expect(std::filesystem::status(path).permissions() == before, "a save keeps the file's mode");

    const std::string broken = good + "renderer = \n";
    put(path, broken);
    prefs = PSXRecompV4::load_user_settings(path);
    expect(prefs.parse_error && !prefs.unreadable, "a typing error is a broken file");
    prefs.volume = 41;
    prefs.has_volume = true;
    expect(!PSXRecompV4::save_user_settings(path, prefs) && bytes(path) == broken,
           "a file with a typing error is not written over");

    /* No file: nothing to protect. */
    std::filesystem::remove(path);
    prefs = PSXRecompV4::load_user_settings(path);
    expect(!prefs.parse_error && !prefs.unreadable, "a missing file is a first start");
    prefs.netplay_player_name = "a \"b\" \\ \x01\x7f";
    prefs.has_netplay_player_name = true;
    prefs.memcard_dir = std::filesystem::u8path("my \"cards\"");
    prefs.has_memcard_dir = true;
    prefs.p_device[0] = "pad\\1";
    prefs.has_p_device[0] = true;
    prefs.extra_player_settings["video.post_shader"] = "looks \"x\"";
    expect(PSXRecompV4::save_user_settings(path, prefs), "special characters are saved");
    const PlayerPreferences back = PSXRecompV4::load_user_settings(path);
    expect(!back.parse_error && back.netplay_player_name == prefs.netplay_player_name &&
               back.memcard_dir == prefs.memcard_dir && back.p_device[0] == prefs.p_device[0] &&
               back.extra_player_settings.count("video.post_shader") &&
               back.extra_player_settings.at("video.post_shader") == "looks \"x\"",
           "special characters come back unchanged");
    player_setting_typed_set(prefs, "memcard.dir", "\"D:/My saves\"");
    expect(prefs.memcard_dir == std::filesystem::u8path("D:/My saves"), "a folder pasted with its quotation marks");
    player_setting_typed_set(prefs, "memcard.dir", "my \"cards\"");
    expect(prefs.memcard_dir == std::filesystem::u8path("my \"cards\""), "quotation marks inside a folder's name");
}

/* What the menu changed waits until settings.toml has it. */
static void waits_for_a_save(const std::filesystem::path& path) {
    const std::string broken = "settings_format = 2\n[audio]\nvolume = \n";
    put(path, broken);
    PlayerSettingQueue queue;
    const int idle = -1;
    const auto save = [&](bool leaving) -> int {
        const auto taken = queue.take(leaving);
        return taken.empty() ? idle : queue.finish(taken, PlayerSettingQueue::write(path, taken));
    };
    queue.edits.push_back({"audio.volume", "30", false});
    expect(save(false) == PlayerSettingQueue::Failed, "a save that fails is told");
    expect(save(false) == idle, "nothing new: no new try and no new message");
    queue.edits.push_back({"video.scanlines", "true", false});
    expect(save(false) == PlayerSettingQueue::StillFailed, "a new change is a new try without a new message");
    expect(save(true) == PlayerSettingQueue::StillFailed, "leaving is a new try");
    expect(bytes(path) == broken && queue.edits.size() == 2, "the file and the changes are kept");
    queue.edits.push_back({"audio.volume", "35", false});
    put(path, "settings_format = 2\n[audio]\nvolume = 40\n");
    expect(save(false) == PlayerSettingQueue::Saved && queue.edits.empty(), "all of them are saved");
    const PlayerPreferences prefs = PSXRecompV4::load_user_settings(path);
    std::string scanlines;
    expect(prefs.volume == 35 && player_setting_typed_get(prefs, "video.scanlines", scanlines) && scanlines == "true",
           "the newest value stays");
    expect(save(true) == idle, "nothing waits");
    put(path, broken);
    queue.edits.push_back({"audio.volume", "30", false});
    expect(save(false) == PlayerSettingQueue::Failed, "the next series is told again");
}

/* The menu's video page hands over every field; only what it changed is saved. */
static void saves_only_what_changed() {
    PsxHostVideoSettings running{};
    running.renderer = 2;               /* from the command line */
    running.vsync = 1;
    running.internal_resolution = 4;
    PsxHostVideoSettings next = running, chosen = running;
    expect(player_video_edits(next, running, chosen, true).empty(), "nothing changed, nothing saved");
    next.vsync = 0;
    auto edits = player_video_edits(next, running, chosen, true);
    expect(edits.size() == 1 && edits[0].key == "video.vsync" && edits[0].value == "immediate", "only VSync");
    running = chosen = next;
    next.renderer = 1;
    next.render_thread = 1;
    PlayerPreferences prefs;
    for (const auto& e : player_video_edits(next, running, chosen, true)) player_setting_typed_set(prefs, e.key, e.value);
    expect(prefs.has_renderer && prefs.renderer == 1 && prefs.has_render_thread && prefs.render_thread &&
               !prefs.has_vsync && !prefs.has_present_thread && !prefs.has_fullscreen && !prefs.has_frame_generation,
           "the renderer and one thread");
    /* Both still run the old value until the next start. */
    chosen = next;
    next.renderer = 2;
    edits = player_video_edits(next, running, chosen, true);
    expect(edits.size() == 1 && edits[0].key == "video.renderer" && edits[0].value == "vulkan", "changed back");
    chosen = next = running;
    next.internal_resolution = PSX_IR_AUTO;
    edits = player_video_edits(next, running, chosen, true);
    expect(edits.size() == 1 && edits[0].key == "video.dynamic_resolution" && edits[0].value == "true", "Auto");
    next.internal_resolution = PSX_IR_DISPLAY;
    edits = player_video_edits(next, running, chosen, true);
    expect(edits.size() == 2 && edits[0].key == "video.internal_resolution" && edits[1].value == "false", "a resolution");
    expect(player_video_edits(next, running, chosen, false).empty(), "a resolution the session did not take");
}

int main() {
    const auto path = std::filesystem::temp_directory_path() /
        ("player-settings-store-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".toml");
    struct Cleanup { std::filesystem::path p; ~Cleanup() { std::error_code ec; std::filesystem::remove(p, ec); } } cleanup{path};
    const std::map<std::string, std::string> title = {
        {"video.internal_resolution", "4x"}, {"video.scanlines", "false"},
        {"video.texture_filtering", "bilinear"}, {"video.fov_scale", "1"}};

    /* No settings.toml: the title's values. */
    player_settings_configure(path, title);
    assert(s_player_setting_values == title);

    /* Saved values win, invalid ones do not. */
    { std::ofstream f(path); f << "settings_format = 2\n[video]\nscanlines = true\nfov_scale = 1.5\ntexture_filtering = \"wrong\"\n"; }
    player_settings_configure(path, title);
    assert(s_player_setting_values.at("video.scanlines") == "true");
    assert(s_player_setting_values.at("video.fov_scale") == "1.5");
    assert(s_player_setting_values.at("video.texture_filtering") == "bilinear");
    assert(s_player_setting_values.at("video.internal_resolution") == "4x");

    /* The in-game menu's settings: every one can be read, saved, reloaded and
     * removed again without touching the others. */
    player_settings_offer_devices(PSXRecompV4::kSpecialDevicesAll);
    int count = 0;
    const auto round_trip = [&](const PlayerSpec& spec) {
        const std::string id = PSXRecompV4::player_setting_id(spec);
        assert(player_menu_setting(id.c_str()));
        std::string value = "1";
        if (spec.kind == PlayerKind::Boolean) value = "true";
        else if (spec.kind == PlayerKind::Text) value = "cards";
        else if (spec.kind == PlayerKind::ResolutionFloor) value = "2x";
        else if (spec.kind == PlayerKind::Choice) value = std::string(spec.choices).substr(0, std::string(spec.choices).find(','));
        else if (spec.minimum > 1) value = player_setting_text((long long)spec.minimum);
        for (const char* other : {"50", "480", "16:9"})  /* settings that take only some numbers */
            if (!player_menu_setting_accepts(spec, value)) value = other;
        assert(player_menu_setting_accepts(spec, value));
        PlayerPreferences prefs;
        prefs.auto_skip_fmv = prefs.has_auto_skip_fmv = true;
        player_setting_typed_set(prefs, id, value);
        assert(PSXRecompV4::save_user_settings(path, prefs));
        prefs = PSXRecompV4::load_user_settings(path);
        std::string back;
        if (!player_setting_typed_get(prefs, id, back) || back != value) {
            std::fprintf(stderr, "%s: saved '%s', read '%s'\n", id.c_str(), value.c_str(), back.c_str());
            assert(false);
        }
        player_setting_typed_erase(prefs, id);
        assert(PSXRecompV4::save_user_settings(path, prefs));
        prefs = PSXRecompV4::load_user_settings(path);
        assert(!player_setting_typed_get(prefs, id, back) && prefs.has_auto_skip_fmv);
        ++count;
    };
    for (const auto& spec : kMenuPlayerSettings) round_trip(spec);
    each_player_setting(round_trip);
    assert(count > 50);

    /* A whole number written another way keeps its value. */
    PlayerPreferences volume;
    assert(player_menu_setting_accepts(*player_menu_setting("audio.volume"), "1e2"));
    player_setting_typed_set(volume, "audio.volume", "1e2");
    assert(volume.volume == 100);

    /* Fast-forward speed is kept in tenths, without binary rounding. */
    PlayerPreferences speed;
    std::string tenths;
    player_setting_typed_set(speed, "hotkeys.fast_forward_speed", "1.12");
    assert(player_setting_typed_get(speed, "hotkeys.fast_forward_speed", tenths) && tenths == "1.1");

    /* Player 1's dead zone: a player with one of their own keeps it, the
     * others follow, also when it changes again; reset removes it for them. */
    PlayerPreferences sticks;
    sticks.p_deadzone[1] = 9000; sticks.has_p_deadzone[1] = true;
    for (const char* step : {"2000", "4000"}) {
        player_setting_typed_set(sticks, "controller.p1_deadzone", step);
        assert(PSXRecompV4::save_user_settings(path, sticks));
        sticks = PSXRecompV4::load_user_settings(path);
        const int now = std::atoi(step);
        assert(sticks.p_deadzone[0] == now && sticks.p_deadzone[1] == 9000 && sticks.p_deadzone[2] == now);
    }
    player_setting_typed_erase(sticks, "controller.p1_deadzone");
    assert(PSXRecompV4::save_user_settings(path, sticks));
    sticks = PSXRecompV4::load_user_settings(path);
    assert(!sticks.has_p_deadzone[0] && sticks.p_deadzone[1] == 9000 && !sticks.has_p_deadzone[2]);
    assert(!player_menu_setting_accepts(*player_menu_setting("controller.p1_deadzone"), "32768"));
    /* A saved number of one's own is one, also when it is the title's and
     * player 1 has nothing saved; both rules, live and saved, agree. */
    sticks = {};
    sticks.p_deadzone[1] = 7849; sticks.has_p_deadzone[1] = true;
    assert(!player_deadzone_shared(sticks, 1) && player_deadzone_shared(sticks, 2));
    player_setting_typed_set(sticks, "controller.p1_deadzone", "3277");
    assert(PSXRecompV4::save_user_settings(path, sticks));
    sticks = PSXRecompV4::load_user_settings(path);
    assert(sticks.p_deadzone[1] == 7849 && !player_deadzone_shared(sticks, 1));
    assert(sticks.p_deadzone[2] == 3277 && player_deadzone_shared(sticks, 2));

    /* Refused: unknown ids, values out of range, a renderer or a device the
     * title does not offer. */
    assert(!player_menu_setting(nullptr) && !player_menu_setting("video.nope"));
    assert(!player_menu_setting_accepts(*player_menu_setting("audio.volume"), "101"));
    assert(!player_menu_setting_accepts(*player_menu_setting("hotkeys.fast_forward_speed"), "5.5"));
    assert(!player_menu_setting_accepts(*player_menu_setting("hotkeys.fast_forward_mode"), "off"));
    assert(!player_menu_setting_accepts(*player_menu_setting("video.window_width"), "100"));
    for (const char* bad : {"22", "99", "112", "999", "1000", "-1", "1.5", "2098152"})
        assert(!player_menu_setting_accepts(*player_menu_setting("hotkeys.rewind_pad"), bad));
    for (const char* good : {"0", "21", "100", "111", "1001", "1272", "2098151"})
        assert(player_menu_setting_accepts(*player_menu_setting("hotkeys.fast_forward_toggle_pad"), good));
    for (const char* bad : {"", "16", "16:", "1:3", "5:1", "0:9", "16:9 ", "wide"})
        assert(!player_menu_setting_accepts(*player_menu_setting("video.base_aspect"), bad));
    for (const char* good : {"4:3", "16:9", "2340:1080", "1:2", "4:1"})
        assert(player_menu_setting_accepts(*player_menu_setting("video.base_aspect"), good));
    assert(!player_menu_setting_accepts(*player_menu_setting("video.renderer"), "vulkan"));
    s_player_settings_vulkan = true;
    assert(player_menu_setting_accepts(*player_menu_setting("video.renderer"), "vulkan"));
    player_settings_offer_devices(PSXRecompV4::kSpecialDevicesNone);
    assert(!player_menu_setting("controller.mouse_capture") && player_menu_setting("controller.anti_deadzone"));
    never_lost(path);
    waits_for_a_save(path);
    saves_only_what_changed();
    if (failures) return 1;
    std::puts("player settings store: title values and saved choices without the launcher PASS");
}
