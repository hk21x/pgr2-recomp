// motion_blur: the race view blurred by the camera's movement over a shutter's time, off as on the console when 0.
//
// The race view is drawn by 0x17FCC0 (thiscall on the view: +0x10 its camera, +0x14 a mirror, +0x18 the far distance,
// +0x28..+0x34 its box on the 640x480 screen, +0x44 the depth buffer's units, +0xF0 world to view, +0x130 the projection,
// row vectors). The rear view mirror and the HUD are drawn after it, over its picture. So when it returns the renderer is
// asked for its effects (gpu::ViewEffects) with this frame's matrices and the last one's, and what comes after stays sharp.
//
// The cars: 0x297390, +0xC how many, from +0x1C00 one every 0x6990 bytes: +0x14 car to world (rows across, up, back, place),
// +0x98 the middle of its box, +0xA8, +0xAC, +0xB0 the box's width, length, height; 0x388 before it its body, with +0x148 the speed.
// The box ends some 15 cm above the road, the wheels stand out below it: +0x4748, every 0x104 bytes, is where each touches the
// road, in the world.
// A car's +0x94: whose it is, there +0x19C8 the kind (3 a ghost).
// The camera: +0x128 its mode (3 behind the car, 4 in it, 12 over the city), +0x140 the car it follows.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <vector>

#include "gpu/view_effects.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "xdk/d3d8.h"
#include "xdk/hle.h"

namespace pgr2 {

extern uint32_t motion_blur;  // src/common/game_info.cpp

namespace {

constexpr uint32_t kCars = 0x297390, kFirst = 0x1C00, kStride = 0x6990;

float F(uint32_t va) {
    float f;
    std::memcpy(&f, &kernel::G<uint32_t>(va), 4);
    return f;
}

// row vectors: a point times this, the last row its place
struct Matrix {
    double m[4][4];
};
Matrix Read(uint32_t va) {
    Matrix r;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) r.m[i][j] = F(va + uint32_t(i * 4 + j) * 4);
    r.m[0][3] = r.m[1][3] = r.m[2][3] = 0;
    r.m[3][3] = 1;
    return r;
}
Matrix operator*(const Matrix& a, const Matrix& b) {
    Matrix r{};
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            for (int k = 0; k < 4; k++) r.m[i][j] += a.m[i][k] * b.m[k][j];
    return r;
}
// of a rotation and a place
Matrix Inverse(const Matrix& a) {
    Matrix r{};
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) r.m[i][j] = a.m[j][i];
    for (int j = 0; j < 3; j++)
        for (int k = 0; k < 3; k++) r.m[3][j] -= a.m[3][k] * r.m[k][j];
    r.m[3][3] = 1;
    return r;
}
bool Rigid(const Matrix& a) {
    for (int i = 0; i < 3; i++) {
        double n = 0;
        for (int j = 0; j < 3; j++) n += a.m[i][j] * a.m[i][j];
        if (!(std::fabs(n - 1) < 0.02)) return false;
    }
    return true;
}
void Columns(const Matrix& a, float out[12]) {
    for (int j = 0; j < 3; j++)
        for (int i = 0; i < 4; i++) out[j * 4 + i] = float(a.m[i][j]);
}

uint32_t g_frame = 0;
float g_step = 0;  // the frame's game time, seconds

// the view and the cars in the last frames, newest first. Above 60 frames a second the frames' game times are uneven (1 to
// 13 ms at 144): what moved is measured from the newest one at least 3 ms old, so no frame goes without
struct Seen {
    uint32_t view = 0, frame = 0;
    double time = 0;
    Matrix world_to_view;
    Matrix car[gpu::ViewEffects::kBodies];
} g_seen[4];
double g_time = 0;  // the steps' sum

uint32_t Follows(uint32_t camera) { return camera && kernel::R32(camera + 0x128) != 12 ? kernel::R32(camera + 0x140) : 0; }

bool IsGhost(uint32_t car) {
    const uint32_t whose = kernel::R32(car + 0x94);
    return whose && kernel::R32(whose + 0x19C8) == 3;
}
std::vector<uint32_t> g_after;  // ghosts to draw after the effects
bool g_hold = false;            // while they are put there

