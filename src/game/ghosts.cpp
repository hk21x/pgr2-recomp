// ghosts_ahead: a ghost only shows once it is ahead of the player. A ghost driving about as fast is on top of the player's
// own car, or right in front of its nose, for most of a lap: what shows there is the ghost, not the road.
//
// A car (they are at 0x297390 + 0x1C00, one every 0x6990 bytes): +0x34 the row of its matrix that points back, +0x44 its
// place, +0xAC its length, +0x94 whose it is, there +0x19C8 the kind (3 a ghost). The view being drawn: 0x3CD804, +0x10 its
// camera, there +0x128 the mode (3 behind the car, 4 in it) and +0x140 the car it follows.
#include <algorithm>
#include <cstring>

#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "xdk/hle.h"

namespace pgr2 {
extern bool ghosts_ahead;  // src/common/game_info.cpp
}

namespace {

using kernel::R32;

float F(uint32_t va) {
    const uint32_t v = R32(va);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}

bool IsGhost(uint32_t car) {
    const uint32_t whose = R32(car + 0x94);
    return whose && R32(whose + 0x19C8) == 3;
}

// how much of a ghost shows, 0 to 1: nothing until its tail is one car's length ahead of the nose of the car the camera
// follows, all of it from two. The other cameras (replays, the flight before the start) show it as ever
float Shows(uint32_t ghost) {
    const uint32_t view = R32(0x3CD804), camera = view ? R32(view + 0x10) : 0;
    if (!pgr2::ghosts_ahead || !camera) return 1;
    const uint32_t mode = R32(camera + 0x128), own = R32(camera + 0x140);
    if ((mode != 3 && mode != 4) || !own || own == ghost || IsGhost(own)) return 1;
    float ahead = 0;
    for (uint32_t i = 0; i < 12; i += 4) ahead -= (F(ghost + 0x44 + i) - F(own + 0x44 + i)) * F(own + 0x34 + i);
    const float length = std::clamp(F(own + 0xAC), 3.0f, 6.0f), theirs = std::clamp(F(ghost + 0xAC), 3.0f, 6.0f);
    const float t = std::clamp((ahead - (length + theirs) / 2) / length - 1, 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

void WF(uint32_t va, float f) {
    uint32_t v;
    std::memcpy(&v, &f, 4);
    kernel::W32(va, v);
}

float g_smoke = 1;  // how much of the smoke just being drawn shows

}  // namespace

namespace pgr2 {
// whether what a car throws up is hidden with it: tyre smoke and tracks, sparks, splinters, flames from the exhaust. Asked
// by the gate before them (0x1C9C0, src/game/hooks.cpp)
bool HidesEffects(uint32_t car) {
    if (!ghosts_ahead || !IsGhost(car) || Shows(car) > 0) return false;
    kernel::G<uint8_t>(car + 0x1508) = 0;  // a flame waits for the view that draws it: not until the ghost shows again
    return true;
}
}  // namespace pgr2

// whether a view shows a car (thiscall, al), asked before each of its passes: the body, its shadow, its name
X86_EXTERN_FUNC(__imp__sub_0001C900);
X86_FUNC(sub_0001C900) {
    const uint32_t car = ctx.ecx;
    __imp__sub_0001C900(ctx, base);
    if (pgr2::ghosts_ahead && (ctx.eax & 0xFF) && IsGhost(car) && Shows(car) <= 0) ctx.eax &= ~0xFFu;
}

// draws a car's parts (thiscall: which body, the way, 7 see-through, ...); +0x1524 how solid it is, set just before
X86_EXTERN_FUNC(__imp__sub_00022470);
X86_FUNC(sub_00022470) {
    const uint32_t car = ctx.ecx;
    if (pgr2::ghosts_ahead && R32(ctx.esp + 8) == 7 && IsGhost(car)) WF(car + 0x1524, F(car + 0x1524) * Shows(car));
    __imp__sub_00022470(ctx, base);
}

// draws a wheel's smoke (thiscall), which lies in its car; 0xF6F80 (thiscall: the colour, how much of its alpha stays) each puff
X86_EXTERN_FUNC(__imp__sub_000F8F50);
X86_FUNC(sub_000F8F50) {
    constexpr uint32_t kCars = 0x297390 + 0x1C00, kSize = 0x6990;
    const uint32_t n = (ctx.ecx - kCars) / kSize, car = kCars + n * kSize;
    g_smoke = pgr2::ghosts_ahead && ctx.ecx >= kCars && n < 8 && IsGhost(car) ? Shows(car) : 1;
    __imp__sub_000F8F50(ctx, base);
    g_smoke = 1;
}
X86_EXTERN_FUNC(__imp__sub_000F6F80);
X86_FUNC(sub_000F6F80) {
    if (g_smoke < 1) WF(ctx.esp + 4, F(ctx.esp + 4) * g_smoke);
    __imp__sub_000F6F80(ctx, base);
}
