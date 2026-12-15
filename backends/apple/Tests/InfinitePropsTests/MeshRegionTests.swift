import XCTest
import InfiniteProps

/// HostMesh regions (spec format §37) on the shared binding-mesh fixture.
final class MeshRegionTests: XCTestCase {
    private var fixtures: URL {
        if let path = ProcessInfo.processInfo.environment["IPROP_FIXTURES"] {
            return URL(fileURLWithPath: path)
        }
        return URL(fileURLWithPath: #filePath).deletingLastPathComponent()
            .appendingPathComponent("../../../../build/binding-fixtures").standardized
    }
    private func program(_ name: String) throws -> Program { try Program(contentsOf: fixtures.appendingPathComponent(name)) }

    private let canvas: [Float] = [0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1]
    /// Two half-image quads: triangles 0-1 the left region, 2-3 the right one.
    private func hostMesh(rightFrom: Float = 0.5) -> HostMesh {
        let quad = { (x0: Float, x1: Float) -> [Float] in [x0, 0, x1, 0, x1, 1, x0, 0, x1, 1, x0, 1] }
        return HostMesh(indices: Array(0..<12), uvs: quad(0, 0.5) + quad(rightFrom, rightFrom + 0.5),
                    regions: [HostMeshRegion(name: "left", triangles: [0, 1], uvs: canvas),
                              HostMeshRegion(name: "right", triangles: [2, 3], uvs: canvas)])
    }

    func testTheContractListsRegionsAndDrawsInSourceOrder() throws {
        let contract = try XCTUnwrap(try program("binding-mesh.iprop").mesh)
        XCTAssertEqual(contract.regions.map(\.name), ["left", "right"])
        XCTAssertEqual(contract.regions.map(\.optional), [false, true])
        XCTAssertEqual(contract.draws.map { [$0.region, $0.width, $0.height] }, [[0, 0, 0], [1, 2, 2]])
        XCTAssertNil(try program("bindings.iprop").mesh)
    }

    func testEachRegionPaintsItsHalfOfTheImageAndTheMap() throws {
        let result = try program("binding-mesh.iprop").generate(seed: 3, mesh: hostMesh())
        let rough = try XCTUnwrap(result.image(.roughness))
        XCTAssertEqual([result.width, result.height], [8, 4])
        for y in 0..<4 {
            for x in 0..<8 {
                let at = (y * 8 + x) * 4
                XCTAssertEqual(Array(result.rgba[at..<at + 4]), x < 4 ? [255, 0, 0, 255] : [0, 255, 0, 255], "pixel \(x),\(y)")
                XCTAssertEqual(Array(rough.rgba[at..<at + 4]), x < 4 ? [0x40, 0x40, 0x40, 255] : [255, 255, 255, 255], "roughness \(x),\(y)")
            }
        }
    }

    func testMeshErrorsAreArgumentErrors() throws {
        let mesh = try program("binding-mesh.iprop")
        let cases: [(HostMesh?, String)] = [(nil, "mesh region 'left' is required but was not supplied"),
                                        (hostMesh(rightFrom: 0), "cover the same atlas texel"),
                                        (HostMesh(indices: [0, 1, 2], uvs: [0, 0], regions: []), "two UVs per index")]
        for (input, text) in cases {
            XCTAssertThrowsError(try mesh.generate(mesh: input)) { failure in
                let error = failure as? IpropError
                XCTAssertEqual(error?.status, 4)
                XCTAssertEqual(error?.stage, 3)
                XCTAssertTrue(error?.message.contains(text) ?? false, error?.message ?? "")
            }
        }
        XCTAssertThrowsError(try program("bindings.iprop").generate(mesh: hostMesh())) { failure in
            XCTAssertTrue((failure as? IpropError)?.message.contains("does not enable mesh_regions") ?? false)
        }
    }
}
