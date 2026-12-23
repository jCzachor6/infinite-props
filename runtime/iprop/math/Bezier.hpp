#pragma once
#include "iprop/Types.hpp"
#include <array>
#include <cstddef>

namespace iprop::math {

// A value kernel prepared once for many distance queries. Factories cache only
// control-dependent expressions; Newton iteration and rounding remain pinned.
class BezierKernel {
public:
    static BezierKernel quadratic(Vec2 a, Vec2 b, Vec2 c);
    static BezierKernel cubic(Vec2 a, Vec2 b, Vec2 c, Vec2 d);
    f32 distanceTo(Vec2 point) const;
    // Exactly `distanceTo(point) <= radius`, for strokes: the search stops at
    // the first evaluated point that is certainly inside. It starts from the
    // candidate `first` and leaves there the one that ended it: that of a
    // neighbouring point is mostly the same.
    bool within(Vec2 point, f32 radius, u32& first) const;

    // Capsules that together contain every point within `radius` of anything
    // the search can evaluate, with a wide margin for rounding: the points
    // within `reach` of a chord of the curve. A point outside all of them is
    // never `within(point, radius)`. Without a chord no bound is known and
    // nothing may be skipped.
    struct Chord {
        double x = 0, y = 0;      // one end
        double toX = 0, toY = 0;  // the other
        double top = 0, bottom = 0; // the rows its capsule crosses
        double slope = 0, lean = 0; // see Cover::across
        bool level = false;
    };
    struct Stretch {
        double left = 0, right = 0;
    };
    struct Cover {
        std::array<Chord, 16> chords;
        std::size_t count = 0;
        double reach = 0;
        // The columns where row y, from `top` to `bottom`, crosses a capsule.
        Stretch across(const Chord& chord, double y) const;
    };
    Cover cover(f32 radius) const;

private:
    BezierKernel() = default;
    static BezierKernel create(std::array<Vec2,4> points, bool cubic);
    f32 nearestQuadratic(const Vec2& p, f32 enough, u32& first) const;
    f32 nearestCubic(const Vec2& p, f32 enough, u32& first) const;
    std::array<Vec2,4> points_{};
    std::array<Vec2,3> differences_{};
    std::array<Vec2,2> second_{};
    bool cubic_ = false;
    bool finite_ = false;
    bool point_ = false;
};

f32 distBezier(const Vec2& p, const Vec2& a, const Vec2& b, const Vec2& c);
f32 distBezier(const Vec2& p, const Vec2& a, const Vec2& b, const Vec2& c, const Vec2& d);

} // namespace iprop::math
