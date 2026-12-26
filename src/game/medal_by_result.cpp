// Medal by result (settings medal_by_result, Options > Recomp > Game): no difficulty is chosen before a Kudos World
// Series or Arcade event. Every race starts with the goals of the highest level (platinum); the level then follows what
// is still possible, and the game's own evaluation (0xF2650) awards the medal, bonus and unlocks of the level left.
//
// A race driven to its end, the clock's too, always earns steel at least; one that was left earns nothing.
//
//   timed run            the clock runs out: the next level's limit, its extra time added
//   cone challenge       the same; at the finish the highest level whose kudos were reached
//   hot lap              as many laps as the player likes, without a time limit; the best one counts. Platinum ends the
//                        race, or Quit in the pause menu; Quit before the first lap is done leaves the race
//   overtake             a level counts if its cars were overtaken within its time
//   speed camera         the highest level whose speed was reached
//   street race          each opponent drives at another level (its record from that level's file). The grid goes by how
//                        fast the cars are, the slowest on pole, the player's among them. With five cars or
//                        more the place decides: first platinum, second gold, third silver, last steel, bronze between;
//                        with fewer the medal of the strongest opponent behind the player at the finish, last steel
//   one on one           the opponent at the highest level; a win is platinum, else the gap at the finish decides
//
// The HUD names the medal the race would earn if it ended now, and under it what the next better one takes.
//
// The race object R is 0x383178: +0 race type (table 0x30CEEC, 0x40 each: +0x10 win by, +0x14 and +0x18 what a level
// changes, +0x3C flags), +0x18 game mode (table 0x34C270, 0x4C each: +0x41 & 4 has difficulties: Kudos and Arcade
// only), +0x20 event (table 0x33BEAC, 0x68 each), +0x674 time left, +0x6E4 goal, +0x6E8 time limit, +0x6EC completion
// bonus, +0x6F0 level 1..5 = the medal. Cars are 0x2498 each from 0x39B0D0, the player's first.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <numeric>
#include <string>
#include <vector>

#include "core/log.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "xdk/hle.h"

namespace pgr2 {
extern bool medal_by_result;  // src/common/game_info.cpp
}