// the view just being drawn is the whole screen of a race, not its mirror
bool RaceView(uint32_t view) {
    return kernel::G<uint8_t>(0x49E110) && kernel::R32(0x49E118) == 1 && !kernel::G<uint8_t>(view + 0x14) && !kernel::R32(view + 0x28) &&
           !kernel::R32(view + 0x2C) && kernel::R32(view + 0x30) == 640 && kernel::R32(view + 0x34) == 480;
}

}  // namespace

// once a frame, after the game's frame step; clock its object: +4 the frame's game time
void BlurStep(uint32_t clock) {
    g_frame++;
    const bool race = kernel::G<uint8_t>(0x49E110) != 0;
    g_step = race && !kernel::G<uint8_t>(0x4863C0) ? F(clock + 4) : 0;
    g_time += g_step;
}

namespace {

// the plane under a car's wheels, in the car; false when they are not where a car has them
bool Under(uint32_t car, const Matrix& into, float low, double out[4]) {
    double p[4][3];
    out[3] = 0;
    for (uint32_t k = 0; k < 4; k++) {
        const uint32_t at = car + 0x4748 + k * 0x104;
        for (int j = 0; j < 3; j++) p[k][j] = into.m[3][j] + F(at) * into.m[0][j] + F(at + 4) * into.m[1][j] + F(at + 8) * into.m[2][j];
        if (!(std::fabs(p[k][0]) < 2 && std::fabs(p[k][2]) < 4 && p[k][1] < low + 0.1 && p[k][1] > low - 0.6)) return false;
        out[3] = std::min(out[3], p[k][1]);
    }
    // the first two are one axle, the others the other: the slope along and across between their middles
    const double along = (p[2][2] + p[3][2] - p[0][2] - p[1][2]) / 2, across = (p[0][0] + p[2][0] - p[1][0] - p[3][0]) / 2;
    if (std::fabs(along) < 1 || std::fabs(across) < 0.5) return false;
    out[1] = (p[2][1] + p[3][1] - p[0][1] - p[1][1]) / 2 / along;
    out[0] = (p[0][1] + p[2][1] - p[1][1] - p[3][1]) / 2 / across;
    out[2] = 0;
    for (int k = 0; k < 4; k++) out[2] += (p[k][1] - out[0] * p[k][0] - out[1] * p[k][2]) / 4;
    return true;
}

// the view just drawn, whole screen and not a mirror
void Draw(uint32_t view) {
    if (!RaceView(view)) return;
    const uint32_t camera = kernel::R32(view + 0x10), own = Follows(camera);
    if (!motion_blur) {
        g_seen[0].view = 0;
        return;
    }

    gpu::ViewEffects e;
    e.tan_x = 1 / F(view + 0x130);
    e.tan_y = 1 / F(view + 0x144);
    e.far_z = F(view + 0x18) * 16777216.0f / (F(view + 0x44) - 1);
    const Matrix now = Read(view + 0xF0);
    if (!Rigid(now) || !(e.far_z > 0) || !(e.tan_x > 0) || !(e.tan_y > 0)) return;

    Matrix car[gpu::ViewEffects::kBodies];
    const uint32_t cars = std::min<uint32_t>(kernel::R32(kCars + 0xC), gpu::ViewEffects::kBodies);
    for (uint32_t i = 0; i < cars; i++) car[i] = Read(kCars + kFirst + i * kStride + 0x14);

    // the movement of a shutter's time: a share of what the frame moved, more than all of it at a high frame rate. None
    // over a cut to another camera, which would streak the whole picture
    static const float kOpen[] = {0, 1 / 240.0f, 1 / 120.0f, 1 / 60.0f}, kLongest[] = {0, 0.012f, 0.025f, 0.05f};
    const uint32_t level = std::min<uint32_t>(motion_blur, 3);
    const Matrix back = Inverse(now);
    const Seen* last = nullptr;
    for (uint32_t i = 0; i < std::size(g_seen) && g_seen[i].view == view && g_seen[i].frame + 1 + i == g_frame; i++) {
        last = &g_seen[i];
        if (g_time - last->time >= 0.003) break;
    }
    const double passed = last ? g_time - last->time : 0;
    bool moved = level && g_step > 0 && passed > 0.0005;
    if (moved) {
        const Matrix before = Inverse(last->world_to_view);
        double far_ = 0, turn = 0;
        for (int j = 0; j < 3; j++) {
            far_ += (back.m[3][j] - before.m[3][j]) * (back.m[3][j] - before.m[3][j]);
            turn += back.m[2][j] * before.m[2][j];
        }
        moved = std::sqrt(far_) < 200 * passed + 0.5 && turn > 0.9;
    }
    Columns(back * (moved ? last->world_to_view : now), e.world);
    e.shutter = moved ? float(kOpen[level] / passed) : 0;
    e.limit = kLongest[level];

    uint32_t n = 0;
    for (uint32_t i = 0; i < cars; i++) {
        const uint32_t at = kCars + kFirst + i * kStride;
        if (!Rigid(car[i]) || IsGhost(at)) continue;
        gpu::ViewEffects::Body& b = e.body[n];
        const Matrix local = back * Inverse(car[i]);
        Columns(local, b.local);
        Columns(moved && Rigid(last->car[i]) ? local * last->car[i] * last->world_to_view : local * car[i] * now, b.was);
        b.sharp = at == own ? 1.0f : 0.0f;
        const float width = F(at + 0xA8), length = F(at + 0xAC), height = F(at + 0xB0);
        if (!(width > 0.5f && width < 4 && length > 1 && length < 10 && height > 0.3f && height < 4)) continue;
        // a little over it at the sides and above; down to the road between its wheels, which is not the car's
        const Matrix into = Inverse(car[i]);
        double under[4];  // y = under[0] x + under[1] z + under[2], through the four; [3] the lowest
        const float low = F(at + 0x9C) - height / 2;
        if (!Under(at, into, low, under)) under[0] = under[1] = 0, under[2] = under[3] = low;
        const float bottom = float(under[3]) - 0.1f, top = F(at + 0x9C) + height / 2 + 0.12f;
        b.centre[0] = F(at + 0x98);
        b.centre[1] = (top + bottom) / 2;
        b.centre[2] = F(at + 0xA0);
        b.half[0] = width / 2 + 0.08f;
        b.half[1] = (top - bottom) / 2;
        b.half[2] = length / 2 + 0.08f;
        b.ground[0] = -float(under[0]), b.ground[1] = 1, b.ground[2] = -float(under[1]), b.ground[3] = -float(under[2]) - 0.012f;
        n++;
    }
    e.bodies = float(n);

    if (e.shutter > 0) d3d::DrawEffects(e);

    std::copy_backward(std::begin(g_seen), std::end(g_seen) - 1, std::end(g_seen));
    g_seen[0].view = view;
    g_seen[0].frame = g_frame;
    g_seen[0].time = g_time;
    g_seen[0].world_to_view = now;
    std::copy(car, car + cars, g_seen[0].car);
}

}  // namespace

