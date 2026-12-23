#include "stroll.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

#include "scenes.hpp"
#include "setup.hpp"

namespace pvr {

std::vector<Record> scene_stroll(unsigned seed, World& world);

namespace {

constexpr int N = HALLS_N;
constexpr double CELL = HALLS_CELL, PI = 3.14159265358979, RAD = PI / 180;
constexpr double BODY = 26;                    // half the body's width: the ribs stand 8 out of a wall
constexpr double EYES = 72, WALK = 92, DASH = 235;   // units, units a second (a storey is 160 high)

int cell_of(double p) { return int(std::floor(p / CELL)); }
double middle(int n) { return (n + 0.5) * CELL; }
double turned(double degrees) { return std::remainder(degrees, 360.0); }

// The loop: cells {column, row} that follow each other. Along the lower corridor, up into the hall, between its pillars, out by its
// west door and down the long corridor back.
const std::vector<std::array<int, 2>> LOOP = {
    {2, 13}, {3, 13}, {4, 13}, {5, 13}, {6, 13}, {7, 13}, {7, 12}, {7, 11}, {7, 10}, {7, 9}, {8, 9}, {9, 9}, {9, 8}, {9, 7}, {8, 7}, {7, 7}, {7, 8},
    {6, 8}, {5, 8}, {4, 8}, {3, 8}, {2, 8}, {1, 8}, {1, 9}, {1, 10}, {1, 11}, {2, 11}, {2, 12}};

// Where it runs, by the cell it goes for: straight parts of the way, a while before they end.
bool dashes(int c, int r) { return (r == 13 && c >= 4 && c <= 6) || (r == 8 && c >= 2 && c <= 4); }
// Where it jumps, on entering a cell, and how fast the feet leave the floor: over something while it runs, and two small hops.
struct Jump {
    int c, r;
    double speed;
};
constexpr Jump JUMPS[] = {{7, 11, 112}, {3, 8, 150}, {1, 10, 118}};
constexpr double GRAVITY = 420, CROUCH = 0.16;       // units a second a second; seconds

// Slow, never repeating, -1 to 1: what a head does that is held still.
double drift(double t, double k) { return (std::sin(t * 0.61 + k) + std::sin(t * 1.07 + 2.3 * k) + 0.6 * std::sin(t * 1.83 + 4.1 * k)) / 2.6; }

}  // namespace

bool stroll_free(double x, double z) {
    // The rock and pillars nearest to the body, a circle.
    const int c0 = cell_of(x), r0 = cell_of(z);
    for (int r = r0 - 1; r <= r0 + 1; r++)
        for (int c = c0 - 1; c <= c0 + 1; c++) {
            double half = halls_height(c, r) == 0 ? CELL / 2 : halls_pillar(c, r) ? 16 : 0;
            if (half == 0) continue;
            double dx = std::max(std::abs(x - middle(c)) - half, 0.0), dz = std::max(std::abs(z - middle(r)) - half, 0.0);
            if (dx * dx + dz * dz < BODY * BODY) return false;
        }
    return true;
}

Stroller::Stroller() : px(middle(2)), pz(middle(13)), yaw(90) {
    for (size_t i = 0; i <= LOOP.size(); i++) way.push_back(LOOP[i % LOOP.size()][1] * N + LOOP[i % LOOP.size()][0]);
}

// Towards a speed, in about `slowness` seconds, and along what is in the way.
void Stroller::move(double seconds, double want_x, double want_z, double slowness) {
    const double k = 1 - std::exp(-seconds / slowness);
    vx += (want_x - vx) * k, vz += (want_z - vz) * k;
    const double from_x = px, from_z = pz;
    // In parts that are shorter than anything is thick.
    const int parts = 1 + int(std::hypot(vx, vz) * seconds / 4);
    for (int i = 0; i < parts; i++) {
        double dx = vx * seconds / parts, dz = vz * seconds / parts;
        if (stroll_free(px + dx, pz + dz)) px += dx, pz += dz;
        else if (stroll_free(px + dx, pz)) px += dx;
        else if (stroll_free(px, pz + dz)) pz += dz;
        else break;
    }
    const double gone = std::hypot(px - from_x, pz - from_z), speed = seconds > 0 ? gone / seconds : 0;
    time += seconds;
    if (!in_air) stride += gone / (28 + 0.13 * speed);   // faster: longer steps, and more of them
    effort += ((in_air ? 0 : std::min(speed / WALK, 1.6)) - effort) * (1 - std::exp(-seconds / 0.18));
}

// Down in the knees, off the floor, and down again into the knees, which take the speed the body comes with.
void Stroller::jump(double seconds) {
    if (crouch > 0 && (crouch -= seconds) <= 0) crouch = 0, in_air = true, feet_speed = jump_speed;
    if (in_air) {
        feet += feet_speed * seconds - GRAVITY * seconds * seconds / 2, feet_speed -= GRAVITY * seconds;
        if (feet <= 0) knees_speed += feet_speed, feet = feet_speed = 0, in_air = false;
    }
    for (int i = 0; i < 4; i++) {
        const double h = seconds / 4, quickness = 12, to = crouch > 0 ? -9 : 0;
        knees_speed += (quickness * quickness * (to - knees) - 1.3 * quickness * knees_speed) * h;
        knees += knees_speed * h;
    }
    const double to = in_air ? -feet_speed / 60 : 0;     // up with the body, and down to where it will land
    tilt += (to - tilt) * (1 - std::exp(-seconds / 0.1));
}

// A head has some weight: a spring without overshoot.
void Stroller::turn_head(double seconds, double to_yaw, double to_pitch, double quickness) {
    for (int i = 0; i < 4; i++) {
        const double h = seconds / 4;
        yaw_speed += (quickness * quickness * turned(to_yaw - yaw) - 2 * quickness * yaw_speed) * h;
        pitch_speed += (quickness * quickness * (to_pitch - pitch) - 2 * quickness * pitch_speed) * h;
        yaw += yaw_speed * h, pitch += pitch_speed * h;
    }
    yaw = turned(yaw);
}

void Stroller::step(double seconds) {
    // The path goes through the middles of the cells, but round the pillars. The body goes for a place on it some way ahead, which
    // makes curves of its corners.
    auto place = [&](size_t i) {
        int c = way[i] % N, r = way[i] / N;
        double x = middle(c), z = middle(r);
        if (halls_pillar(c, r)) {              // past it, on the side of the hall's middle
            const size_t a = i ? i - 1 : i, b = std::min(i + 1, way.size() - 1);
            const bool across = std::abs(way[b] - way[a]) < N / 2;
            (across ? z : x) += across ? (r < 7 ? 52 : -52) : (c < 8 ? 52 : -52);
        }
        return std::array{x, z};
    };
    auto distance = [&](size_t i) { auto [x, z] = place(i); return std::hypot(x - px, z - pz); };
    // Beside a pillar it has to be there before it turns, or it would turn into the pillar.
    auto there = [&](size_t i) { return distance(i) < (halls_pillar(way[i] % N, way[i] / N) ? 24 : 74); };
    while (there(next)) {
        if (++next < way.size()) continue;
        rounds++;
        next = 1;
        break;
    }
    auto [tx, tz] = place(next);
    const int c = cell_of(px), r = cell_of(pz), here = r * N + c;
    const double towards = std::atan2(tx - px, tz - pz) / RAD;

    // In the middle of the hall it stops, once a round, and looks around.
    if (halls_height(c, r) == 256 && c == 9 && r == 7 && time - stood_at > 20) stood_at = time, stand_until = time + 5.2;
    const bool standing = time < stand_until, dash = !standing && dashes(way[next] % N, way[next] / N);
    if (here != jump_cell) {
        jump_cell = here;
        for (const Jump& j : JUMPS)
            if (j.c == c && j.r == r) crouch = CROUCH, jump_speed = j.speed;
    }
    jump(seconds);

    // Where the eyes go: ahead on the path, further than the feet, and at times into an opening beside it.
    auto [fx, fz] = place(std::min(next + 1, way.size() - 1));
    double look_yaw = std::atan2((tx + fx) / 2 - px, (tz + fz) / 2 - pz) / RAD, look_pitch = 2.5, quickness = 4.2;
    if (standing) {
        const double t = time - stood_at;      // left and up, across to the right, then on
        look_yaw = towards + (t < 1.7 ? -62 : t < 3.7 ? 58 : 0), look_pitch = t < 1.7 ? -17 : t < 3.7 ? -9 : 1;
        quickness = 2.9;
    } else if (dash) {                         // no time to look around
        look_pitch = 4, glance_until = time;
    } else {
        if (here != glance_cell) {
            glance_cell = here;
            const unsigned dice = (unsigned(here) * 2654435761u) >> 24;
            const double s = std::sin(towards * RAD), k = std::cos(towards * RAD);
            // The cells to the right and to the left of the one ahead.
            const int ac = cell_of(px + s * CELL * 0.8), ar = cell_of(pz + k * CELL * 0.8);
            const int rc = int(std::lround(k)), rr = -int(std::lround(s));
            for (int side : dice & 1 ? std::array{1, -1} : std::array{-1, 1}) {
                const int sc = ac + side * rc, sr = ar + side * rr, to = sr * N + sc;
                if (time < glance_until + 0.7 || halls_height(sc, sr) == 0) continue;
                if (std::find(way.begin() + long(next), way.begin() + long(std::min(next + 3, way.size())), to) != way.begin() + long(std::min(next + 3, way.size()))) continue;
                glance_yaw = side * (38 + int(dice % 14)), glance_pitch = double(dice % 5) - 1, glance_until = time + 0.95 + dice % 4 * 0.12;
                break;
            }
            if (time > glance_until + 2.2 && dice % 3 == 0)      // nothing there: at the wall, the lamps, the floor
                glance_yaw = dice & 8 ? 17 : -17, glance_pitch = dice & 4 ? -9 : 9, glance_until = time + 0.7;
        }
        if (time < glance_until) look_yaw = towards + glance_yaw, look_pitch = glance_pitch, quickness = 5.2;
        if (halls_height(c, r) == 256 && time >= glance_until) look_pitch = -5;
    }
    look_yaw += 2.2 * drift(time, 1), look_pitch += 1.3 * drift(time, 5);
    turn_head(seconds, look_yaw, look_pitch, quickness);
    lean += (std::clamp(yaw_speed / 90, -1.0, 1.0) * 0.8 * std::min(effort, 1.0) - lean) * (1 - std::exp(-seconds / 0.3));

    // Slower where the way bends, and while the head is turned.
    const double bend = std::abs(turned(std::atan2(fx - tx, fz - tz) / RAD - towards));
    double speed = standing ? 0 : WALK * (1 - 0.25 * std::min(bend, 90.0) / 90) * (time < glance_until ? 0.88 : 1) * (1 + 0.05 * drift(time, 9));
    if (dash) speed = DASH;
    if (in_air) speed = std::hypot(vx, vz);    // nothing to push against
    move(seconds, std::sin(towards * RAD) * speed, std::cos(towards * RAD) * speed, dash ? 0.22 : 0.3);
}

HallsEye Stroller::eye() const {
    // The head is lowest when a foot comes down and highest over the leg that stands; it goes to the side of that leg, once
    // from side to side in two steps. The neck takes most of it back: the eyes stay on what they look at.
    const double a = std::min(effort, 1.0), hard = std::max(effort, 0.0), step = 2 * PI * stride, side = PI * stride;
    const double rise = -1.55 * hard * (std::cos(step) + 0.22 * std::cos(2 * step + 0.6)), sway = 1.5 * a * std::sin(side);
    const double rest = 1 - 0.7 * a, breath = std::sin(time * 1.55);
    const double s = std::sin(yaw * RAD), c = std::cos(yaw * RAD);
    return {px + sway * c, EYES + feet + knees + rise + 0.45 * rest * breath, pz - sway * s,
            yaw - 0.35 * a * std::sin(side - 0.4) + 0.5 * rest * drift(time, 2),
            pitch + tilt - 0.28 * knees + 0.32 * hard * std::cos(step - 0.7) + rest * (0.35 * drift(time, 7) - 0.12 * breath),
            lean + 0.42 * a * std::sin(side - 0.2) + 0.15 * rest * drift(time, 4)};
}

const std::vector<HallsEye>& stroll_film() {
    static const std::vector<HallsEye> film = [] {
        // The second round, so that it begins as it ends. What is left of a difference (steps, breath) goes over the last second.
        Stroller s;
        std::vector<HallsEye> before, round;
        auto walk = [&](int rounds, std::vector<HallsEye>& to) {
            while (s.round() < rounds) {
                if (to.size() == 180 * 60) throw std::runtime_error("stroll: the walker is stuck, no round in three minutes");
                s.step(1 / 60.0), to.push_back(s.eye());
            }
        };
        walk(1, before), walk(2, round);
        const size_t over = 60;
        for (size_t i = 0; i < over; i++) {
            HallsEye& to = round[round.size() - over + i];
            const HallsEye& from = before[before.size() - over + i];
            double k = double(i + 1) / over;
            k = k * k * (3 - 2 * k);
            to.x += k * (from.x - to.x), to.y += k * (from.y - to.y), to.z += k * (from.z - to.z);
            to.yaw += k * turned(from.yaw - to.yaw), to.pitch += k * (from.pitch - to.pitch), to.roll += k * (from.roll - to.roll);
        }
        return round;
    }();
    return film;
}

// The seed is the frame, in 60ths of a second.
std::vector<Record> scene_stroll(unsigned seed, World& world) {
    static const HallsLevel& level = halls_level(true);
    static World textures;
    static const HallsMaps maps = halls_textures(level, textures);
    world.mem = textures.mem;
    world.background = 0x4208;                 // a grey of the level: it shows in single pixels where walls meet (build_joined)
    const std::vector<HallsEye>& film = stroll_film();
    return halls_draw(level, maps, film[seed % film.size()], {.near = STROLL_NEAR});
}

}  // namespace pvr