namespace {

using kernel::CallGuest;
using kernel::R32;
using kernel::W32;

constexpr uint32_t R = 0x383178, kTypes = 0x30CEEC, kModes = 0x34C270, kEvents = 0x33BEAC;
constexpr uint32_t kChosenMode = 0x3667C4, kChosenLevel = 0x3667D4, kLevelRow = 0x34EB20, kLevelRowOld = 0x34EB24;
constexpr uint32_t kCars = 0x39B0D0, kCarSize = 0x2498;
constexpr uint32_t kStrings = 0x28A870;
constexpr int kTop = 5;

enum WinBy { kLapTime = 1, kRaceTime = 2, kPosition = 3, kFirst = 4, kSpeed = 5, kKudos = 6, kOvertaken = 8 };
enum Adjust { kTarget = 1, kLimit = 3 };

int I(uint32_t va) { return int(R32(va)); }
uint8_t B(uint32_t va) { return kernel::G<uint8_t>(va); }
int16_t S(uint32_t va) { return kernel::G<int16_t>(va); }
float F(uint32_t va) {
    uint32_t v = R32(va);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}
void WF(uint32_t va, float f) {
    uint32_t v;
    std::memcpy(&v, &f, 4);
    W32(va, v);
}
uint32_t Car(int i) { return kCars + uint32_t(i) * kCarSize; }
int Position(int car) { return I(Car(car) + 0x26C); }    // 0 the first
int FinishTime(int car) { return I(Car(car) + 0x2290); }  // 0 still driving

bool HasLevels(int mode) { return mode >= 0 && mode < 8 && (B(kModes + uint32_t(mode) * 0x4C + 0x41) & 4); }

// which levels the opponents of a street race drive at, the weakest first
const int* Field(int opponents) {
    static const int three[] = {2, 4, 5}, five[] = {1, 2, 3, 4, 5}, seven[] = {1, 2, 2, 2, 3, 4, 5}, duel[] = {kTop};
    static int other[16];
    if (opponents == 1) return duel;
    if (opponents == 3) return three;
    if (opponents == 5) return five;
    if (opponents == 7) return seven;
    for (int i = 0; i < 16; i++) other[i] = std::clamp(kTop + 1 + i - opponents, 1, kTop);
    return other;
}

// how fast each of the disc's 102 cars is (Frontend\Cars.Ini's order): its lap with the game's own driver at skill 1, alone
// on the road, in thousandths of the average car's; the mean of three hot laps
constexpr uint16_t kPace[102] = {
    1079, 1060, 1096, 1019, 1058, 1032, 1058, 1056, 1068, 1126, 1080, 1034, 1025, 1050, 1062, 1056, 1085,
    1016, 1027, 996, 1052, 1090, 1087, 1054, 1011, 1071, 1071, 1048, 1001, 1009, 1016, 1004, 1009, 1074,
    1052, 1008, 997, 1058, 962, 1104, 1057, 1095, 1006, 1047, 1023, 996, 1048, 1012, 982, 1056, 1028,
    1005, 963, 1039, 971, 1005, 974, 1033, 999, 1031, 1018, 1016, 1050, 1024, 981, 955, 948, 950,
    961, 972, 952, 916, 1010, 996, 977, 968, 970, 1003, 1004, 1016, 1025, 947, 994, 921, 957,
    948, 927, 932, 899, 905, 923, 901, 902, 899, 924, 885, 868, 882, 870, 863, 871, 839
};
constexpr double kPaceBase = 1165, kPaceTop = 8, kPaceAcceleration = 14, kPaceHandling = 6.7;
// a car of a content pack has none: from the stars of the car choice (the car table's top speed, acceleration, handling)
double Pace(uint32_t car) {
    if (car < 102) return kPace[car];
    const uint32_t row = 0x3109F4 + car * 0x270;
    return kPaceBase - kPaceTop * S(row + 0xC4) - kPaceAcceleration * F(row + 0x98) - kPaceHandling * S(row + 0xC6);
}

// the levels the opponents of the last street race read drive at, by car (0x153F70 below picks them)
struct {
    int n = 0;
    int level[7];
} g_field;
const int* Levels(int opponents) { return g_field.n == opponents ? g_field.level : Field(opponents); }

// a street race of five cars or more: the medal of a place (1 the first), and the last place that still earns a medal
bool ByPlace(int cars) { return cars >= 5; }
int PlaceLevel(int place, int cars) { return place <= 3 ? kTop + 1 - place : place < cars ? 2 : 1; }
int LastPlace(int level, int cars) { return level >= 3 ? kTop + 1 - level : level == 2 ? cars - 1 : cars; }

// one on one: the seconds behind, for each minute of the opponent's race, that still earn bronze, silver and gold.
// Measured headless over 23 duels: how much later than the highest level's opponent the one of each level finishes, the
// median 16.1, 10.9, 8.0 and 2.7; so the medal is about the one a win against that level's opponent earned
constexpr double kGap[5] = {0, 0, 11.0, 8.0, 3.0};

struct {
    bool on = false;      // this race is ours
    int level = 0;        // the level set
    int count_at[6];      // overtake: cars overtaken when each level's time was up, -1 not yet
    bool force = false;   // the medal is earned though the game's own test would say no
    bool missed = false;  // steel though its goal was missed
    int now = 0;          // the medal if the race ended now
    int next = 0;         // the next better one still possible, 0 none
    int goal = 0;         // what the HUD shows as the goal: the next one's, else this one's
    double gap = 0;       // one on one: seconds behind, 0 ahead
    std::vector<int> passed[2];  // one on one: when the player and the opponent came to each checkpoint
    int checkpoint[2];
} g;

// a hot lap goes on over the line: the best lap yet, and what the evaluation takes from the player's car for it
constexpr uint32_t kRecord = 0x318, kRecordWords = 0x21;    // the car's best lap, its time the second word
constexpr uint32_t kKudosOf = 0x2294, kBooked = 0x3C / 4, kBookedWords = 17;  // kudos by kind, chains, their sum, lost
constexpr uint32_t kClean = 0x2480;
constexpr uint32_t kReplay = 0x3671CC;  // the header of a replay saved or loaded: a race's own, +4 length, +8 event, +0xC laps
// The opponents a race had: a mixed field at an even pace (0x153F70, 0xBDC80 below) or the game's own. A replay drives the
// race once more, with the same dice, so it needs the same ones, or it shows another race. A saved one tells by the byte
// behind the header's first, which has the room of four: kMixed, else 0 as the game leaves it
constexpr int kMixed = 'E';
int g_even = -1;   // whether this race's drivers keep an even pace; -1 before their first step
int g_saved = -1;  // that byte of the saved replay last loaded; -1 since the last race
// whether the race to be set up has a mixed field
bool Mixed() {
    if (!B(R + 0x6D4) || g_saved < 0) return pgr2::medal_by_result && HasLevels(I(kChosenMode));
    return !B(R + 0x6D6) && g_saved == kMixed;  // +0x6D6: the disc's own, a demo
}
constexpr int kMostLaps = 50;  // the car's list of laps has room for 58; an endless race writes none
struct {
    bool on = false;
    bool over = false;  // evaluated, or left
    int event = -1;
    int best = 0;  // ms, 0 none yet
    int laps = 0;  // done, those before a restart from the pause menu too
    int run = 0;     // done since the start
    int kept = -1;   // of those, in the replay when it was full
    int loaded = 0;  // the laps of a replay from a file, 0 the race just driven
    uint32_t record[kRecordWords], kudos[kBookedWords];
    uint8_t clean = 0;
} g_hot;

uint32_t Event() { return kEvents + R32(R + 0x20) * 0x68; }
uint32_t Type() { return kTypes + R32(R) * 0x40; }
int WinsBy() { return I(Type() + 0x10); }

int Goal(int level) {
    uint32_t e = Event(), t = Type();
    if (I(t + 0x18) == kTarget) return I(e + 0x20 + uint32_t(level) * 4);
    if (I(t + 0x14) == kTarget) return I(e + 0x38 + uint32_t(level) * 4);
    return I(e + 0x3C);
}
bool LimitByLevel() { return I(Type() + 0x14) == kLimit || I(Type() + 0x18) == kLimit; }
int Limit(int level) {
    uint32_t e = Event();
    return I(e + (I(Type() + 0x18) == kLimit ? 0x20 : 0x38) + uint32_t(level) * 4);
}

// the clocks count a whole second and a fraction up to the next (0x4C180)
int Now() { return I(R + 0x1E4) + int(F(R + 0x1E8) * 1000.0f); }
double Left() { return I(R + 0x674) + F(R + 0x678) * 1000.0; }
void SetLeft(double ms) {
    int whole = int(ms) - int(ms) % 1000;
    W32(R + 0x674, uint32_t(whole));
    WF(R + 0x678, float((ms - whole) / 1000.0));
}
double Step() {
    if (!B(R + 0x67C)) return 1000.0 / 60.0;
    uint32_t n = std::max<uint32_t>(B(0x4860F1), 1), rate = R32(0x48614B) / n;
    return rate ? 1000.0 / rate : 1000.0 / 60.0;
}

const char* Name(int level) {
    static const char* names[] = {"none", "steel", "bronze", "silver", "gold", "platinum"};
    return names[std::clamp(level, 0, 5)];
}

// goal, limit, bonus and medal of a level, as the race's setup (0xF14E0) works them out
void SetLevel(int level) {
    uint32_t e = Event();
    if (g.level != level) LOGR("pgr2 medal: %s is the best left at %d ms", Name(level), Now());
    g.level = level;
    int low = S(e + 0x54), high = S(e + 0x56);
    W32(R + 0x6F0, uint32_t(level));
    W32(R + 0x6EC, uint32_t(int(float(high - low) * F(R + 0x17F40 + uint32_t(level) * 4) + float(low))));
    int by = WinsBy();
    if (by != kPosition && by != kFirst) W32(R + 0x6E4, uint32_t(Goal(level)));
    if (LimitByLevel()) W32(R + 0x6E8, uint32_t(Limit(level)));
}

// lap time to medal, steel at least
int LapLevel(int lap) {
    int level = kTop;
    while (level > 1 && lap > Goal(level)) level--;
    return level;
}
// a lap from line to line, not a route from one place to another
bool HotLap() { return WinsBy() == kLapTime && !(B(Type() + 0x3E) & 2); }

// a race before its start: the highest level
void Begin() {
    g.on = pgr2::medal_by_result && HasLevels(I(R + 0x18)) && I(R + 0x20) >= 0 && I(R) >= 0 && !B(R + 0x6D6) && !B(R + 0x6D4);
    g.force = g.missed = false;
    std::fill(std::begin(g.count_at), std::end(g.count_at), -1);
    g.now = g.next = 0;
    g.gap = 0;
    for (int i = 0; i < 2; i++) g.passed[i].clear(), g.checkpoint[i] = -1;
    if (!g.on) return;
    g.level = kTop;
    bool other = I(R + 0x6F0) != kTop;  // set up for another level: its time limit too
    SetLevel(kTop);
    if (other && LimitByLevel()) SetLeft(Limit(kTop));
    g_hot.on = HotLap();
    if (!g_hot.on) return;
    g_hot.event = I(R + 0x20);
    W32(R + 0x6B8, 0);  // endless, as the game's own Time Attack
    SetLeft(0);         // no limit
    if (g_hot.best)
        for (uint32_t i = 0; i < kRecordWords; i++) W32(Car(0) + kRecord + i * 4, g_hot.record[i]);
}

// overtake: the cars of a level were passed, within its time
bool Overtaken(int level) { return (g.count_at[level] < 0 ? I(Car(0) + 0x270) : g.count_at[level]) >= Goal(level); }

bool Racing() { return !B(R + 0x6D1) && !FinishTime(0) && !I(Car(0) + 0x24C); }

// before the clock's step: a level whose time runs out in it gives way to the next
void BeforeClock() {
    if (!Racing()) return;
    int by = WinsBy();
    if (LimitByLevel()) {
        double left = Left(), used = Limit(g.level) - left, step = Step();
        int count = I(Car(0) + 0x270);
        if (by == kOvertaken)
            for (int l = 1; l <= kTop; l++)
                if (g.count_at[l] < 0 && used + step + 1 >= Limit(l)) g.count_at[l] = count;
        if (left - step >= 2.0 || left <= 0) return;
        if (by == kOvertaken) {
            if (count >= Goal(g.level)) return;
            for (int l = g.level - 1; l >= 1; l--) {
                if (Limit(l) - used > step + 2) {
                    SetLevel(l);
                    SetLeft(Limit(l) - used);
                    return;
                }
                if (g.count_at[l] >= Goal(l)) {
                    SetLevel(l);
                    g.force = true;
                    return;
                }
            }
            SetLevel(1);
            return;
        }
        while (g.level > 1) {
            int l = g.level - 1;
            SetLevel(l);
            if (Limit(l) - used > step + 2) {
                SetLeft(Limit(l) - used);
                return;
            }
        }
    } else if (by == kLapTime && !g_hot.on && I(Car(0) + 0x268) >= 0 && !I(Car(0) + 0x264)) {
        int lap = I(Car(0) + 0x290) + I(Car(0) + 0x314) * 1000;
        while (g.level > 1 && lap > Goal(g.level)) SetLevel(g.level - 1);
    }
}

// after the finish line's: races against others, by who is behind or can still be passed
void AfterFinish() {
    int by = WinsBy(), first = I(R + 0x69C), cars = I(R + 0x6A0), mine = FinishTime(0), place = Position(0);
    if (cars <= first) return;
    if (by == kPosition && ByPlace(cars)) {
        int place = 1;
        for (int i = first; i < cars; i++) place += FinishTime(i) && !mine;
        if (mine) place = Position(0) + 1;
        SetLevel(PlaceLevel(place, cars));
        W32(R + 0x6E4, uint32_t(LastPlace(g.level, cars)));
    } else if (by == kPosition) {
        const int* field = Levels(cars - first);
        int best = 0, last = -1;
        for (int i = first; i < cars; i++) {
            int his = FinishTime(i), level = field[i - first];
            if (his && (!mine || his < mine)) continue;  // out of reach
            if (level > best) best = level, last = -1;
            if (level == best) last = std::max(last, Position(i));
        }
        SetLevel(std::max(best, 1));
        // the place that beats him: his, or the one before it; steel is the last one's
        W32(R + 0x6E4, uint32_t(!best ? cars : last < place ? last + 1 : last));
    } else if (by == kFirst) {
        int his = FinishTime(first), level = kTop;
        if (his && (!mine || mine > his)) {
            double gap = ((mine ? mine : Now()) - his) / 1000.0, minutes = his / 60000.0;
            level = 4;
            while (level > 1 && gap > kGap[level] * minutes) level--;
            // once all ahead are in, the line ends a lapped car's race too: a whole lap behind
            if (mine && I(Car(0) + 0x264) < I(R + 0x6B8)) level = 1;
        }
        g.force = level < kTop;
        SetLevel(level);
    }
}

// kudos the evaluation adds before it compares: a clean race's
int CleanSoFar() { return B(R + 0x6C8) && (R32(R + 0x6CC) & 1u << 10) && B(Car(0) + 0x2480) ? 250 : 0; }
int CleanBonus() { return FinishTime(0) && !B(R + 0x8F4) ? CleanSoFar() : 0; }

int KudosTotal() {
    uint32_t k = Car(0) + 0x2294;
    int sum = I(k + 0x78);
    for (int i = I(k + 0x88); i < I(k + 0x84); i++) sum += I(k + 0xA0 + uint32_t(i) * 4);
    return sum;
}

// the open chain, not booked yet, as the HUD shows it under the sum (0xE50ED): its kudos, those of a slide and the like still
// going on among them (0xD9D30), and what the chain adds. Over the finish line it is booked before the evaluation
int KudosOpen() {
    uint32_t k = Car(0) + 0x2294;
    int open = 0, chain = I(k + 0x144);
    for (uint32_t part : {0x80, 0xC8, 0xE8, 0x108, 0x128}) open += int(F(k + part) + 0.5f);
    return chain < 2 ? open : int(float(open) * (float(chain - 1) * F(0x39B04C) + 1.0f));
}

// one on one: the seconds behind, from when both came to the player's last checkpoint; at least the time since the
// opponent came to the next one, or finished
double GapBehind(int opponent) {
    for (int i = 0; i < 2; i++) {
        uint32_t car = Car(i ? opponent : 0);
        int at = I(car + 0x264) * 1000 + I(car + 0x268);
        if (at != g.checkpoint[i]) g.checkpoint[i] = at, g.passed[i].push_back(Now());
    }
    const auto &mine = g.passed[0], &his = g.passed[1];
    size_t n = mine.size();
    int gap = 0;
    if (n && his.size() >= n) gap = mine[n - 1] - his[n - 1];
    if (his.size() > n) gap = std::max(gap, Now() - his[n]);
    if (int finish = FinishTime(opponent)) gap = std::max(gap, Now() - finish);
    return std::max(gap, 0) / 1000.0;
}

// one on one: how long the opponent's whole race takes, from the checkpoints passed (R + 0x6B8 laps of R + 0x6BC); 0 at
// first. The first ones can lie close together: a minute at least until a quarter of the race is done
double RaceMinutes(int opponent) {
    if (int finish = FinishTime(opponent)) return finish / 60000.0;
    const auto& his = g.passed[1];  // the first is the start line
    if (his.size() < 2) return 0;
    double done = double(his.size() - 1) / std::max(I(R + 0x6B8) * I(R + 0x6BC), 1), minutes = his.back() / done / 60000.0;
    return done < 0.25 ? std::max(minutes, 1.0) : minutes;
}

// still to be judged: on the road, or over the line and not evaluated yet
bool Live() { return g.on && !B(R + 0x950); }

// g.now, g.next and g.goal: what the evaluation would award if the player came to the finish line now, one on one with
// the gap of now
void Standing() {
    int by = WinsBy(), first = I(R + 0x69C), cars = I(R + 0x6A0), place = Position(0) + 1;
    int best = g.level;  // still possible
    bool finished = FinishTime(0) != 0;
    if (finished && Live() && by != kPosition && by != kFirst) return;  // stays until the evaluation
    g.now = best;
    g.next = 0;
    g.goal = I(R + 0x6E4);
    if (finished || !Live()) return;
    if (by == kPosition && cars > first && ByPlace(cars)) {
        g.now = std::min(PlaceLevel(place, cars), best);
        if (g.now < best) g.next = g.now + 1;
        g.goal = LastPlace(g.next ? g.next : g.now, cars);
    } else if (by == kPosition && cars > first) {
        const int* field = Levels(cars - first);
        g.now = 1;
        for (int i = first; i < cars; i++)
            if (!FinishTime(i) && Position(i) >= place) g.now = std::max(g.now, field[i - first]);
        for (int i = first; i < cars; i++) {  // the next car ahead that is worth more, at any level
            int level = field[i - first];
            if (FinishTime(i) || Position(i) >= place || level <= g.now || (g.next && Position(i) + 1 <= g.goal)) continue;
            g.next = level;
            g.goal = Position(i) + 1;
        }
        if (!g.next) g.goal = place;
    } else if (by == kFirst && cars > first) {
        double behind = GapBehind(first);
        g.gap = Position(0) < Position(first) ? 0 : behind;
        g.now = kTop;
        if (Position(0) > Position(first)) {
            double minutes = RaceMinutes(first);
            g.now = 4;
            while (g.now > 1 && minutes > 0 && g.gap > kGap[g.now] * minutes) g.now--;
        }
        g.now = std::min(g.now, best);
    } else if (g_hot.on) {
        // the medal of the best lap is safe; before the first is done, what the lap can still become
        if (g_hot.best) {
            g.now = LapLevel(g_hot.best);
            if (g.now < kTop) g.next = g.now + 1;
        } else if (I(Car(0) + 0x268) >= 0) {
            g.now = LapLevel(I(Car(0) + 0x290) + I(Car(0) + 0x314) * 1000);
        }
        g.goal = Goal(g.next ? g.next : g.now);
    } else if (by == kSpeed) {
        int speed = I(R + 0x181CC);  // the camera's; before it the car's own, m/s to mph
        if (!speed) speed = int(std::abs(F(0x298D50) * F(0x276084)));
        g.now = best;
        while (g.now > 1 && speed < Goal(g.now)) g.now--;
        if (g.now < best) g.next = g.now + 1;
        g.goal = Goal(g.next ? g.next : g.now);
    } else if (by == kKudos) {
        // the open chain's, a clean race's and one for each second left among them, as at the finish
        double used = Limit(g.level) - Left();
        int kudos = KudosTotal() + KudosOpen() + CleanSoFar();
        g.now = best;
        while (g.now > 1 && kudos + int((Limit(g.now) - used) / 1000.0 + 0.5) < Goal(g.now)) g.now--;
        if (g.now < best) g.next = g.now + 1;
        g.goal = g.next ? Goal(g.next) : g.now > 1 ? Goal(g.now) : std::min(Goal(1), kudos);
    } else if (by == kOvertaken) {
        int count = I(Car(0) + 0x270);
        g.now = 1;
        for (int l = 2; l <= best; l++)
            if (Overtaken(l)) g.now = l;
        for (int l = best; l > g.now; l--)
            if (g.count_at[l] < 0) g.next = l;
        g.goal = g.next ? Goal(g.next) : g.now > 1 ? Goal(g.now) : std::clamp(count, 0, Goal(1));
    }
}

// before the evaluation: goals only it can tell, and steel for whatever fell short of all of them: its goal is then
// what was reached, and the best (+0x900) that too, which the game keeps for a goal reached only
void BeforeResult() {
    int by = WinsBy();
    if (by == kSpeed) {
        while (g.level > 1 && I(R + 0x181CC) < Goal(g.level)) SetLevel(g.level - 1);
    } else if (g_hot.on) {
        SetLevel(LapLevel(I(Car(0) + 0x31C)));
    } else if (by == kLapTime) {
        int best = I(Car(0) + 0x31C);
        while (g.level > 1 && (best <= 0 || best > Goal(g.level))) SetLevel(g.level - 1);
    } else if (by == kOvertaken) {
        while (g.level > 1 && !Overtaken(g.level)) SetLevel(g.level - 1);
    } else if (by == kPosition || by == kFirst) {
        if (!FinishTime(0)) SetLevel(1);
        W32(R + 0x900, uint32_t(Position(0)));
        g.force = true;  // for a lapped car the game's own test says no
    } else if (by == kKudos && FinishTime(0) && !B(R + 0x8F4)) {
        // a lower level's longer limit leaves more time, which earns kudos: its entry (kind 11) grows by that
        uint32_t k = Car(0) + 0x2294, entry = 0;
        for (int i = 0; i < std::min(I(k + 0x84), 5); i++)
            if (I(k + 0x8C + uint32_t(i) * 4) == 11) entry = k + 0xA0 + uint32_t(i) * 4;
        int total = KudosTotal() + CleanBonus(), from = Limit(g.level);
        while (g.level > 1 && total < Goal(g.level)) {
            SetLevel(g.level - 1);
            int more = entry ? int(float(Limit(g.level) - from) * F(0x39B0B4) + 0.5f) : 0;
            from = Limit(g.level);
            if (more > 0) W32(entry, uint32_t(I(entry) + more));
            total += std::max(more, 0);
        }
        LOGR("pgr2 medal: %d kudos in all, %d for a clean race and %d for the time left among them", total, CleanBonus(), entry ? I(entry) : 0);
    }
    if (g.level > 1 || by == kPosition || by == kFirst) return;
    uint32_t car = Car(0);
    int goal = I(R + 0x6E4), reached = goal;
    if (by == kLapTime) reached = std::max(goal, I(car + 0x31C));
    if (by == kSpeed) reached = std::min(goal, I(R + 0x181CC));
    if (by == kKudos) reached = std::min(goal, KudosTotal() + CleanBonus());
    if (by == kOvertaken) reached = std::clamp(I(car + 0x270), 0, goal);
    g.missed = by == kRaceTime ? Left() <= 0 || !FinishTime(0) : reached != goal;
    if (reached != goal) W32(R + 0x6E4, uint32_t(reached));
    if (g.missed) W32(R + 0x900, uint32_t(by == kRaceTime ? 0 : reached));
    g.force = true;
}

// texts of the HUD and the result page that name the goal or the level: a medal's own while a race of ours runs, by the
// string table's ids; the HUD's the medal if the race ended now, the result's the level
uint32_t Guest(const char16_t* text) {
    size_t n = std::char_traits<char16_t>::length(text) + 1;
    uint32_t va = mem::AllocSystem(uint32_t(n * 2));
    std::memcpy(kernel::HostPtr(va), text, n * 2);
    return va;
}

struct Label {
    uint32_t id;
    bool hud;
    const char16_t* by_level[6];  // 0: no medal
};
constexpr Label kLabels[] = {
    {1102, true, {u"<12>NO MEDAL", u"<12>STEEL", u"<12>BRONZE", u"<12>SILVER", u"<12>GOLD", u"<12>PLATINUM"}},  // TARGET
    {1060, true, {u"<12>TIME", u"<12>STEEL", u"<12>BRONZE", u"<12>SILVER", u"<12>GOLD", u"<12>PLATINUM"}},      // TIME, of a timed run
    {1066, false, {u"<16>No Medal", u"<16>Steel", u"<16>Bronze", u"<16>Silver", u"<16>Gold", u"<16>Platinum"}},  // Target
    {1070, false, {u"<16>Cars Required", u"<16>Cars for Steel", u"<16>Cars for Bronze", u"<16>Cars for Silver", u"<16>Cars for Gold",
            u"<16>Cars for Platinum"}},
};
// Difficulty Attempted: Novice and so on, under Race Failed; Novice Completion Bonus: +%s and so on
constexpr uint32_t kAttempted = 1802, kBonus = 1774;
constexpr const char16_t* kBonuses[] = {u"<16>Steel Completion Bonus: +%s", u"<16>Bronze Completion Bonus: +%s",
                                        u"<16>Silver Completion Bonus: +%s", u"<16>Gold Completion Bonus: +%s",
                                        u"<16>Platinum Completion Bonus: +%s"};

// where steel's goal was missed: Failed, and You passed by %s, whose two places have an id each
constexpr uint32_t kFailed = 1067, kPassedBy[] = {1074, 1079};

void Texts(bool ours) {
    constexpr size_t kMissed = std::size(kLabels) + 10, kCount = kMissed + 3;
    static uint32_t ids[kCount], game[kCount], made[std::size(kLabels)][6], none, bonus[5], failed, time, below;
    static int shown = -1, shown_hud = -1;  // the level shown, -1 the game's own texts
    static bool shown_missed = false;
    int want = !ours ? -1 : g.level, hud = ours ? g.now : -1;
    bool timed = ours && WinsBy() == kRaceTime;
    bool missed = ours && g.missed;
    if (want == shown && hud == shown_hud && missed == shown_missed) return;
    if (!none) {
        for (size_t i = 0; i < std::size(kLabels); i++) {
            ids[i] = kLabels[i].id;
            for (int l = 0; l < 6; l++) made[i][l] = Guest(kLabels[i].by_level[l]);
        }
        for (uint32_t l = 0; l < 5; l++) {
            ids[std::size(kLabels) + l] = kAttempted + l, ids[std::size(kLabels) + 5 + l] = kBonus + l;
            bonus[l] = Guest(kBonuses[l]);
        }
        ids[kMissed] = kFailed, ids[kMissed + 1] = kPassedBy[0], ids[kMissed + 2] = kPassedBy[1];
        none = Guest(u"<16>No Medal Awarded");
        failed = Guest(u"<16>Time Up");
        time = Guest(u"<16>You ran out of time!");
        below = Guest(u"<16>Below the steel target");
    }
    if (shown < 0)
        for (size_t i = 0; i < kCount; i++) game[i] = R32(kStrings + ids[i] * 4);
    for (size_t i = 0; i < kCount; i++) {
        size_t rest = i - std::size(kLabels);
        uint32_t text = want < 0 || (ids[i] == 1060 && !timed) ? game[i]
                        : i < std::size(kLabels)              ? made[i][kLabels[i].hud ? hud : want]
                        : i >= kMissed                        ? (!missed ? game[i] : i == kMissed ? failed : timed ? time : below)
                        : rest < 5                            ? none
                                                              : bonus[rest - 5];
        W32(kStrings + ids[i] * 4, text);
    }
    shown = want;
    shown_hud = hud;
    shown_missed = missed;
}

// the hot lap's: a lap count without an end, and what Quit does once a lap is done
void HotTexts(bool ours) {
    constexpr uint32_t kIds[] = {49, 2300, 40, 1788};  // LAP %d of %d, LAP - of %d, Quit Race?, Quit race
    static uint32_t game[4], lap, start, help, quit[kTop + 1];
    static int shown = -1;  // the medal in the question, 0 none yet, -1 the game's own texts
    const int want = !ours ? -1 : g_hot.best ? LapLevel(g_hot.best) : 0;
    if (want == shown) return;
    if (!lap) {
        // the game's own, in its language, up to the lap
        auto cut = [](uint32_t id, char16_t last) {
            std::u16string text;
            for (uint32_t i = 0, from = R32(kStrings + id * 4); from && i < 80 && kernel::G<uint16_t>(from + i * 2); i++) {
                text += char16_t(kernel::G<uint16_t>(from + i * 2));
                if (text.back() == last) break;
            }
            return Guest(text.c_str());
        };
        lap = cut(49, u'd');
        start = cut(2300, u'-');
        help = Guest(u"<12>Finish the race with your best lap");
        constexpr const char16_t* kQuit[] = {u"", u"<16>Finish with Steel?", u"<16>Finish with Bronze?", u"<16>Finish with Silver?",
                                             u"<16>Finish with Gold?", u"<16>Finish with Platinum?"};
        for (int l = 1; l <= kTop; l++) quit[l] = Guest(kQuit[l]);
    }
    if (shown < 0)
        for (int i = 0; i < 4; i++) game[i] = R32(kStrings + kIds[i] * 4);
    const uint32_t texts[] = {lap, start, want > 0 ? quit[want] : game[2], want > 0 ? help : game[3]};
    for (int i = 0; i < 4; i++) W32(kStrings + kIds[i] * 4, want < 0 ? game[i] : texts[i]);
    shown = want;
}

// Quit ends the race with its result, as in the game's Time Attack: the race type's flag QuitToFinish, for this race only
uint32_t g_quit_flag = 0;
void QuitToFinish(bool on) {
    if (!on && !g_quit_flag) return;
    if (on) g_quit_flag = Type() + 0x3F;
    uint8_t& flags = kernel::G<uint8_t>(g_quit_flag);
    flags = uint8_t(on ? flags | 1 : flags & ~1);
    if (!on) g_quit_flag = 0;
}

}  // namespace

