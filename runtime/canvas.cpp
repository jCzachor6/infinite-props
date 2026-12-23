#include "iprop/Rows.hpp"
#include "iprop/math/Bezier.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <tuple>
#include <vector>

namespace iprop::detail {
namespace {

// Scaled, rounded coordinate (spec §8.1: multiply by the scale factor, then
// round to the nearest integer, half away from zero). Non-finite or
// out-of-range values trap: a cast out of i32 range would be UB.
i32 scaledCoord(Execution& ex, f32 value, f32 scale) {
    const f32 scaled = value * scale;
    if (!std::isfinite(scaled) || scaled < -2147483648.f || scaled >= 2147483648.f) {
        ex.trap("coordinate out of range", ErrorReason::NumericRange);
    }
    return static_cast<i32>(std::round(scaled));
}

// A raster coordinate: floor/ceil must stay within i32 (spec §11 formulas).
i32 coordToInt(Execution& ex, f32 value, const char* what) {
    if (!std::isfinite(value) || value < -2147483648.f || value >= 2147483648.f) {
        ex.trap(std::string("coordinate out of range (") + what + ")", ErrorReason::NumericRange);
    }
    return static_cast<i32>(value);
}

// A round-capped stroke sampled at integer raster coordinates, like oval.
// Charge the full expanded control box even when it lies off canvas.
void strokeCurve(Execution& ex, std::array<Vec2, 4> points, std::size_t count,
                  f32 thickness, const Color& colour) {
    if (!std::isfinite(thickness)) {
        ex.trap("curve thickness out of range", ErrorReason::NumericRange);
    }
    if (thickness <= 0.f) {
        return;
    }
    for (std::size_t i = 0; i < count; ++i) {
        ex.work();
        points[i].x *= ex.canvas().scaleX;
        points[i].y *= ex.canvas().scaleY;
        if (!std::isfinite(points[i].x) || !std::isfinite(points[i].y)) {
            ex.trap("coordinate out of range (curve control)", ErrorReason::NumericRange);
        }
    }
    f32 left = points[0].x, right = left, top = points[0].y, bottom = top;
    for (std::size_t i = 1; i < count; ++i) {
        ex.work();
        left = std::min(left, points[i].x);
        right = std::max(right, points[i].x);
        top = std::min(top, points[i].y);
        bottom = std::max(bottom, points[i].y);
    }
    const f32 radius = thickness * 0.5f;
    const i32 x0 = coordToInt(ex, std::floor(left - radius), "curve x");
    const i32 x1 = coordToInt(ex, std::ceil(right + radius), "curve x");
    const i32 y0 = coordToInt(ex, std::floor(top - radius), "curve y");
    const i32 y1 = coordToInt(ex, std::ceil(bottom + radius), "curve y");
    const auto kernel = count == 3
        ? math::BezierKernel::quadratic(points[0], points[1], points[2])
        : math::BezierKernel::cubic(points[0], points[1], points[2], points[3]);
    // Most of a thin stroke's box is nowhere near the curve. A pixel outside
    // every covering capsule cannot be within the radius and is not searched.
    const auto cover = kernel.cover(radius);
    struct Columns { i32 from, to; };
    std::array<Columns, std::tuple_size_v<decltype(cover.chords)>> stretches;
    const i32 firstColumn = std::max(x0, 0), lastColumn = std::min(x1, static_cast<i32>(ex.canvas().width) - 1);
    const i32 lastRow = std::min(y1, static_cast<i32>(ex.canvas().height) - 1);
    const CompositionMode mode = ex.target.mode;
    u32 candidate = 0;
    for (i32 y = std::max(y0, 0); y <= lastRow; ++y) {
        ex.work();
        // The columns the row shares with each capsule, from left to right.
        std::size_t crossed = 0;
        if (cover.count == 0) stretches[crossed++] = {firstColumn, lastColumn};
        for (std::size_t i = 0; i < cover.count; ++i) {
            if (cover.chords[i].top > y || y > cover.chords[i].bottom) continue;
            const auto [start, end] = cover.across(cover.chords[i], y);
            const double from = std::max(std::ceil(start), static_cast<double>(firstColumn));
            const double to = std::min(std::floor(end), static_cast<double>(lastColumn));
            if (from > to) continue;
            const Columns columns{static_cast<i32>(from), static_cast<i32>(to)};
            std::size_t at = crossed++;
            for (; at > 0 && stretches[at - 1].from > columns.from; --at) stretches[at] = stretches[at - 1];
            stretches[at] = columns;
        }
        // Neighbouring pixels inside the stroke are painted together.
        i32 begin = firstColumn, x = begin;
        for (std::size_t i = 0; i < crossed; ++i) {
            if (stretches[i].from > x) {
                paintRun(ex.target, *ex.workMeter, begin, y, x - begin, colour, mode);
                begin = x = stretches[i].from;
            }
            for (; x <= stretches[i].to; ++x) {
                ex.work(25); // Five candidates with at most five Newton evaluations.
                if (kernel.within({static_cast<f32>(x), static_cast<f32>(y)}, radius, candidate)) continue;
                paintRun(ex.target, *ex.workMeter, begin, y, x - begin, colour, mode);
                begin = x + 1;
            }
        }
        paintRun(ex.target, *ex.workMeter, begin, y, x - begin, colour, mode);
    }
}

// §11.2 point-in-polygon fill over scaled (f32) coordinates: a pixel is inside
// when an odd number of edges that straddle its centre row cross to the right
// of its centre, each crossing evaluated in the pinned operation order. A
// crossing depends only on the row, so a row's crossings are sorted and cut it
// into runs that are inside and outside in turn.
void fillPolygon(Execution& ex, std::span<const Vec2> points, const Color& colour) {
    if (points.empty()) {
        return;
    }
    f32 left = points[0].x, right = points[0].x, top = points[0].y, bottom = points[0].y;
    for (const auto& p : points) {
        ex.work();
        left = std::min(left, p.x);
        right = std::max(right, p.x);
        top = std::min(top, p.y);
        bottom = std::max(bottom, p.y);
    }
    const i32 x0 = coordToInt(ex, std::floor(left), "poly x");
    const i32 x1 = coordToInt(ex, std::ceil(right), "poly x");
    const i32 y0 = coordToInt(ex, std::floor(top), "poly y");
    const i32 y1 = coordToInt(ex, std::ceil(bottom), "poly y");

    const std::size_t n = points.size();
    std::array<f32, 16> fixed;
    std::vector<f32> large;
    if (n > fixed.size()) large.resize(n);
    f32* const crossings = n > fixed.size() ? large.data() : fixed.data();

    const i64 from = std::max(x0, 0), to = std::min<i64>(x1, static_cast<i64>(ex.canvas().width) - 1);
    const i64 lastRow = std::min<i64>(y1, static_cast<i64>(ex.canvas().height) - 1);
    const CompositionMode mode = ex.target.mode;
    if (from > to) return;
    for (i64 py = std::max(y0, 0); py <= lastRow; ++py) {
        ex.work(1 + n);
        const f32 cy = static_cast<f32>(py) + .5f;
        std::size_t count = 0;
        for (std::size_t i = 0, j = n - 1; i < n; j = i++) {
            const auto& a = points[i]; // current vertex
            const auto& d = points[j]; // previous vertex
            if ((a.y > cy) != (d.y > cy)) {
                // Pixel centres and the QuantSpace operation order, for
                // bit-compatible edge pixels (spec §11.2).
                const f32 crossing = (d.x - a.x) * (cy - a.y) / (d.y - a.y) + a.x;
                // No centre is left of a NaN crossing; it never counts.
                if (crossing == crossing) crossings[count++] = crossing;
            }
        }
        std::sort(crossings, crossings + count);
        // The first pixel whose centre is not left of a crossing. Centres are
        // halves below 2^24 and a crossing is an f32: binary64 holds both.
        const auto pastCrossing = [&](f32 crossing) -> i64 {
            const double at = static_cast<double>(crossing) - 0.5;
            if (at <= static_cast<double>(from)) return from;
            return at > static_cast<double>(to) ? to + 1 : static_cast<i64>(std::ceil(at));
        };
        i64 begin = from;
        for (std::size_t passed = 0; passed <= count && begin <= to; ++passed) {
            const i64 end = passed < count ? pastCrossing(crossings[passed]) : to + 1;
            if (((count - passed) & 1u) != 0 && end > begin) paintRun(ex.target, *ex.workMeter, begin, py, end - begin, colour, mode);
            begin = std::max(begin, end);
        }
    }
}

// An ellipse: the pixels whose offset from the centre, scaled by the radii,
// has a length of at most one (spec §11.3). Every step of the test is monotone
// in the distance from the centre column, so a row's pixels are neighbours
// around it and only the ends need the test.
void fillOval(Execution& ex, f32 x, f32 y, f32 rx, f32 ry, const Color& colour) {
    const i32 y0 = coordToInt(ex, std::floor(y - ry), "oval y");
    const i32 y1 = coordToInt(ex, std::ceil(y + ry), "oval y");
    const i32 x0 = coordToInt(ex, std::floor(x - rx), "oval x");
    const i32 x1 = coordToInt(ex, std::ceil(x + rx), "oval x");
    const i64 from = std::max(x0, 0), to = std::min<i64>(x1, static_cast<i64>(ex.canvas().width) - 1);
    const i64 lastRow = std::min<i64>(y1, static_cast<i64>(ex.canvas().height) - 1);
    if (from > to) return;
    const CompositionMode mode = ex.target.mode;
    for (i64 py = std::max(y0, 0); py <= lastRow; ++py) {
        ex.work();
        const f32 ny = (static_cast<f32>(py) - y) / ry;
        const auto inside = [&](i64 px) {
            const f32 nx = (static_cast<f32>(px) - x) / rx;
            return nx * nx + ny * ny <= 1.f;
        };
        // The covered pixel nearest to the centre column, if there is one.
        i64 middle = std::clamp(static_cast<i64>(std::floor(static_cast<double>(x) + 0.5)), from, to);
        if (!inside(middle)) {
            if (middle > from && inside(middle - 1)) --middle;
            else if (middle < to && inside(middle + 1)) ++middle;
            else continue;
        }
        // Close to both ends in binary64, then exactly there.
        const double reach = std::fabs(static_cast<double>(rx)) *
            std::sqrt(std::max(0.0, 1.0 - static_cast<double>(ny) * static_cast<double>(ny)));
        const auto end = [&](double estimate, i64 outward, i64 limit) {
            i64 px = std::clamp(static_cast<i64>(estimate), std::min(middle, limit), std::max(middle, limit));
            while (!inside(px)) { ex.work(); px -= outward; }
            while (px != limit && inside(px + outward)) { ex.work(); px += outward; }
            return px;
        };
        const i64 first = end(std::ceil(static_cast<double>(x) - reach), -1, from);
        const i64 last = end(std::floor(static_cast<double>(x) + reach), 1, to);
        paintRun(ex.target, *ex.workMeter, first, py, last - first + 1, colour, mode);
    }
}

} // namespace

void compositePixel(Execution& ex, i32 x, i32 y, const Color& src, CompositionMode mode) {
    Canvas& canvas = ex.canvas();
    if (!canvas.contains(x, y)) {
        return;
    }
    Color& dst = canvas.at(static_cast<u32>(x), static_cast<u32>(y));
    if (ex.target.clips.empty()) {
        dst = composePixel(dst, src, resolveComposition(mode, ex.target.mode));
        return;
    }
    const auto coverage = clipCoverage(ex, x, y);
    if (!coverage) return;
    auto source = src;
    source.a = multiplyCoverage(source.a, coverage);
    dst = composePixel(dst, source, resolveComposition(mode, ex.target.mode));
}

void drawPixel(Execution& ex, i32 x, i32 y, Color colour) {
    const i32 row = scaledCoord(ex, static_cast<f32>(y), ex.canvas().scaleY);
    const i32 column = scaledCoord(ex, static_cast<f32>(x), ex.canvas().scaleX);
    compositePixel(ex, column, row, colour);
}

// Canvas operations (spec §9.8, exact rasterization §11).
bool stepCanvas(Execution& ex, Instruction ins) {
    const f32 sX = ex.canvas().scaleX;
    const f32 sY = ex.canvas().scaleY;
    switch (ins.opcode) {
    case Opcode::Pixel: {
        const Color colour = ex.popColor();
        const i32 y = ex.popI32();
        const i32 x = ex.popI32();
        drawPixel(ex, x, y, colour);
        ++ex.frame().ip;
        return true;
    }

    case Opcode::Rect: {
        const Color colour = ex.popColor();
        const f32 h = ex.popF32() * sY;
        const f32 w = ex.popF32() * sX;
        const f32 y = ex.popF32() * sY;
        const f32 x = ex.popF32() * sX;
        const std::array<Vec2, 4> corners{{{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}}};
        fillPolygon(ex, corners, colour);
        ++ex.frame().ip;
        return true;
    }

    case Opcode::Line: {
        const Color colour = ex.popColor();
        const i32 thickness = ex.popI32();
        const f32 by = ex.popF32() * sY;
        const f32 bx = ex.popF32() * sX;
        const f32 ay = ex.popF32() * sY;
        const f32 ax = ex.popF32() * sX;
        const f32 dx = bx - ax;
        const f32 dy = by - ay;
        const i32 steps = std::max(
            1, coordToInt(ex, std::ceil(std::max(std::fabs(dx), std::fabs(dy))), "line length"));
        if (thickness > 0) {
            for (i32 i = 0; i <= steps; ++i) {
                ex.work();
                const f32 t = static_cast<f32>(i) / static_cast<f32>(steps);
                const i32 ix = static_cast<i32>(std::round(ax + dx * t));
                const i64 iy = static_cast<i32>(std::round(ay + dy * t));
                const i64 end = std::min<i64>(iy + thickness, ex.canvas().height);
                for (i64 y = std::max<i64>(iy, 0); y < end; ++y) {
                    ex.work();
                    compositePixel(ex, ix, static_cast<i32>(y), colour);
                }
            }
        }
        ++ex.frame().ip;
        return true;
    }

    case Opcode::Curve:
    case Opcode::CurveCubic: {
        const Color colour = ex.popColor();
        const f32 thickness = ex.popF32();
        const std::size_t count = ins.opcode == Opcode::Curve ? 3 : 4;
        std::array<Vec2, 4> points{};
        for (std::size_t i = count; i > 0; --i) {
            ex.work();
            points[i - 1] = ex.popVec2();
        }
        strokeCurve(ex, points, count, thickness, colour);
        ++ex.frame().ip;
        return true;
    }

    case Opcode::Poly: {
        const Color colour = ex.popColor();
        const u16 count = ins.operand;
        std::vector<Vec2> points(count);
        for (u16 i = count; i > 0; --i) {
            ex.work();
            const f32 y = ex.popF32() * sY;
            const f32 x = ex.popF32() * sX;
            points[i - 1] = {x, y};
        }
        fillPolygon(ex, points, colour);
        ++ex.frame().ip;
        return true;
    }

    case Opcode::PolyList: {
        const auto colour = ex.popColor();
        const auto list = ex.popHandle<ListValue>("list handle");
        if (list.type != ValueType::list(ValueType::Vec2)) ex.trap("poly points must be list<vec2>", ErrorReason::StackType);
        if (list.data->elements.size() < 3) ex.trap("poly requires at least three vertices", ErrorReason::NumericRange);
        std::vector<Vec2> points;
        points.reserve(list.data->elements.size());
        for (const auto& value : list.data->elements) {
            ex.work();
            const auto point = std::get<Vec2>(value);
            points.push_back({point.x * sX, point.y * sY});
        }
        fillPolygon(ex, points, colour);
        ++ex.frame().ip;
        return true;
    }

    case Opcode::Oval: {
        const Color colour = ex.popColor();
        const f32 ry = ex.popF32() * sY;
        const f32 rx = ex.popF32() * sX;
        const f32 y = ex.popF32() * sY;
        const f32 x = ex.popF32() * sX;
        fillOval(ex, x, y, rx, ry, colour);
        ++ex.frame().ip;
        return true;
    }

    case Opcode::Weather: {
        const i32 amount = ex.popI32();
        const u32 seed = static_cast<u32>(ex.popI32());
        if (ex.target.buffer->encoding == SurfaceBuffer::Encoding::Direction)
            ex.trap("weather cannot run in a direction capture", ErrorReason::RuntimeViolation);
        const u32 w = ex.canvas().width;
        const u32 h = ex.canvas().height;
        for (u32 y = 0; y < h; ++y) {
            ex.work();
            for (u32 x = 0; x < w; ++x) {
                ex.work();
                Color& c = ex.canvas().at(x, y);
                if (c.a == 0 || (c.r > 230 && c.g < 180)) {
                    continue;
                }
                u32 hv = seed ^ (x / 2u) * 73856093u ^ (y / 2u) * 19349663u;
                hv ^= hv >> 16u;
                hv *= 0x7feb352du;
                hv ^= hv >> 15u;
                if (hv % 4u != 0) {
                    continue;
                }
                // i64 arithmetic keeps the remainder defined for every
                // amount; the spec formula (spec §11.6) stays exact.
                const i32 delta =
                    static_cast<i32>(static_cast<i64>(hv >> 8u) % (static_cast<i64>(amount) * 2 + 1)) -
                    amount;
                const auto tone = [delta](u8 v) {
                    return static_cast<u8>(std::clamp(static_cast<i32>(v) + delta, 0, 255));
                };
                weatherPixel(ex, static_cast<i32>(x), static_cast<i32>(y),
                    {tone(c.r), tone(c.g), tone(c.b), c.a});
            }
        }
        ++ex.frame().ip;
        return true;
    }

    default:
        return false;
    }
}

} // namespace iprop::detail
