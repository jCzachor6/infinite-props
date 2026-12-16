#pragma once

#include "iprop/Canvas.hpp"
#include "iprop/Constants.hpp"
#include "iprop/ExecutionLimits.hpp"

#include <string>

namespace iprop {

// An image published beside the main one (spec/maps.md). The numeric values
// are the image kinds of a resource-export record and the host tags of the C
// API. A result lists its images in this order, so a normal map is always the
// first.
enum class AuxImageKind : u32 { Normal = 1, Roughness = 2, Metallic = 3, Ao = 4, Emission = 5, Transmission = 6, Subsurface = 7, Thickness = 8, Clearcoat = 9, ClearcoatRoughness = 10, Specular = 11, Anisotropy = 12 };
// What an image of a kind holds. Direction: the bytes of a direction layer
// painted onto the background. Value: one linear value in R, G and B, the red
// channel of a colour layer's composite. Colour: the composite's colour,
// encoded like the main image's.
enum class AuxImageHolds : u8 { Direction, Value, Colour };
struct AuxImageKindInfo {
    const char* name; // the source spelling: `output roughness name`
    Color background; // where the layer paints nothing: the value that changes nothing
    AuxImageHolds holds;
};
// Every kind, in kind order: a kind's row is kAuxImageKindInfo[kind - 1].
inline constexpr AuxImageKindInfo kAuxImageKindInfo[] = {
    {"normal", {128, 128, 255, 255}, AuxImageHolds::Direction},
    {"roughness", {255, 255, 255, 255}, AuxImageHolds::Value},
    {"metallic", {0, 0, 0, 255}, AuxImageHolds::Value},
    {"ao", {255, 255, 255, 255}, AuxImageHolds::Value},
    {"emission", {0, 0, 0, 255}, AuxImageHolds::Colour},
    {"transmission", {0, 0, 0, 255}, AuxImageHolds::Value},
    {"subsurface", {0, 0, 0, 255}, AuxImageHolds::Value},
    {"thickness", {255, 255, 255, 255}, AuxImageHolds::Value},
    {"clearcoat", {0, 0, 0, 255}, AuxImageHolds::Value},
    {"clearcoat_roughness", {255, 255, 255, 255}, AuxImageHolds::Value},
    {"specular", {255, 255, 255, 255}, AuxImageHolds::Value},
    {"anisotropy", {128, 128, 0, 255}, AuxImageHolds::Direction},
};
inline constexpr u32 kAuxImageKinds = static_cast<u32>(sizeof(kAuxImageKindInfo) / sizeof(kAuxImageKindInfo[0]));
// The row of a kind, or null for a value that names none.
constexpr const AuxImageKindInfo* auxImageKindInfo(u32 kind) {
    return kind >= 1 && kind <= kAuxImageKinds ? &kAuxImageKindInfo[kind - 1] : nullptr;
}
// A root output a regional draw paints over its region: a value or colour map.
// Normal and anisotropy maps hold directions the region's UV mapping would
// turn (spec format §37.2).
constexpr bool regionalMap(u32 owner, u32 image) {
    const AuxImageKindInfo* info = auxImageKindInfo(image);
    return owner == kRootParent && info && info->holds != AuxImageHolds::Direction;
}
// Whether a regional draw may write a mask or layer output: a part's own, or
// a regional map of the root.
constexpr bool regionalDrawWrites(u32 owner, u32 image) {
    return owner != kRootParent || regionalMap(owner, image);
}
// The source spelling of a kind, or null.
constexpr const char* auxImageKindName(u32 kind) {
    const AuxImageKindInfo* info = auxImageKindInfo(kind);
    return info ? info->name : nullptr;
}
enum class AuxImageSource : u32 { Authored = 1, Derived = 2 };
struct AuxImage {
    AuxImageKind kind = AuxImageKind::Normal;
    AuxImageSource source = AuxImageSource::Authored;
    std::string name;
    // Tight top-left RGBA8 with the root canvas's dimensions and alpha 255 in
    // every pixel. A normal image holds direction bytes; a scalar material
    // map one linear value in R, G and B; emission a colour encoded like the
    // main image's.
    Canvas image;
};

// Host request for a normal image derived from the finished image. A zero
// field selects its default, so a zeroed request is the recommended one.
struct DerivedNormalRequest {
    f32 depth = 0.f;    // height of full coverage, image pixels; default longer side / 16
    f32 rounding = 0.f; // Gaussian sigma, image pixels, at most 64; default longer side / 32
    f32 detail = 0.f;   // share of alpha-weighted brightness in the height, at most 1; default 0.5
};
inline constexpr f32 kDefaultDerivedNormalDetail = 0.5f;
// Whether every parameter is finite and in its documented range.
bool validDerivedNormalRequest(const DerivedNormalRequest& request) noexcept;
// The name of a derived normal image.
inline constexpr const char* kDerivedNormalName = "normal";

namespace detail {

// byte(v) of the direction encoding: floor(min(128 + 127.5*v, 255)) for
// v >= 0 and 255 - byte(-v) for v < 0.
u8 directionByte(double value);

// The derived normal image of a finished root image (spec normal maps v1.1,
// "Derived normal map"). Spends work only; throws Trap when its scratch
// would exceed 64 MiB.
Canvas deriveNormalImage(const Canvas& image, const DerivedNormalRequest& request, WorkMeter& work);

} // namespace detail
} // namespace iprop