// the race's clock, ecx R: its first step after the start sets the race going (+0x6D0)
X86_EXTERN_FUNC(__imp__sub_000EFE00);
X86_FUNC(sub_000EFE00) {
    if (!B(R + 0x6D0)) Begin();
    if (g.on && B(R + 0x6D0)) BeforeClock();
    if (g.on) Standing();
    Texts(g.on);
    HotTexts(g.on && g_hot.on && Live());
    __imp__sub_000EFE00(ctx, base);
}

// the cars' checkpoints and the finish line, ecx R
X86_EXTERN_FUNC(__imp__sub_000F5110);
X86_FUNC(sub_000F5110) {
    __imp__sub_000F5110(ctx, base);
    if (g.on && B(R + 0x6D0) && !B(R + 0x950)) AfterFinish();
}

// the HUD's goal: its number from R + 0x6E4 made a text by one of the two below, which name the medal it is for
X86_EXTERN_FUNC(__imp__sub_000E4DC0);
X86_FUNC(sub_000E4DC0) {
    if (!Live()) return __imp__sub_000E4DC0(ctx, base);
    uint32_t goal = R32(R + 0x6E4);
    W32(R + 0x6E4, uint32_t(g.goal));
    __imp__sub_000E4DC0(ctx, base);
    W32(R + 0x6E4, goal);
}

