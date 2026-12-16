import Foundation
import CIprop

/// A named region of a host mesh: its triangles' places in the index buffer
/// and, six per triangle, the (u, v) of their corners on the region's canvas.
/// UV (0, 0) is the top-left corner and v grows downward.
public struct HostMeshRegion: Sendable, Equatable {
    public var name: String
    public var triangles: [UInt32]
    public var uvs: [Float]
    public init(name: String, triangles: [UInt32], uvs: [Float]) {
        self.name = name; self.triangles = triangles; self.uvs = uvs
    }
}

/// A host mesh: three vertex indices per triangle and one global (u, v) per
/// index, in index order, addressing the generated image.
public struct HostMesh: Sendable, Equatable {
    public var indices: [UInt32]
    public var uvs: [Float]
    public var regions: [HostMeshRegion]
    public init(indices: [UInt32], uvs: [Float], regions: [HostMeshRegion]) {
        self.indices = indices; self.uvs = uvs; self.regions = regions
    }
}

/// The regions a program paints through a host mesh and its regional draws,
/// in source order. A draw's width and height are zero when it takes the
/// image's size.
public struct MeshContract: Sendable, Equatable {
    public struct Region: Sendable, Equatable {
        public let name: String
        public let optional: Bool
    }
    public struct Draw: Sendable, Equatable {
        public let region: UInt32
        public let width, height: UInt32
    }
    public let regions: [Region]
    public let draws: [Draw]
}

func readMeshContract(_ program: OpaquePointer) throws -> MeshContract? {
    var contract = iprop_mesh_contract_ex()
    iprop_mesh_contract_ex_init(&contract, UInt32(MemoryLayout<iprop_mesh_contract_ex>.size))
    try checked { iprop_program_mesh_contract(program, &contract, $0) }
    guard contract.has_contract != 0 else { return nil }
    var regions: [MeshContract.Region] = []
    for index in 0..<contract.region_count {
        var region = iprop_mesh_region_info_ex()
        iprop_mesh_region_info_ex_init(&region, UInt32(MemoryLayout<iprop_mesh_region_info_ex>.size))
        try checked { iprop_program_mesh_region_get(program, index, &region, $0) }
        let name = region.name.byte_count > 0 && region.name.data != nil
            ? String(decoding: UnsafeRawBufferPointer(start: region.name.data, count: Int(region.name.byte_count)), as: UTF8.self)
            : ""
        regions.append(MeshContract.Region(name: name, optional: region.optional != 0))
    }
    var draws: [MeshContract.Draw] = []
    for index in 0..<contract.draw_count {
        var draw = iprop_mesh_draw_info_ex()
        iprop_mesh_draw_info_ex_init(&draw, UInt32(MemoryLayout<iprop_mesh_draw_info_ex>.size))
        try checked { iprop_program_mesh_draw_get(program, index, &draw, $0) }
        draws.append(MeshContract.Draw(region: draw.region_index, width: draw.width, height: draw.height))
    }
    return MeshContract(regions: regions, draws: draws)
}

/// Calls `body` with the C descriptor of `mesh`, or nil, whose buffers live
/// until `body` returns.
func withMeshDescriptor<T>(_ mesh: HostMesh?, _ body: (UnsafePointer<iprop_mesh_ex>?) throws -> T) throws -> T {
    guard let mesh else { return try body(nil) }
    guard mesh.uvs.count == 2 * mesh.indices.count, mesh.regions.allSatisfy({ $0.uvs.count == 6 * $0.triangles.count }) else {
        throw IpropError(status: 4, reason: 4000, stage: 3, byteOffset: 0, locationFlags: 0, offsetSpace: 0,
            functionIndex: 0, pc: 0, debugLine: 0,
            message: "A mesh needs two UVs per index and six per region triangle", messageTruncated: false)
    }
    let names = mesh.regions.map { Array($0.name.utf8) }
    let triangles = mesh.regions.map { region in
        region.triangles.indices.map { t -> iprop_mesh_triangle in
            let u = region.uvs[(6 * t)..<(6 * t + 6)].map { $0 }
            return iprop_mesh_triangle(triangle_index: region.triangles[t], local_uv: (u[0], u[1], u[2], u[3], u[4], u[5]))
        }
    }
    let nameStorage = names.map { bytes -> UnsafeMutablePointer<CChar> in
        let pointer = UnsafeMutablePointer<CChar>.allocate(capacity: max(bytes.count, 1))
        bytes.withUnsafeBufferPointer { source in
            source.withMemoryRebound(to: CChar.self) { pointer.update(from: $0.baseAddress!, count: bytes.count) }
        }
        return pointer
    }
    let triangleStorage = triangles.map { list -> UnsafeMutablePointer<iprop_mesh_triangle> in
        let pointer = UnsafeMutablePointer<iprop_mesh_triangle>.allocate(capacity: max(list.count, 1))
        pointer.initialize(from: list, count: list.count)
        return pointer
    }
    defer {
        nameStorage.forEach { $0.deallocate() }
        triangleStorage.forEach { $0.deallocate() }
    }
    let records = mesh.regions.indices.map { r in
        iprop_mesh_region(name: iprop_utf8_view(data: nameStorage[r], byte_count: UInt32(names[r].count)),
                          triangles: UnsafePointer(triangleStorage[r]), triangle_count: UInt64(triangles[r].count))
    }
    return try mesh.indices.withUnsafeBufferPointer { indices in
        try mesh.uvs.withUnsafeBufferPointer { uvs in
            try records.withUnsafeBufferPointer { regions in
                var descriptor = iprop_mesh_ex()
                iprop_mesh_ex_init(&descriptor, UInt32(MemoryLayout<iprop_mesh_ex>.size))
                descriptor.indices = indices.baseAddress
                descriptor.index_count = UInt64(indices.count)
                descriptor.global_uvs = uvs.baseAddress
                descriptor.regions = regions.baseAddress
                descriptor.region_count = UInt32(regions.count)
                return try withUnsafePointer(to: &descriptor) { try body($0) }
            }
        }
    }
}
