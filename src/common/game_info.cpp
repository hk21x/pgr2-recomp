#include <cstdlib>

#if __has_include(<toml++/toml.hpp>)  // not in the headless harness, which has no settings file
#include <toml++/toml.hpp>
#define PGR2_HAS_TOML 1
#endif

#include "app/app.h"
#include "core/input.h"

void InstallDrawFilter();  // src/game/draw_filter.cpp

namespace pgr2 {
extern bool skip_intro, hide_hud, dlc;
extern uint32_t fov_percent, draw_distance_percent;
std::vector<achievements::Def> AchievementSet();    // src/game/achievement_set.cpp
void WheelFeel(input::WheelFeel& feel);             // src/game/wheel_feel.cpp
float MusicLevel();                                 // src/game/hooks.cpp
extern bool medal_by_result;
}

namespace pgr2 {
extern uint32_t race_fps;
// the frame rate cap, 60 unless changed, must not hold races under the rate chosen for them
void RaiseFrameCap() {
    app::Settings& s = app::Get();
    if (race_fps > 60 && s.fps_cap && s.fps_cap < race_fps) s.fps_cap = race_fps;
}
}  // namespace pgr2

namespace {
#ifdef PGR2_HAS_TOML
// a settings file from when this was the switch race_60fps
void LoadOld(const void* table) {
    const toml::table& t = *static_cast<const toml::table*>(table);
    if (!t.contains("race_fps") && t["race_60fps"].value_or(false)) pgr2::race_fps = 60;
}
#else
constexpr void (*LoadOld)(const void*) = nullptr;
#endif

// PGR2_SKIP_INTRO=1, PGR2_HIDE_HUD=1 and PGR2_FOV=percent set those options without a settings file (the headless harness has none)
void Init() {
    if (const char* e = std::getenv("PGR2_SKIP_INTRO"); e && *e == '1') pgr2::skip_intro = true;
    if (const char* e = std::getenv("PGR2_DLC"); e && *e == '1') pgr2::dlc = true;
    if (const char* e = std::getenv("PGR2_MEDAL")) pgr2::medal_by_result = *e == '1';
    if (const char* e = std::getenv("PGR2_HIDE_HUD"); e && *e == '1') pgr2::hide_hud = true;
    if (const char* e = std::getenv("PGR2_FOV")) pgr2::fov_percent = uint32_t(std::atoi(e));
    if (const char* e = std::getenv("PGR2_DRAW")) pgr2::draw_distance_percent = uint32_t(std::atoi(e));
    InstallDrawFilter();  // after the options: the DLC setting picks its part
    pgr2::RaiseFrameCap();
}
}  // namespace

namespace pgr2 {
uint32_t race_fps = 30;  // the frame rate of races, 30 as on the console (src/game/hooks.cpp)
bool medal_by_result = false;  // no difficulty choice, the medal by what was reached (src/game/medal_by_result.cpp)
bool skip_intro = false;  // no intro movies at start (src/game/hooks.cpp)
bool hide_hud = false;    // no race HUD, for screenshots (src/game/hooks.cpp)
uint32_t fov_percent = 100;  // the race cameras' field of view, percent of the console's (src/game/hooks.cpp)
uint32_t draw_distance_percent = 100;  // how far the race cameras see, percent of the console's (src/game/hooks.cpp)
bool dlc = false;  // the Xbox Live city packs in T:\$C, on the disc's game (src/game/dlc.cpp)
}

// PGR2 asks for one vertical blank a frame in its menus and two in its races (D3D_PresentInterval), and steps its
// races by a fixed 1/30 s a frame; the runtime paces by that, so the default fps_cap of 60 runs both at console speed.