namespace {
// the text at a guest address with the next medal's name before it, after its font (<14>); the seconds behind instead of
// it one on one
uint32_t GoalText(uint32_t from) {
    static const char* names[] = {"", "Steel: ", "Bronze: ", "Silver: ", "Gold: ", "Platinum: "};
    static uint32_t made = 0;
    if (!made) made = mem::AllocSystem(256);
    std::u16string font, text;
    for (uint32_t i = 0; i < 80 && kernel::G<uint16_t>(from + i * 2); i++) {
        text += char16_t(kernel::G<uint16_t>(from + i * 2));
        if (font.empty() && text[0] == u'<' && text.back() == u'>') font.swap(text);
    }
    char line[32] = "";
    if (WinsBy() == kFirst) {
        if (!g.gap) return from;
        std::snprintf(line, sizeof line, "+%.1f s", g.gap);
        text.clear();
    } else if (g.next) {
        std::snprintf(line, sizeof line, "%s", names[g.next]);
    }
    std::string name = line;
    text = font + std::u16string(name.begin(), name.end()) + text;
    std::memcpy(kernel::HostPtr(made), text.c_str(), (text.size() + 1) * 2);
    return made;
}
}  // namespace

// the HUD's lap count, which takes an endless race for a finished one
X86_EXTERN_FUNC(__imp__sub_000DB440);
X86_FUNC(sub_000DB440) {
    const bool endless = g.on && g_hot.on && !I(R + 0x6B8);
    if (endless) W32(R + 0x6B8, uint32_t(std::max(I(Car(0) + 0x264), 0) + 2));
    __imp__sub_000DB440(ctx, base);
    if (endless) W32(R + 0x6B8, 0);
}