// around the view's drawing: ghosts are left out of it when it is blurred, and drawn over them. They are see-through and
// not in the depth buffer: what is behind them would be blurred through them, as if they were of glass
void ViewBegins(uint32_t view) {
    g_after.clear();
    g_hold = motion_blur && RaceView(view);
}
void ViewDrawn(X86Context& ctx, uint32_t view) {
    Draw(view);
    g_hold = false;
    const uint32_t ecx = ctx.ecx;
    for (uint32_t car : g_after) {
        ctx.ecx = car;
        kernel::CallGuest(ctx, 0x22AE0, {});
    }
    if (!g_after.empty()) {
        ctx.ecx = view;
        kernel::CallGuest(ctx, 0x186B20, {});  // which put them in the queue of see-through things: draws that, empty until now
    }
    ctx.ecx = ecx;
    g_after.clear();
}

}  // namespace pgr2

// draws a see-through car (thiscall)
X86_EXTERN_FUNC(__imp__sub_00022AE0);
X86_FUNC(sub_00022AE0) {
    if (pgr2::g_hold && pgr2::IsGhost(ctx.ecx)) {
        pgr2::g_after.push_back(ctx.ecx);
        ctx.esp += 4;  // its return
        return;
    }
    __imp__sub_00022AE0(ctx, base);
}
