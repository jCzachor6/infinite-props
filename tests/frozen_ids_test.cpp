// The numbers compiled programs depend on. Add new IDs; never edit these pins.
#include <catch2/catch_test_macros.hpp>
#include "iprop/Constants.hpp"
#include "iprop/Instruction.hpp"
#include "iprop/TypeDescriptor.hpp"
#include <string>
using namespace iprop;

TEST_CASE("pinned opcode numbers and mnemonics never change", "[frozen-ids]") {
    struct Pin { Opcode opcode; u8 number; const char* mnemonic; };
    const Pin pins[] = {
        {Opcode::Nop, 0x00, "nop"},
        {Opcode::Block, 0x01, "block"},
        {Opcode::Loop, 0x02, "loop"},
        {Opcode::If, 0x03, "if"},
        {Opcode::Else, 0x04, "else"},
        {Opcode::End, 0x05, "end"},
        {Opcode::Br, 0x06, "br"},
        {Opcode::BrIf, 0x07, "br_if"},
        {Opcode::Call, 0x08, "call"},
        {Opcode::Return, 0x09, "return"},
        {Opcode::ConstI32, 0x10, "const.i32"},
        {Opcode::ConstF32, 0x11, "const.f32"},
        {Opcode::ConstColor, 0x12, "const.color"},
        {Opcode::LocalGet, 0x13, "local.get"},
        {Opcode::LocalSet, 0x14, "local.set"},
        {Opcode::LocalTee, 0x15, "local.tee"},
        {Opcode::Drop, 0x16, "drop"},
        {Opcode::Dup, 0x17, "dup"},
        {Opcode::I32Add, 0x20, "i32.add"},
        {Opcode::I32Sub, 0x21, "i32.sub"},
        {Opcode::I32Mul, 0x22, "i32.mul"},
        {Opcode::I32DivS, 0x23, "i32.div_s"},
        {Opcode::I32DivU, 0x24, "i32.div_u"},
        {Opcode::I32RemS, 0x25, "i32.rem_s"},
        {Opcode::I32RemU, 0x26, "i32.rem_u"},
        {Opcode::I32And, 0x27, "i32.and"},
        {Opcode::I32Or, 0x28, "i32.or"},
        {Opcode::I32Xor, 0x29, "i32.xor"},
        {Opcode::I32Shl, 0x2A, "i32.shl"},
        {Opcode::I32ShrS, 0x2B, "i32.shr_s"},
        {Opcode::I32ShrU, 0x2C, "i32.shr_u"},
        {Opcode::I32Neg, 0x2D, "i32.neg"},
        {Opcode::I32Not, 0x2E, "i32.not"},
        {Opcode::I32Eq, 0x30, "i32.eq"},
        {Opcode::I32Ne, 0x31, "i32.ne"},
        {Opcode::I32LtS, 0x32, "i32.lt_s"},
        {Opcode::I32LtU, 0x33, "i32.lt_u"},
        {Opcode::I32GtS, 0x34, "i32.gt_s"},
        {Opcode::I32GtU, 0x35, "i32.gt_u"},
        {Opcode::I32LeS, 0x36, "i32.le_s"},
        {Opcode::I32LeU, 0x37, "i32.le_u"},
        {Opcode::I32GeS, 0x38, "i32.ge_s"},
        {Opcode::I32GeU, 0x39, "i32.ge_u"},
        {Opcode::F32Add, 0x40, "f32.add"},
        {Opcode::F32Sub, 0x41, "f32.sub"},
        {Opcode::F32Mul, 0x42, "f32.mul"},
        {Opcode::F32Div, 0x43, "f32.div"},
        {Opcode::F32Eq, 0x44, "f32.eq"},
        {Opcode::F32Ne, 0x45, "f32.ne"},
        {Opcode::F32Lt, 0x46, "f32.lt"},
        {Opcode::F32Gt, 0x47, "f32.gt"},
        {Opcode::F32Le, 0x48, "f32.le"},
        {Opcode::F32Ge, 0x49, "f32.ge"},
        {Opcode::F32Neg, 0x4A, "f32.neg"},
        {Opcode::F32Abs, 0x4B, "f32.abs"},
        {Opcode::F32Sqrt, 0x4C, "f32.sqrt"},
        {Opcode::I32ToF32, 0x4D, "i32.to.f32"},
        {Opcode::F32ToI32, 0x4E, "f32.to.i32"},
        {Opcode::F32Sin, 0x4F, "f32.sin"},
        {Opcode::ColorMix, 0x50, "color.mix"},
        {Opcode::ColorShade, 0x51, "color.shade"},
        {Opcode::ColorSetA, 0x52, "color.set.a"},
        {Opcode::F32Cos, 0x53, "f32.cos"},
        {Opcode::F32Floor, 0x54, "f32.floor"},
        {Opcode::F32Ceil, 0x55, "f32.ceil"},
        {Opcode::F32Min, 0x56, "f32.min"},
        {Opcode::F32Max, 0x57, "f32.max"},
        {Opcode::F32Pow, 0x58, "f32.pow"},
        {Opcode::F32Exp, 0x59, "f32.exp"},
        {Opcode::F32Atan2, 0x5A, "f32.atan2"},
        {Opcode::Vec2Make, 0x5B, "vec2.make"},
        {Opcode::Vec2Add, 0x5C, "vec2.add"},
        {Opcode::Vec2Sub, 0x5D, "vec2.sub"},
        {Opcode::Vec2Mul, 0x5E, "vec2.mul"},
        {Opcode::Vec2Div, 0x5F, "vec2.div"},
        {Opcode::StreamPush, 0x60, "stream.push"},
        {Opcode::StreamPop, 0x61, "stream.pop"},
        {Opcode::RngUnit, 0x62, "rng.unit"},
        {Opcode::RngRange, 0x63, "rng.range"},
        {Opcode::RngIndex, 0x64, "rng.index"},
        {Opcode::Hash, 0x65, "hash"},
        {Opcode::StreamState, 0x66, "stream.state"},
        {Opcode::Noise, 0x70, "noise"},
        {Opcode::Fault, 0x71, "fault"},
        {Opcode::Smooth, 0x72, "smooth"},
        {Opcode::Lerp, 0x73, "lerp"},
        {Opcode::Vec2Neg, 0x74, "vec2.neg"},
        {Opcode::Vec2Len, 0x75, "vec2.len"},
        {Opcode::Vec2Dot, 0x76, "vec2.dot"},
        {Opcode::Vec2Rot, 0x77, "vec2.rot"},
        {Opcode::Vec2X, 0x78, "vec2.x"},
        {Opcode::Vec2Y, 0x79, "vec2.y"},
        {Opcode::DistCircle, 0x7A, "dist.circle"},
        {Opcode::DistRect, 0x7B, "dist.rect"},
        {Opcode::DistRoundRect, 0x7C, "dist.roundrect"},
        {Opcode::DistLine, 0x7D, "dist.line"},
        {Opcode::DistBezier, 0x7E, "dist.bezier"},
        {Opcode::Fill, 0x7F, "fill"},
        {Opcode::Pixel, 0x80, "pixel"},
        {Opcode::Rect, 0x81, "rect"},
        {Opcode::Line, 0x82, "line"},
        {Opcode::Poly, 0x83, "poly"},
        {Opcode::Oval, 0x84, "oval"},
        {Opcode::Weather, 0x85, "weather"},
        {Opcode::Curve, 0x86, "curve"},
        {Opcode::CurveCubic, 0x87, "curve.cubic"},
        {Opcode::DistBezierCubic, 0x88, "dist.bezier.cubic"},
        {Opcode::NoiseGrad, 0x89, "noise.grad"},
        {Opcode::NoiseFbm, 0x8A, "noise.fbm"},
        {Opcode::NoiseCell, 0x8B, "noise.cell"},
        {Opcode::Warp, 0x8C, "warp"},
        {Opcode::CellJitter, 0x8D, "cell.jitter"},
        {Opcode::NoiseRidge, 0x8E, "noise.ridge"},
        {Opcode::Gain, 0x8F, "gain"},
        {Opcode::OutPoint, 0x90, "out.point"},
        {Opcode::OutRect, 0x91, "out.rect"},
        {Opcode::OutCircle, 0x92, "out.circle"},
        {Opcode::OutListPoint, 0x93, "out.list.point"},
        {Opcode::OutListRect, 0x94, "out.list.rect"},
        {Opcode::OutListCircle, 0x95, "out.list.circle"},
        {Opcode::PartGetPoint, 0x96, "part.get.point"},
        {Opcode::PartGetRect, 0x97, "part.get.rect"},
        {Opcode::PartGetCircle, 0x98, "part.get.circle"},
        {Opcode::Quintic, 0x99, "quintic"},
        {Opcode::ColorMul, 0x9A, "color.mul"},
        {Opcode::ColorScale, 0x9B, "color.scale"},
        {Opcode::ColorHsv, 0x9C, "color.hsv"},
        {Opcode::Dither, 0x9D, "dither"},
        {Opcode::Vec2Fold, 0x9E, "vec2.fold"},
        {Opcode::Vec2Polar, 0x9F, "vec2.polar"},
        {Opcode::Smoothstep, 0xA1, "smoothstep"},
        {Opcode::Remap, 0xA2, "remap"},
        {Opcode::Clamp, 0xA3, "clamp"},
        {Opcode::ColorR, 0xA4, "color.r"},
        {Opcode::ColorG, 0xA5, "color.g"},
        {Opcode::ColorB, 0xA6, "color.b"},
        {Opcode::ColorA, 0xA7, "color.a"},
        {Opcode::RngInt, 0xA8, "rng.int"},
        {Opcode::RngFloat, 0xA9, "rng.float"},
        {Opcode::DistributionGaussian, 0xAA, "distribution.gaussian"},
        {Opcode::DistributionTriangular, 0xAB, "distribution.triangular"},
        {Opcode::DistributionBeta, 0xAC, "distribution.beta"},
        {Opcode::RngIntWith, 0xAD, "rng.int.with"},
        {Opcode::RngFloatWith, 0xAE, "rng.float.with"},
        {Opcode::ColorMixRgba, 0xAF, "color.mix.rgba"},
        {Opcode::Vec2Mix, 0xB0, "vec2.mix"},
        {Opcode::I32Min, 0xB1, "i32.min"},
        {Opcode::I32Max, 0xB2, "i32.max"},
        {Opcode::I32Clamp, 0xB3, "i32.clamp"},
        {Opcode::Vec2Normalize, 0xB4, "vec2.normalize"},
        {Opcode::ConstList, 0xB5, "const.list"},
        {Opcode::ListBegin, 0xB6, "list.begin"},
        {Opcode::ListAppend, 0xB7, "list.append"},
        {Opcode::ListEnd, 0xB8, "list.end"},
        {Opcode::ListGet, 0xB9, "list.get"},
        {Opcode::ListLen, 0xBA, "list.len"},
        {Opcode::PolyList, 0xBB, "poly.list"},
        {Opcode::SamplerValue, 0xBC, "sampler.value"},
        {Opcode::SamplerRange, 0xBD, "sampler.range"},
        {Opcode::SamplerWith, 0xBE, "sampler.with"},
        {Opcode::SamplerPick, 0xBF, "sampler.pick"},
        {Opcode::SamplerPickList, 0xC0, "sampler.pick.list"},
        {Opcode::ConstSampler, 0xC1, "const.sampler"},
        {Opcode::ConstDistribution, 0xC2, "const.distribution"},
        {Opcode::DistributionBegin, 0xC3, "distribution.begin"},
        {Opcode::DistributionAppend, 0xC4, "distribution.append"},
        {Opcode::DistributionEnd, 0xC5, "distribution.end"},
        {Opcode::LayerBegin, 0xC6, "layer.begin"},
        {Opcode::SurfacePaint, 0xC7, "surface.paint"},
        {Opcode::MaskFrom, 0xC8, "mask.from"},
        {Opcode::MaskUnion, 0xC9, "mask.union"},
        {Opcode::MaskIntersect, 0xCA, "mask.intersect"},
        {Opcode::MaskSubtract, 0xCB, "mask.subtract"},
        {Opcode::MaskInvert, 0xCC, "mask.invert"},
        {Opcode::MaskExpand, 0xCD, "mask.expand"},
        {Opcode::MaskShrink, 0xCE, "mask.shrink"},
        {Opcode::MaskOffset, 0xCF, "mask.offset"},
        {Opcode::SurfacePaintMask, 0xD0, "surface.paint.mask"},
        {Opcode::ClipBegin, 0xD1, "clip.begin"},
        {Opcode::OutMask, 0xD2, "out.mask"},
        {Opcode::OutLayer, 0xD3, "out.layer"},
        {Opcode::PartGetMask, 0xD4, "part.get.mask"},
        {Opcode::PartGetLayer, 0xD5, "part.get.layer"},
        {Opcode::ListDistinct, 0xD6, "list.distinct"},
        {Opcode::ListSort, 0xD7, "list.sort"},
        {Opcode::StepperValue, 0xD8, "stepper.value"},
        {Opcode::StepperRange, 0xD9, "stepper.range"},
        {Opcode::StepperWith, 0xDA, "stepper.with"},
        {Opcode::StepperPickList, 0xDB, "stepper.pick.list"},
        {Opcode::ConstStepper, 0xDC, "const.stepper"},
        {Opcode::LayerBlur, 0xDD, "layer.blur"},
        {Opcode::MaskBlur, 0xDE, "mask.blur"},
        {Opcode::PartDraw, 0xA0, "part.draw"},
    };
    for (const auto& pin : pins) {
        INFO(pin.mnemonic);
        CHECK(static_cast<u8>(pin.opcode) == pin.number);
        REQUIRE(opcodeMnemonic(pin.opcode));
        CHECK(std::string(opcodeMnemonic(pin.opcode)) == pin.mnemonic);
    }
}