// a place as text, 1st and so on (cdecl); the HUD's goal calls it from 0xE4EFC
X86_EXTERN_FUNC(__imp__sub_000EB690);
X86_FUNC(sub_000EB690) {
    bool goal = R32(ctx.esp) == 0xE4F01 && Live();
    __imp__sub_000EB690(ctx, base);
    if (goal) ctx.eax = GoalText(ctx.eax);
}

// a time as text (cdecl); the HUD's goal calls it for a hot lap's
X86_EXTERN_FUNC(__imp__sub_000EB7F0);
X86_FUNC(sub_000EB7F0) {
    bool goal = R32(ctx.esp) == 0xE4E4F && Live() && g_hot.on;
    __imp__sub_000EB7F0(ctx, base);
    if (goal) ctx.eax = GoalText(ctx.eax);
}

// a text from a format (cdecl); the HUD's goal calls it for a speed, kudos and cars
X86_EXTERN_FUNC(__imp__sub_0015AE60);
X86_FUNC(sub_0015AE60) {
    uint32_t back = R32(ctx.esp);
    bool goal = (back == 0xE4E90 || back == 0xE4EAD || back == 0xE4EED) && Live();
    __imp__sub_0015AE60(ctx, base);
    if (goal) ctx.eax = GoalText(ctx.eax);
}