// what the runtime asks of the game; strings must be set, hooks may stay null
const app::GameInfo app::kGame = {
    .title = L"Project Gotham Racing 2",  // window and splash
    .short_title = L"PGR2",               // message boxes
    .name = L"PGR2",                      // window classes, crash dumps, handover event
    .log = "pgr2",                        // log file prefix
    .settings = "pgr2.toml",              // settings file beside the exe
    .splash = L"splash",                  // optional splash.png or splash.bmp beside the exe
    .missing = L"Put the game in the assets folder: its disc image (.iso), or default.xbe with its folders beside it.",
    .images = {{"default.xbe", "PGR2"}},  // each recompiled xbe and its exe, for title launches
    // game settings kept in the settings file
    .options = {{"skip_intro", &pgr2::skip_intro, nullptr, "Skip intro movies", "At the next start."},
                {"medal_by_result", &pgr2::medal_by_result, nullptr, "Medal by result",
                 "No difficulty choice in Kudos World Series and Arcade: the medal for what you reached. From the next race."},
                {"hide_hud", &pgr2::hide_hud, nullptr, "Hide the race HUD", "For screenshots and replays; at once."},
                {"fov_percent", nullptr, &pgr2::fov_percent, "Race camera field of view (%)",
                 "100 is the console's; 50 to 200, at once."},
                {"draw_distance_percent", nullptr, &pgr2::draw_distance_percent, "Draw distance (%)",
                 "100 is the console's; 25 to 400, from the next race. Experimental: most streets end before it."},
                {"race_fps", nullptr, &pgr2::race_fps, "Race frame rate",
                 "30 (the console's), 60, 90, 120 or 144; at the next start. Same physics. Above 60 busy streets dip on most CPUs."},
                {"dlc", &pgr2::dlc, nullptr, "Xbox Live DLC cities (experimental)",
                 "Paris and Long Beach from your packs in hdd\\E\\TDATA\\4d53004b\\$C (WINDOWS.md); at the next start."}},
    .load = LoadOld,                      // reads more from the settings file's toml::table
    .save = nullptr,                      // writes more into it
    .init = Init,                         // after the settings load, before the window and boot
    .loaded = nullptr,                    // image in memory, before its entry point runs
    .window = nullptr,                    // the game window is up
    .message = nullptr,                   // window messages first; true takes one
    .ui = nullptr,                        // ImGui drawing each frame
    .pad = nullptr,                       // changes a polled pad
    .rumble = nullptr,                    // changes a rumble before it is set
    .achievements = pgr2::AchievementSet(),  // conditions on guest memory, checked each frame
    // the North American release (region NA+Japan, version 5): its default.xbe differs from the PAL one (version 2)
    // only in the signature and certificate, every section byte for byte the same. Media patched copies of either (run
    // from a modded console's hard disk): one byte, 0x193964 jge to jmp after XapiVerifyMediaInDrive in the XAPI start,
    // code the host replaces
    .same_code = {"676895b86f01938804c5f1cdcad8b44044295cb4", "ec6e902fc167de349f1dc1838a7441dfff932c62",
                  "acd776330a9b903fd567b544cf7ece0f612f6c7d", "702b79fd3bc844a413cbc26404718b1bf7e44e87"},  // a package is built from one of them
    .wheel = pgr2::WheelFeel,  // a steering wheel's force feedback follows the player's car
    .send_level = pgr2::MusicLevel,  // the radio, heard through the effect sends, at the music volume
    .edge_fills = false,  // ultrawide: the HUD's dark backdrops squeezed with its text, not reaching the screen's sides
    .sharpen_2d = true,
    .languages = {1, 2, 3, 4, 5, 6, 7, 8},  // the disc's; Portuguese has text files but the game runs it as English              // menus, HUD and text drawn from enlarged, sharpened copies of their textures
    .auto_fills_screen = true,  // "From Screen" on an ultrawide: the 3D views widened to it, the HUD 16:9 (hooks.cpp ApplyAspect)
    .fill_follows_live = true,  // its views are reshaped when that changes in play (hooks.cpp Reshape)
    .fills_narrow_screens = true,  // a 16:10 screen: the 4:3 mode, its 3D views widened (src/game/hooks.cpp ApplyAspect)
};
