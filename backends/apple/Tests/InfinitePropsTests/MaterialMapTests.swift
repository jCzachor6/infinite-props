import XCTest
import CoreGraphics
import InfiniteProps

/// Material maps (spec/material-maps.md) against the CLI-rendered shared fixture.
final class MaterialMapTests: XCTestCase {
    private var fixtures: URL {
        if let path = ProcessInfo.processInfo.environment["IPROP_FIXTURES"] {
            return URL(fileURLWithPath: path)
        }
        return URL(fileURLWithPath: #filePath).deletingLastPathComponent()
            .appendingPathComponent("../../../../build/binding-fixtures").standardized
    }
    private func bytes(_ name: String) throws -> Data { try Data(contentsOf: fixtures.appendingPathComponent(name)) }

    /// Every image kind in tag order (its tag is its position + 1): the kind,
    /// its name, which names the CLI oracle, and its output in binding-maps.ips.
    private let maps: [(kind: ImageKind, name: String, output: String)] = [
        (.normal, "normal", "relief"),
        (.roughness, "roughness", "gloss"),
        (.metallic, "metallic", "metal"),
        (.ao, "ao", "shade"),
        (.emission, "emission", "glow"),
        (.transmission, "transmission", "pane"),
        (.subsurface, "subsurface", "flesh"),
        (.thickness, "thickness", "depth"),
        (.clearcoat, "clearcoat", "varnish"),
        (.clearcoatRoughness, "clearcoat_roughness", "sheen"),
        (.specular, "specular", "shine"),
        (.anisotropy, "anisotropy", "strands"),
    ]

    func testEveryMapMatchesTheCLIInKindOrder() throws {
        // The list covers every kind, in tag order.
        for (index, map) in maps.enumerated() {
            XCTAssertEqual(map.kind.rawValue, UInt32(index + 1))
        }
        XCTAssertNil(ImageKind(rawValue: UInt32(maps.count + 1)))
        let kinds: [ImageKind] = maps.map(\.kind)
        let outputs: [String] = maps.map(\.output)
        let program = try Program(contentsOf: fixtures.appendingPathComponent("binding-maps.iprop"))
        // Declared out of order in the source; listed by kind.
        let declared: [UInt32] = program.images.map(\.index)
        XCTAssertEqual(declared, Array(0..<UInt32(maps.count)))
        XCTAssertEqual(program.images.map(\.kind), kinds)
        XCTAssertEqual(program.images.map(\.name), outputs)
        let result = try program.generate(seed: 5)
        XCTAssertEqual(result.rgba, try bytes("binding-maps.rgba"))
        XCTAssertEqual(result.images.map(\.kind), kinds)
        XCTAssertEqual(result.images.map(\.name), outputs)
        XCTAssertEqual(result.normal, result.images.first)
        let opaque = [UInt8](repeating: 255, count: 32)
        for (index, map) in maps.enumerated() {
            let image: AuxiliaryImage = try XCTUnwrap(result.image(map.kind))
            let shape: [UInt32] = [image.index, image.width, image.height, UInt32(image.rowStride), image.alphaMode]
            XCTAssertEqual(shape, [UInt32(index), 8, 4, 32, 2])
            XCTAssertEqual(image.pixelFormat, result.pixelFormat)
            XCTAssertEqual(image.storageOrigin, result.storageOrigin)
            XCTAssertEqual(image.source, .authored)
            XCTAssertEqual(image.rgba, try bytes("binding-maps." + map.name + ".rgba"))
            let alpha: [UInt8] = stride(from: 3, to: image.rgba.count, by: 4).map { image.rgba[$0] }
            XCTAssertEqual(alpha, opaque)
        }
        // An emission map is a colour like the main image; the others are data.
        let glow: CGImage = try XCTUnwrap(result.image(.emission)).makeCGImage()
        let gloss: CGImage = try XCTUnwrap(result.image(.roughness)).makeCGImage()
        let glowSpace: String? = glow.colorSpace?.name as String?
        let glossSpace: String? = gloss.colorSpace?.name as String?
        XCTAssertEqual(glowSpace, CGColorSpace.sRGB as String)
        XCTAssertEqual(glossSpace, CGColorSpace.linearSRGB as String)
        // The seed moves one roughness pixel; the other images stay.
        let moved = try program.generate(seed: 6)
        for map in maps {
            let before: Data? = result.image(map.kind)?.rgba
            let after: Data? = moved.image(map.kind)?.rgba
            if map.kind == .roughness { XCTAssertNotEqual(after, before) } else { XCTAssertEqual(after, before) }
        }
        // An authored normal map wins over a derive request; the maps stay.
        XCTAssertEqual(try program.generate(seed: 5, deriveNormal: DerivedNormal()).images, result.images)
    }

    func testAProgramWithoutMapsPublishesNone() throws {
        let program = try Program(contentsOf: fixtures.appendingPathComponent("bindings.iprop"))
        XCTAssertEqual(program.images, [])
        let result = try program.generate(seed: 5)
        XCTAssertEqual(result.images, [])
        for map in maps { XCTAssertNil(result.image(map.kind)) }
    }
}