namespace {
void CallThis(X86Context& ctx, uint32_t fn, uint32_t self, std::initializer_list<uint32_t> args) {
    const uint32_t ecx = ctx.ecx;
    ctx.ecx = self;
    CallGuest(ctx, fn, args);
    ctx.ecx = ecx;
}
}  // namespace

// the evaluation, ecx R, one argument: the race was left
X86_EXTERN_FUNC(__imp__sub_000F2650);
X86_FUNC(sub_000F2650) {
    bool left = (R32(ctx.esp + 4) & 0xFF) != 0;
    g_hot.over = true;
    if (!g.on || left) return __imp__sub_000F2650(ctx, base);
    // a chain still open over the line runs out just about now: it counts, as the HUD had it
    if (WinsBy() == kKudos && FinishTime(0) && F(Car(0) + kKudosOf + 0x80) > 0) CallThis(ctx, 0xECC10, Car(0) + kKudosOf, {});
    BeforeResult();
    uint8_t forced = B(R + 0x6D3);
    if (g.force) {
        kernel::G<uint8_t>(R + 0x6D3) = 1;
        if (WinsBy() == kFirst) W32(R + 0x900, uint32_t(Position(0)));
    }
    int before = I(0x35DD88 + R32(R + 0x20) * 0x1C);
    __imp__sub_000F2650(ctx, base);
    kernel::G<uint8_t>(R + 0x6D3) = forced;
    QuitToFinish(false);
    HotTexts(false);
    g.now = B(R + 0x8E0) ? g.level : 0;
    g.next = 0;
    Texts(true);
    LOGR("pgr2 medal: event %d type %d: %s (goal %d, limit %d, bonus %d), record %s, was %s", I(R + 0x20), I(R),
         B(R + 0x8E0) ? Name(g.level) : "no medal", I(R + 0x6E4), I(R + 0x6E8), I(R + 0x6EC),
         Name(I(0x35DD88 + R32(R + 0x20) * 0x1C)), Name(before));
}

// the hot lap's line. The game takes an endless race's laps itself: the best one, its ghost, and that ghost's next start.
// The race's own ghost (kept for the next visit) and the kudos it would gather over all laps: here they are the best lap's
namespace {
constexpr uint32_t kGhosts = 0x297000;  // eight recordings from +0x30, 0x34 each: flags, car, ..., +4 kind (2 a race's)
enum GhostFlag { kUsed = 1, kStarted = 8, kPlaying = 0x10, kPlayed = 0x20 };
template <class Do>
void RaceGhosts(Do act) {
    for (uint32_t i = 0; i < 8; i++) {
        const uint32_t ghost = kGhosts + 0x30 + i * 0x34;
        if ((B(ghost) & kUsed) && B(ghost + 4) == 2) act(i, kernel::G<uint8_t>(ghost), int(kernel::G<int8_t>(ghost + 1)));
    }
}
}  // namespace

// a car at a checkpoint or the line (thiscall, ecx the car: the race's time, the checkpoint)
X86_EXTERN_FUNC(__imp__sub_000F31A0);
X86_FUNC(sub_000F31A0) {
    const uint32_t car = ctx.ecx, kudos = car + kKudosOf;
    const int at = I(car + 0x268);  // -1 before the line's first time
    if (!g.on || !g_hot.on || car != Car(0) || !Racing() || (at >= 0 && at != I(R + 0x6BC) - 1)) return __imp__sub_000F31A0(ctx, base);
    if (at < 0) {
        __imp__sub_000F31A0(ctx, base);
        W32(car + 0x264, uint32_t(g_hot.laps));  // after a restart: with a lap to beat
    } else {
        const int lap = I(ctx.esp + 4) - I(car + 0x294) + I(car + 0x314) * 1000;
        const bool best = !g_hot.best || lap < g_hot.best, last = lap <= Goal(kTop);
        if (last) {
            W32(car + 0x264, uint32_t(std::min(I(car + 0x264), kMostLaps)));
            W32(R + 0x6B8, R32(car + 0x264) + 1);
        }
        RaceGhosts([&](uint32_t i, uint8_t& flags, int of) {
            if (of && of >= I(R + 0x6A0)) flags &= uint8_t(~(kPlaying | kPlayed));  // the record's: again with each lap
            if (!of && best && !last && (flags & kStarted)) CallThis(ctx, 0x14A80, kGhosts, {i, 1, 1});
        });
        __imp__sub_000F31A0(ctx, base);
        g_hot.laps++, g_hot.run++;
        if (!last) {
            RaceGhosts([&](uint32_t, uint8_t& flags, int of) {
                if (!of) flags &= uint8_t(~kStarted);
            });
            if (I(kudos + 0x80) > 0) CallThis(ctx, 0xECC10, kudos, {});  // the open chain counts for this lap
        }
        if (best) {
            g_hot.best = lap;
            for (uint32_t i = 0; i < kRecordWords; i++) g_hot.record[i] = R32(car + kRecord + i * 4);
            for (uint32_t i = 0; i < kBookedWords; i++) g_hot.kudos[i] = R32(kudos + (kBooked + i) * 4);
            g_hot.clean = B(car + kClean);
        }
        LOGR("pgr2 medal: lap %d: %d ms, %s%s, %d kudos, clean %d; best %d ms", g_hot.laps, lap, Name(LapLevel(lap)), last ? ", the last" : "",
             I(kudos + 0x78), B(car + kClean), g_hot.best);
        if (last) {
            g.now = kTop, g.next = 0, g.goal = Goal(kTop);
        } else {
            CallThis(ctx, 0xEC900, kudos, {car});  // as at the start
            kernel::G<uint8_t>(car + kClean) = 1;
        }
    }
}

// a frame of the player's controls, recorded for his ghosts and the replay (thiscall, ecx kGhosts: the car, the controls).
// The replay has room for some minutes (32 KB); the game mostly forgets its length once it is full, and shows its own driver
// all the way. A hot lap's replay ends with the last whole lap recorded
X86_EXTERN_FUNC(__imp__sub_00014CF0);
X86_FUNC(sub_00014CF0) {
    constexpr uint32_t kLength = kGhosts + 0x1D0, kStart = kGhosts + 0x1D4, kEnd = kGhosts + 0x1D8, kRecording = kGhosts + 0x1DE;
    const bool recording = B(kRecording);
    __imp__sub_00014CF0(ctx, base);
    if (!recording || B(kRecording) || !g.on || !g_hot.on) return;
    if (!I(kLength)) W32(kLength, R32(kEnd) - R32(kStart));
    g_hot.kept = g_hot.run;
    LOGR("pgr2 medal: the replay is full, %d bytes, %d laps", I(kLength), g_hot.kept);
}

