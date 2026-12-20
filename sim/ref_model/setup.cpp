#include "setup.hpp"

#include <algorithm>
#include <cmath>

namespace pvr {

namespace {

// Floor and ceiling of a / 16 for any sign.
int floor16(int a) { return a >> 4; }
int ceil16(int a) { return (a + 15) >> 4; }

uint32_t fixed16(double v) {
    // Rounded to the nearest 1/65536, low 32 bits.
    return uint32_t(int64_t(std::llround(v * 65536.0)));
}

}  // namespace

std::optional<Record> setup(Corner c0, Corner c1, Corner c2, bool translucent) {
    // Twice the area, in 1/256 pixel^2. Positive is the winding the edge
    // functions below are written for; the other one gets two corners swapped.
    auto area2 = [](Corner p, Corner q, Corner r) {
        return int64_t(q.x - p.x) * (r.y - p.y) - int64_t(r.x - p.x) * (q.y - p.y);
    };
    int64_t area = area2(c0, c1, c2);
    if (area == 0) return std::nullopt;
    if (area < 0) {
        std::swap(c1, c2);
        area = -area;
    }

    // A pixel's centre is at 16 * p + 8. The centres that can be inside lie
    // between the smallest and the largest corner coordinate.
    int xlo = std::min({c0.x, c1.x, c2.x}), xhi = std::max({c0.x, c1.x, c2.x});
    int ylo = std::min({c0.y, c1.y, c2.y}), yhi = std::max({c0.y, c1.y, c2.y});
    int xmin = std::max(ceil16(xlo - 8), 0), xmax = std::min(floor16(xhi - 8), SCREEN_W - 1);
    int ymin = std::max(ceil16(ylo - 8), 0), ymax = std::min(floor16(yhi - 8), SCREEN_H - 1);
    if (xmin > xmax || ymin > ymax) return std::nullopt;

    Record r;
    r.f[0] = uint32_t(xmin) | uint32_t(xmax) << 16;
    r.f[1] = uint32_t(ymin) | uint32_t(ymax) << 16 | uint32_t(translucent) << 31;

    const Corner c[3] = {c0, c1, c2};
    for (int i = 0; i < 3; i++) {
        Corner p = c[i], q = c[(i + 1) % 3];
        int a = p.y - q.y, b = q.x - p.x;
        int64_t cc = int64_t(p.x) * q.y - int64_t(q.x) * p.y;
        bool left_or_top = a > 0 || (a == 0 && b > 0);
        int64_t e0 = int64_t(a) * 8 + int64_t(b) * 8 + cc - (left_or_top ? 0 : 1);
        r.f[2 + 2 * i] = uint32_t(int32_t(e0));
        r.f[3 + 2 * i] = (uint32_t(a) & 0xFFFF) | (uint32_t(b) & 0xFFFF) << 16;
    }

    // A plane through the three corners' values, in 16.16: its steps for a
    // pixel, in floating point and then rounded; its value at the first
    // pixel of the bounding box, worked out from a corner, with half a unit
    // added so that taking the bits from 16 up rounds to the nearest instead
    // of down; and from there back to pixel (0, 0) with the rounded steps, so
    // that the value inside the triangle is the one meant and the rounding
    // error is all in the start value.
    double dx1 = c[1].x - c[0].x, dx2 = c[2].x - c[0].x;
    double dy1 = c[1].y - c[0].y, dy2 = c[2].y - c[0].y;
    auto plane = [&](double v0, double v1, double v2, uint32_t* out) {
        double d1 = v1 - v0, d2 = v2 - v0;
        double sx = (d1 * dy2 - d2 * dy1) / double(area), sy = (d2 * dx1 - d1 * dx2) / double(area);
        uint32_t step_x = fixed16(sx * SUB), step_y = fixed16(sy * SUB);
        double first = v0 + sx * (xmin * SUB + 8 - c[0].x) + sy * (ymin * SUB + 8 - c[0].y) + 0.5;
        out[0] = fixed16(first) - step_x * uint32_t(xmin) - step_y * uint32_t(ymin);
        out[1] = step_x;
        out[2] = step_y;
    };
    plane(c[0].z, c[1].z, c[2].z, &r.f[8]);
    plane(c[0].r, c[1].r, c[2].r, &r.g[0]);
    plane(c[0].g, c[1].g, c[2].g, &r.g[3]);
    plane(c[0].b, c[1].b, c[2].b, &r.g[6]);
    return r;
}

int submit(std::vector<Record>& out, Point p0, Point p1, Point p2, uint16_t colour, bool translucent) {
    double r = (colour >> 11) * 255.0 / 31, g = ((colour >> 5) & 63) * 255.0 / 63, b = (colour & 31) * 255.0 / 31;
    for (Point* p : {&p0, &p1, &p2}) p->r = r, p->g = g, p->b = b;
    return submit(out, p0, p1, p2, translucent);
}

int submit(std::vector<Record>& out, Point p0, Point p1, Point p2, bool translucent) {
    // Cut against the four sides of the screen, one after the other
    // (Sutherland-Hodgman); depth and colour are linear on the screen, so
    // they are cut along.
    std::vector<Point> poly = {p0, p1, p2}, next;
    auto cut = [&](auto inside, auto cross) {
        next.clear();
        for (size_t i = 0; i < poly.size(); i++) {
            Point a = poly[i], b = poly[(i + 1) % poly.size()];
            bool ia = inside(a), ib = inside(b);
            if (ia) next.push_back(a);
            if (ia != ib) next.push_back(cross(a, b));
        }
        poly.swap(next);
    };
    auto at_x = [](double x) {
        return [x](Point a, Point b) {
            double t = (x - a.x) / (b.x - a.x);
            return Point{x, a.y + t * (b.y - a.y), a.z + t * (b.z - a.z), a.r + t * (b.r - a.r), a.g + t * (b.g - a.g), a.b + t * (b.b - a.b)};
        };
    };
    auto at_y = [](double y) {
        return [y](Point a, Point b) {
            double t = (y - a.y) / (b.y - a.y);
            return Point{a.x + t * (b.x - a.x), y, a.z + t * (b.z - a.z), a.r + t * (b.r - a.r), a.g + t * (b.g - a.g), a.b + t * (b.b - a.b)};
        };
    };
    cut([](Point p) { return p.x >= 0; }, at_x(0));
    cut([](Point p) { return p.x <= SCREEN_W; }, at_x(SCREEN_W));
    cut([](Point p) { return p.y >= 0; }, at_y(0));
    cut([](Point p) { return p.y <= SCREEN_H; }, at_y(SCREEN_H));
    if (poly.size() < 3) return 0;

    auto corner = [](Point p) {
        return Corner{std::clamp(int(std::lround(p.x * SUB)), 0, COORD_MAX),
                      std::clamp(int(std::lround(p.y * SUB)), 0, COORD_MAX),
                      std::clamp(int(std::lround(1 + p.z * 65533.0)), 1, 65534),
                      std::clamp(int(std::lround(p.r)), 0, 255), std::clamp(int(std::lround(p.g)), 0, 255),
                      std::clamp(int(std::lround(p.b)), 0, 255)};
    };
    int made = 0;
    for (size_t i = 1; i + 1 < poly.size(); i++) {
        if (out.size() >= size_t(MAX_TRIANGLES)) break;
        if (auto r = setup(corner(poly[0]), corner(poly[i]), corner(poly[i + 1]), translucent)) {
            out.push_back(*r);
            made++;
        }
    }
    return made;
}

}  // namespace pvr