TEST_CASE("surface.normal and seed.initial keep their numbers; eleven values stay unassigned", "[frozen-ids]") {
    CHECK(static_cast<u8>(Opcode::SurfaceNormal) == 0x6A);
    REQUIRE(opcodeMnemonic(Opcode::SurfaceNormal));
    CHECK(std::string(opcodeMnemonic(Opcode::SurfaceNormal)) == "surface.normal");
    CHECK(static_cast<u8>(Opcode::SeedInitial) == 0x6B);
    REQUIRE(opcodeMnemonic(Opcode::SeedInitial));
    CHECK(std::string(opcodeMnemonic(Opcode::SeedInitial)) == "seed.initial");
    // The opcode byte is nearly full: every later feature draws on these.
    int unassigned = 0;
    for (int value = 0; value < 256; ++value)
        if (opcodeMnemonic(static_cast<Opcode>(value)) == nullptr) ++unassigned;
    CHECK(unassigned == 11);
    for (const int value : {0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x2F, 0x6C, 0x6D, 0x6E, 0x6F}) {
        INFO(value);
        CHECK(opcodeMnemonic(static_cast<Opcode>(value)) == nullptr);
    }
}

TEST_CASE("the magic, header, section, input, output and type IDs never change", "[frozen-ids]") {
    CHECK(kMagic[0] == 0x49);
    CHECK(kMagic[1] == 0x50);
    CHECK(kMagic[2] == 0x52);
    CHECK(kMagic[3] == 0x50);
    CHECK(kHeaderSize == 20);
    CHECK(kFlagDebug == 1);
    CHECK(kFlagCompressed == 2);
    CHECK(static_cast<u32>(SectionId::Meta) == 1);
    CHECK(static_cast<u32>(SectionId::Const) == 2);
    CHECK(static_cast<u32>(SectionId::Code) == 3);
    CHECK(static_cast<u32>(SectionId::Debug) == 4);
    CHECK(static_cast<u32>(SectionId::Parts) == 5);
    CHECK(static_cast<u32>(SectionId::Types) == 6);
    CHECK(static_cast<u32>(SectionId::Collections) == 7);
    CHECK(static_cast<u32>(SectionId::Samplers) == 8);
    CHECK(static_cast<u32>(SectionId::Distributions) == 9);
    CHECK(static_cast<u32>(SectionId::ResourceExports) == 10);
    CHECK(static_cast<u32>(SectionId::Steppers) == 11);
    CHECK(static_cast<u32>(InputType::Color) == 0);
    CHECK(static_cast<u32>(InputType::F32) == 1);
    CHECK(static_cast<u32>(InputType::U32) == 2);
    CHECK(static_cast<u32>(OutputKind::Point) == 0);
    CHECK(static_cast<u32>(OutputKind::Rect) == 1);
    CHECK(static_cast<u32>(OutputKind::Circle) == 2);
    CHECK(static_cast<u8>(TypeDescriptor::Kind::I32) == 0);
    CHECK(static_cast<u8>(TypeDescriptor::Kind::F32) == 1);
    CHECK(static_cast<u8>(TypeDescriptor::Kind::Color) == 2);
    CHECK(static_cast<u8>(TypeDescriptor::Kind::Vec2) == 3);
    CHECK(static_cast<u8>(TypeDescriptor::Kind::Distribution) == 4);
    CHECK(static_cast<u8>(TypeDescriptor::Kind::List) == 5);
    CHECK(static_cast<u8>(TypeDescriptor::Kind::Rect) == 6);
    CHECK(static_cast<u8>(TypeDescriptor::Kind::Circle) == 7);
    CHECK(static_cast<u8>(TypeDescriptor::Kind::Void) == 8);
    CHECK(static_cast<u8>(TypeDescriptor::Kind::Builder) == 9);
    CHECK(static_cast<u8>(TypeDescriptor::Kind::Sampler) == 10);
    CHECK(static_cast<u8>(TypeDescriptor::Kind::PointBuilder) == 11);
    CHECK(static_cast<u8>(TypeDescriptor::Kind::Layer) == 12);
    CHECK(static_cast<u8>(TypeDescriptor::Kind::Mask) == 13);
    CHECK(static_cast<u8>(TypeDescriptor::Kind::Stepper) == 14);
}