// Quit in the pause menu, confirmed
X86_EXTERN_FUNC(__imp__sub_0008E3B0);
X86_FUNC(sub_0008E3B0) {
    const uint32_t car = Car(0), kudos = car + kKudosOf;
    if (g.on && g_hot.on && g_hot.best && B(R + 0x6D0) && Live() && Racing()) {
        LOGR("pgr2 medal: finished after %d laps with the best, %d ms", g_hot.laps, g_hot.best);
        QuitToFinish(true);
        kernel::G<uint8_t>(R + 0x8EA) = 1;  // in the finish
        W32(car + 0x264, uint32_t(std::max(g_hot.laps, 1)));
        for (uint32_t i = 0; i < kRecordWords; i++) W32(car + kRecord + i * 4, g_hot.record[i]);
        CallThis(ctx, 0xEC900, kudos, {car});
        for (uint32_t i = 0; i < kBookedWords; i++) W32(kudos + (kBooked + i) * 4, g_hot.kudos[i]);
        kernel::G<uint8_t>(car + kClean) = g_hot.clean;
    }
    __imp__sub_0008E3B0(ctx, base);
}

// a race's setup (0xF14E0, hooked in hooks.cpp), and again at a restart: with the highest level's goals
namespace pgr2 {
void MedalRaceSetup() {
    if (medal_by_result && HasLevels(I(R + 0x18))) W32(kChosenLevel, kTop);
    g.on = false;
    Texts(false);
    HotTexts(false);
    QuitToFinish(false);
    if (B(R + 0x6D4)) return;  // a replay, of the race just driven
    g_even = g_saved = -1;
    // a restart from the pause menu keeps the best lap, as the game keeps its ghost
    const bool again = B(0x28F508) && medal_by_result && g_hot.on && !g_hot.over && g_hot.event == I(R + 0x20);
    if (!again) g_hot = {};
    g_hot.on = false;
    g_hot.run = 0;
    g_hot.kept = -1;
}
}  // namespace pgr2

namespace {
// the opponents of a street race, the slowest car first: which level each drives at and which of the files' entries it is
// (the entry's car can differ from level to level). The weaker driver gets the slower car, as in the files, whose first
// entry is mostly the fastest; no car twice where that can be had
struct Lineup {
    int level[7], slot[7];
};
template <class Model>
Lineup PickLineup(int n, Model model) {
    const int* field = Field(n);
    int slots[7], best[7];
    std::iota(slots, slots + n, 0);
    double least = 1e9;
    do {
        double cost = 0;
        for (int i = 0; i < n; i++) {
            const uint32_t car = model(field[i], slots[i]);
            for (int j = i + 1; j < n; j++) {
                const uint32_t other = model(field[j], slots[j]);
                cost += std::max(0.0, Pace(other) - Pace(car)) + (car == other ? 60 : 0);
            }
            cost += 0.01 * std::abs(slots[i] - (n - 1 - i));  // else the files' own order
        }
        if (cost < least) least = cost, std::copy_n(slots, n, best);
    } while (std::next_permutation(slots, slots + n));
    int order[7];
    std::iota(order, order + n, 0);
    std::stable_sort(order, order + n, [&](int a, int b) { return Pace(model(field[a], best[a])) > Pace(model(field[b], best[b])); });
    Lineup l;
    for (int i = 0; i < n; i++) l.level[i] = field[order[i]], l.slot[i] = best[order[i]];
    return l;
}
}  // namespace

// a street race's grid, once it is set up: the player starts among the opponents where his car belongs, behind every one
// that is no faster. The race object keeps each car's place on the grid (+0x11C, 0 the pole): the opponents' in their
// order, the player's last
namespace pgr2 {
void MedalGrid() {
    // a hot lap's replay: all of its laps, a loaded one's from its header (+0x6D6: the menu's demos)
    if (I(R) >= 0 && HotLap() && B(R + 0x6D4) && !B(R + 0x6D6)) {
        if (!B(0x28F508)) g_hot.loaded = B(kReplay) ? I(kReplay + 0xC) : 1;
        const bool ours = !g_hot.loaded && g_hot.on && g_hot.event == I(R + 0x20);
        const int laps = g_hot.loaded ? g_hot.loaded : ours ? (g_hot.kept >= 0 ? g_hot.kept : g_hot.run) : 1;
        W32(R + 0x6B8, uint32_t(std::clamp(laps, 1, kMostLaps)));
        if (ours || laps > 1) SetLeft(0);  // driven without a limit
        LOGR("pgr2 medal: %s replay of a hot lap, %d laps", g_hot.loaded ? "a loaded" : "the", I(R + 0x6B8));
    }
    constexpr uint32_t kGrid = R + 0x11C, kModel = 0x248;
    const int n = I(R + 0x6A0) - 1;
    const bool mixed = B(R + 0x6D4) ? g_saved >= 0 && Mixed() : medal_by_result && HasLevels(I(R + 0x18));
    const int players = B(R + 0x6D4) ? 0 : 1;  // a loaded replay counts nobody
    if (!mixed || WinsBy() != kPosition || I(R + 0x69C) != players || n < 2 || n > 7) return;
    if (I(kGrid) != n) return;
    for (int i = 0; i < n; i++)
        if (I(kGrid + uint32_t(i + 1) * 4) != i) return;
    const double mine = Pace(R32(Car(0) + kModel));
    int place = 0;
    while (place < n && Pace(R32(Car(place + 1) + kModel)) >= mine) place++;
    W32(kGrid, uint32_t(place));
    for (int i = place; i < n; i++) W32(kGrid + uint32_t(i + 1) * 4, uint32_t(i + 1));
    std::string paces;
    for (int i = 0; i < n; i++) paces += " " + std::to_string(int(Pace(R32(Car(i + 1) + kModel))));
    LOGR("pgr2 medal: the player's car %u (pace %d) starts at place %d of %d, the opponents' paces:%s", R32(Car(0) + kModel), int(mine),
         place + 1, n + 1, paces.c_str());
}
}  // namespace pgr2

// the cars ranked for the start (0x324C0, once they stand on the grid), from the race object's places (+0x6F4 by car), which
// have the player last: until the first change on the road the HUD would show that. The opponents' drivers go by it too
// (0xBECF0), so a replay needs it as the race had it. In the game's own races the player is the last on the grid
X86_EXTERN_FUNC(__imp__sub_00031EB0);
X86_FUNC(sub_00031EB0) {
    const int cars = I(R + 0x6A0);
    const bool ours = B(R + 0x6D4) ? !B(R + 0x6D6) : pgr2::medal_by_result && I(R + 0x69C) == 1;
    if (ours && cars > 2 && cars <= 8 && uint32_t(I(R + 0x11C)) < uint32_t(cars - 1))
        for (uint32_t i = 0; i < uint32_t(cars); i++) W32(R + 0x6F4 + i * 4, R32(R + 0x11C + i * 4));
    __imp__sub_00031EB0(ctx, base);
}

// the opponents of a race at a level, from FrontEnd\RaceOpponents\Race<event>.<level>.ini (cdecl: event, level): read into
// 0x45A9D8 (their number, then seven of each value) and copied to the opponents' table by 0x14D5F0 (cdecl: event)
X86_EXTERN_FUNC(__imp__sub_00153F70);
X86_EXTERN_FUNC(__imp__sub_0014D5F0);
X86_FUNC(sub_00153F70) {
    constexpr uint32_t kRead = 0x45A9D8, kSize = 0x118;
    constexpr uint32_t kValues[] = {0x04, 0x20, 0x3C, 0x74, 0x90, 0xAC, 0xC8, 0xE4};  // model, colour, helmet, skill, ...
    static bool inside = false;
    uint32_t event = R32(ctx.esp + 4);
    uint32_t type = event < 400 ? uint32_t(S(kEvents + event * 0x68 + 8)) : 0x1F;
    int by = type < 0x1F ? I(kTypes + type * 0x40 + 0x10) : 0;
    if (inside || !Mixed() || (by != kPosition && by != kFirst))
        return __imp__sub_00153F70(ctx, base);
    W32(kChosenLevel, kTop);
    W32(ctx.esp + 8, kTop);
    {
        uint8_t read[6][kSize];
        inside = true;
        for (int l = 1; l <= kTop; l++) {
            CallGuest(ctx, 0x153F70, {event, uint32_t(l)});
            std::memcpy(read[l], kernel::HostPtr(kRead), kSize);
        }
        inside = false;
        auto at = [&](int l, uint32_t value, int i) {
            uint32_t v;
            std::memcpy(&v, read[l] + value + i * 4, 4);
            return v;
        };
        // a level without a file (the city packs' events have one level only) drives as one that has it
        int have = 0;
        for (int l = 1; l <= kTop; l++)
            if (at(l, 0, 0)) have = l;
        for (int l = 1; l <= kTop && have; l++)
            if (!at(l, 0, 0)) std::memcpy(read[l], read[have], kSize);
        int n = int(at(kTop, 0, 0));
        bool same = n >= 1 && n <= 7;
        for (int l = 1; l <= kTop; l++) same = same && int(at(l, 0, 0)) == n;
        if (same) {
            const Lineup lineup = PickLineup(n, [&](int l, int slot) { return at(l, 0x04, slot); });
            std::string line;
            for (int i = 0; i < n; i++) {
                const int from = lineup.slot[i], level = lineup.level[i];
                for (uint32_t value : kValues) W32(kRead + value + uint32_t(i) * 4, at(level, value, from));
                // two of the same car in the same paint: another paint this car has in the event's files
                auto taken = [&](uint32_t model, uint32_t paint) {
                    for (int j = 0; j < i; j++)
                        if (R32(kRead + 0x04 + uint32_t(j) * 4) == model && R32(kRead + 0x20 + uint32_t(j) * 4) == paint) return true;
                    return false;
                };
                uint32_t model = at(level, 0x04, from);
                if (taken(model, at(level, 0x20, from)))
                    for (int k = 0; k < n * kTop; k++)
                        if (at(k / n + 1, 0x04, k % n) == model && !taken(model, at(k / n + 1, 0x20, k % n))) {
                            W32(kRead + 0x20 + uint32_t(i) * 4, at(k / n + 1, 0x20, k % n));
                            break;
                        }
                line += std::string(i ? ", " : "") + Name(level) + " (car " + std::to_string(model) + ")";
            }
            g_field.n = n;
            std::copy_n(lineup.level, n, g_field.level);
            CallGuest(ctx, 0x14D5F0, {event});
            LOGR("pgr2 medal: event %u, grid from pole: %s", event, line.c_str());
            ctx.esp += 4;  // cdecl: the caller drops the arguments
            return;
        }
    }
    __imp__sub_00153F70(ctx, base);
}

// How a driver of the game's steers and what he does with the pedals (thiscall on the driver, car + 0x6740; the step's time).
// The speed he aims for is a share of the line's (+0x1C4), and 0xBECF0 rolls it anew every ten nodes of the road, a second or
// two: 1 + (recklessness - 5) / 15, give or take (10 - skill) / 20, both up to 10. A driver of platinum always has 1. One of
// bronze gets 0.55 to 1.35 and one of steel 0.3 to 1.2: he crawls along a straight, then comes too fast into the bend. Where
// all are like that, as in the game's own Novice, nobody stands out; among better ones he looks lost, or as if his engine
// had failed. So here he keeps an even pace, about as fast on the whole as before (kSwing of the swing left, kLost what it
// cost him). The few steel drivers with less recklessness than the rest (1 for 3) drive as those.
// A replay keeps what its race had
X86_EXTERN_FUNC(__imp__sub_000BDC80);
X86_FUNC(sub_000BDC80) {
    constexpr float kSwing = 0.2f, kLeast = 3, kLost = 0.42f;
    const uint32_t driver = ctx.ecx, share = driver + 0x1C4;
    const float rolled = F(share), skill = F(driver + 0x1B8), reckless = F(driver + 0x1C0);
    if (g_even < 0 && !B(R + 0x6D4)) g_even = pgr2::medal_by_result && HasLevels(I(R + 0x18)) && I(R + 0x20) >= 0 && I(R) >= 0;
    if (g_even <= 0 || B(R + 0x6D6) || skill >= 10 || skill < 1 || B(0x2919A4)) return __imp__sub_000BDC80(ctx, base);
    const float mean = 1 + (reckless - 5) / 15, least = 1 + (std::max(reckless, kLeast) - 5) / 15;
    const float even = least - kLost * (10 - skill) / 20 + kSwing * (rolled - mean);
    WF(share, even);
    __imp__sub_000BDC80(ctx, base);
    if (F(share) == even) WF(share, rolled);
}

// a race's replay is saved (thiscall: the name, then whether it is a ghost instead) and loaded (the same two first)
X86_EXTERN_FUNC(__imp__sub_000A5B60);
X86_FUNC(sub_000A5B60) {
    // a loaded one saved again: as it was
    if (!B(ctx.esp + 8)) kernel::G<uint8_t>(kReplay + 1) = uint8_t(g_saved >= 0 ? g_saved : g_even > 0 ? kMixed : 0);
    __imp__sub_000A5B60(ctx, base);
    kernel::G<uint8_t>(kReplay + 1) = 0;  // the ghosts have the same header
}
X86_EXTERN_FUNC(__imp__sub_000A7170);
X86_FUNC(sub_000A7170) {
    const bool ghost = B(ctx.esp + 8) != 0;
    __imp__sub_000A7170(ctx, base);
    if (ghost || R32(0x34EB0C)) return;  // the error, 0 when read
    g_saved = B(kReplay + 1);
    g_even = g_saved == kMixed;
    kernel::G<uint8_t>(kReplay + 1) = 0;
    LOGR("pgr2 medal: a saved replay of event %d, %s", I(kReplay + 8), g_even ? "a mixed field at an even pace" : "the game's own field");
}

// the pages between the event and the race (ecx: their number, then their ids): without the difficulty's, 9
X86_EXTERN_FUNC(__imp__sub_000AA0D0);
X86_FUNC(sub_000AA0D0) {
    uint32_t list = ctx.ecx;
    __imp__sub_000AA0D0(ctx, base);
    if (!pgr2::medal_by_result || !HasLevels(I(kChosenMode))) return;
    int n = I(list), kept = 0;
    for (int i = 0; i < n && i < 16; i++) {
        uint32_t page = R32(list + 4 + uint32_t(i) * 4);
        if (page != 9) W32(list + 4 + uint32_t(kept++) * 4, page);
    }
    if (kept == n) return;
    W32(list, uint32_t(kept));
    W32(kChosenLevel, kTop);
    W32(kLevelRow, kTop - 1);
}

// the result page's Retry asks for the difficulty first; without it, the restart itself (0x8CD40)
X86_EXTERN_FUNC(__imp__sub_0008E4F0);
X86_EXTERN_FUNC(sub_0008CD40);
X86_FUNC(sub_0008E4F0) {
    if (!pgr2::medal_by_result || !HasLevels(I(R + 0x18))) return __imp__sub_0008E4F0(ctx, base);
    W32(kChosenLevel, kTop);
    W32(kLevelRow, kTop - 1);
    W32(kLevelRowOld, kTop - 1);
    sub_0008CD40(ctx, base);
}

