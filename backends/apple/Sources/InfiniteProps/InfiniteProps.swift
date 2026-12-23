import Foundation
import CIprop

public struct RGBA8: Sendable, Equatable {
    public let r, g, b, a: UInt8
    public init(_ r: UInt8, _ g: UInt8, _ b: UInt8, _ a: UInt8 = 255) {
        self.r = r; self.g = g; self.b = b; self.a = a
    }
}

/// Integers retain their 32-bit representation. The binary schema reports
/// both source i32 and u32 declarations as uint32; it cannot infer signedness.
public enum InputValue: Sendable, Equatable {
    case color(RGBA8), float(Float), uint(UInt32), int(Int32)
}

/// The array API can address distinct UTF-8 names that Swift Dictionary
/// considers canonically equivalent Unicode strings.
public struct InputOverride: Sendable {
    public let name: String
    public let value: InputValue
    public init(_ name: String, _ value: InputValue) { self.name = name; self.value = value }
}

public struct Input: Sendable {
    public let index: UInt32
    public let name: String
    public let defaultValue: InputValue
}

public struct Metadata: Sendable {
    public let width, height: UInt32
    public let originX, originY: Float
    public let emissionColor: RGBA8?
    public let emissionOffsetX, emissionOffsetY, emissionRadius: Float
    public let containerFlags: UInt32
}

public struct Statistics: Sendable {
    public let imageByteCount, outputElementCount: UInt64
}

/// One-way native cancellation, independent of a Program's generation lock.
public final class CancellationToken: @unchecked Sendable {
    let handle: OpaquePointer
    public init() throws {
        try requireRuntime()
        var pointer: OpaquePointer?
        try checked { iprop_cancellation_create(&pointer, $0) }
        guard let pointer else { preconditionFailure("C API returned a null cancellation token") }
        handle = pointer
    }
    deinit { iprop_cancellation_free(handle) }
    public func cancel() { iprop_cancellation_cancel(handle) }
    public var isCancelled: Bool { iprop_cancellation_is_cancelled(handle) != 0 }
}

/// Only cancellation stops a running generation.
public struct ExecutionLimits: Sendable {
    public var cancellation: CancellationToken?
    public init(cancellation: CancellationToken? = nil) { self.cancellation = cancellation }
}

public enum OutputKind: UInt32, Sendable { case point = 0, rect = 1, circle = 2, part = 3 }

/// Packed x/y, x/y/w/h or x/y/radius values, in declaration order. An unset
/// singular or empty list remains present. Names include any embedded NUL.
public struct Output: Sendable {
    public let index, owner: UInt32
    public let name: String
    public let kind: OutputKind
    public let isList: Bool
    public let count: UInt32
    public let values: [Float]
    public let parts: [PartSnapshot]
}

/// What an auxiliary image holds: a normal map or a material map.
public enum ImageKind: UInt32, Sendable { case normal = 1, roughness = 2, metallic = 3, ao = 4, emission = 5, transmission = 6, subsurface = 7, thickness = 8, clearcoat = 9, clearcoatRoughness = 10, specular = 11, anisotropy = 12 }
public enum ImageSource: UInt32, Sendable { case authored = 1, derived = 2 }

/// An auxiliary image a program can publish: an image output of its root.
public struct DeclaredImage: Sendable, Equatable {
    public let index: UInt32
    public let kind: ImageKind
    public let name: String
}

/// Asks for a normal map derived from the finished image when the program
/// publishes none. `depth` is the height of full coverage and `rounding` a
/// Gaussian sigma, both in image pixels; `detail` is the share of brightness
/// in the height (0...1). Zero selects each default: the longer side / 16,
/// the longer side / 32 and 0.5.
public struct DerivedNormal: Sendable, Equatable {
    public var depth, rounding, detail: Float
    public init(depth: Float = 0, rounding: Float = 0, detail: Float = 0) {
        self.depth = depth; self.rounding = rounding; self.detail = detail
    }
}

/// An image published beside the main one, owned by its result. A normal map
/// stores one direction per pixel: R is x rightward, G is y upward and B is z
/// toward the viewer, each byte b decoding as b / 127.5 - 1. Roughness,
/// metallic and AO maps hold one value in R, G and B (255 is fully rough,
/// metal, unoccluded). These are linear data, not colour; an emission map
/// holds the colour of the glow, encoded like the main image (sRGB). Alpha is
/// 255 everywhere (alphaMode == 2): use the main image's alpha for coverage.
public struct AuxiliaryImage: Sendable, Equatable {
    public let index: UInt32
    public let kind: ImageKind
    public let source: ImageSource
    public let name: String
    public let width, height: UInt32
    public let rowStride: UInt64
    public let pixelFormat, alphaMode, storageOrigin: UInt32
    public let rgba: Data
}

public struct GeneratedImage: Sendable {
    public let width, height: UInt32
    public let rowStride: UInt64
    public let pixelFormat, alphaMode, storageOrigin: UInt32
    /// Exact RGBA8 bytes in top-to-bottom row order. alphaMode == 1 is the
    /// runtime's legacy destination compositor, not standard straight alpha.
    public let rgba: Data
    public let outputs: [Output]
    public let statistics: Statistics
    public let resources: [ResultResource]
    /// Images published beside the main one, in result order.
    public let images: [AuxiliaryImage]
    /// The normal map published with this image, authored or derived.
    public var normal: AuxiliaryImage? { image(.normal) }
    /// The auxiliary image of a kind published with this image, if any.
    public func image(_ kind: ImageKind) -> AuxiliaryImage? { images.first { $0.kind == kind } }
    public func resource(_ id: UInt32) -> ResultResource? {
        id > 0 && Int(id) <= resources.count ? resources[Int(id) - 1] : nil
    }
    public func output(named name: String, owner: UInt32 = 0) -> Output? {
        outputs.first { $0.owner == owner && $0.name.utf8.elementsEqual(name.utf8) }
    }
}

public struct IpropError: Error, Sendable, CustomStringConvertible {
    public let status, reason, stage: UInt32
    public let byteOffset: UInt64
    public let locationFlags, offsetSpace, functionIndex, pc, debugLine: UInt32
    public let message: String
    public let messageTruncated: Bool
    public var description: String { "\(message) (status \(status), reason \(reason), stage \(stage))" }
}

func checked(_ body: (UnsafeMutablePointer<iprop_error_ex>) -> UInt32) throws {
    var error = iprop_error_ex()
    iprop_error_ex_init(&error, UInt32(MemoryLayout<iprop_error_ex>.size))
    var buffer = [CChar](repeating: 0, count: 8192)
    try buffer.withUnsafeMutableBufferPointer { bytes in
        error.message_buffer = bytes.baseAddress
        error.message_capacity = UInt32(bytes.count)
        let status = body(&error)
        if status != 0 {
            throw IpropError(status: status, reason: error.reason, stage: error.stage,
                byteOffset: error.byte_offset, locationFlags: error.location_flags,
                offsetSpace: error.offset_space, functionIndex: error.function_index,
                pc: error.pc, debugLine: error.debug_line,
                message: String(cString: bytes.baseAddress!), messageTruncated: error.message_truncated != 0)
        }
    }
}

private func string(_ view: iprop_utf8_view) -> String {
    guard view.byte_count > 0, let pointer = view.data else { return "" }
    return String(decoding: UnsafeRawBufferPointer(start: pointer, count: Int(view.byte_count)), as: UTF8.self)
}

private func requireRuntime() throws {
    var library = iprop_library_info_ex()
    iprop_library_info_ex_init(&library, UInt32(MemoryLayout<iprop_library_info_ex>.size))
    try checked { iprop_library_query_ex(&library, $0) }
    // Bits 18-22: part outputs, result resources, execution limits
    // (cancellation), auxiliary images and the derived normal image; bits 24
    // and 25: mesh regions and programs that threads may share.
    guard library.api_major == 0, library.api_minor >= 10,
          library.abi_major == 0, library.abi_minor == 6,
          library.capabilities & (UInt64(31) << 18) == UInt64(31) << 18,
          library.capabilities & (UInt64(3) << 24) == UInt64(3) << 24 else {
        throw IpropError(status: 4, reason: 4000, stage: 0, byteOffset: 0,
            locationFlags: 0, offsetSpace: 0, functionIndex: 0, pc: 0, debugLine: 0,
            message: "InfiniteProps requires C API 0.10 / ABI 0.6 with typed results, cancellation, auxiliary images, mesh regions and shared programs", messageTruncated: false)
    }
}

/// Owns a validated program. A program never changes, so threads may generate
/// from one instance at the same time. close() ends it for new calls; the last
/// generation still running releases it. Results own their copies.
public final class Program: @unchecked Sendable {
    // Guards the handle and the count of generations using it, never a C call
    // that generates.
    private let lock = NSLock()
    private var handle: OpaquePointer?
    private var running = 0
    private var closed = false
    public let metadata: Metadata
    public let inputs: [Input]
    /// The auxiliary images this program can publish; empty for most programs.
    public let images: [DeclaredImage]
    /// The regions this program paints through a host mesh, or nil when it
    /// does not enable `mesh_regions`.
    public let mesh: MeshContract?

    public convenience init(contentsOf url: URL) throws { try self.init(bytes: Data(contentsOf: url)) }

    public init(bytes: Data) throws {
        try requireRuntime()
        var loaded: OpaquePointer?
        // Empty input still supplies a non-null pointer so it is a format error.
        let storage = bytes.isEmpty ? Data([0]) : bytes
        try storage.withUnsafeBytes { data in
            try checked { iprop_program_load_ex(data.bindMemory(to: UInt8.self).baseAddress,
                                                UInt64(bytes.count), &loaded, $0) }
        }
        guard let loaded else { preconditionFailure("C API returned a null program on success") }
        do {
            var meta = iprop_program_info_ex()
            iprop_program_info_ex_init(&meta, UInt32(MemoryLayout<iprop_program_info_ex>.size))
            try checked { iprop_program_query(loaded, &meta, $0) }
            metadata = Metadata(width: meta.size_x, height: meta.size_y,
                originX: meta.origin_x, originY: meta.origin_y,
                emissionColor: meta.has_emission == 0 ? nil : RGBA8(meta.emission_color.r,
                    meta.emission_color.g, meta.emission_color.b, meta.emission_color.a),
                emissionOffsetX: meta.emission_offset_x, emissionOffsetY: meta.emission_offset_y,
                emissionRadius: meta.emission_radius, containerFlags: meta.container_flags)
            var count: UInt32 = 0
            try checked { iprop_program_input_count(loaded, &count, $0) }
            var declarations: [Input] = []
            for index in 0..<count {
                var input = iprop_input_info_ex()
                iprop_input_info_ex_init(&input, UInt32(MemoryLayout<iprop_input_info_ex>.size))
                try checked { iprop_program_input_get(loaded, index, &input, $0) }
                let value: InputValue
                switch input.type {
                case 0:
                    let c = input.color_default
                    value = .color(RGBA8(c.r, c.g, c.b, c.a))
                case 1: value = .float(input.f32_default)
                default: value = .uint(input.u32_default)
                }
                declarations.append(Input(index: input.input_index, name: string(input.name), defaultValue: value))
            }
            inputs = declarations
            try checked { iprop_program_aux_image_count(loaded, &count, $0) }
            var declared: [DeclaredImage] = []
            for index in 0..<count {
                var info = iprop_aux_image_info_ex()
                iprop_aux_image_info_ex_init(&info, UInt32(MemoryLayout<iprop_aux_image_info_ex>.size))
                try checked { iprop_program_aux_image_get(loaded, index, &info, $0) }
                // A kind this package does not know is skipped, not an error.
                guard let kind = ImageKind(rawValue: info.kind) else { continue }
                declared.append(DeclaredImage(index: info.image_index, kind: kind, name: string(info.name)))
            }
            images = declared
            mesh = try readMeshContract(loaded)
            handle = loaded
        } catch { iprop_program_free(loaded); throw error }
    }

    deinit { close() }
    public func close() {
        lock.lock(); defer { lock.unlock() }
        closed = true
        releaseIfUnused()
    }
    private func releaseIfUnused() {
        guard closed, running == 0, let handle else { return }
        iprop_program_free(handle)
        self.handle = nil
    }
    // Calls `body` with a handle that stays valid until it returns, whoever
    // closes the program meanwhile; nil once the program is closed.
    private func withHandle<Value>(_ body: (OpaquePointer?) throws -> Value) rethrows -> Value {
        lock.lock()
        let program = closed ? nil : handle
        running += 1
        lock.unlock()
        defer {
            lock.lock()
            running -= 1
            releaseIfUnused()
            lock.unlock()
        }
        return try body(program)
    }

    /// `deriveNormal` asks the runtime for a normal map when the program
    /// publishes none of its own; an authored one always wins. `mesh` paints
    /// the regions of a program whose `mesh` contract is not nil.
    public func generate(seed: UInt32 = 0, width: UInt32 = 0, height: UInt32 = 0,
                         inputs: [String: InputValue] = [:], limits: ExecutionLimits = ExecutionLimits(),
                         deriveNormal: DerivedNormal? = nil, mesh: HostMesh? = nil) throws -> GeneratedImage {
        try generate(seed: seed, width: width, height: height,
                     overrides: inputs.map { InputOverride($0.key, $0.value) }, limits: limits, deriveNormal: deriveNormal,
                     mesh: mesh)
    }

    public func generate(seed: UInt32 = 0, width: UInt32 = 0, height: UInt32 = 0,
                         overrides: [InputOverride], limits: ExecutionLimits = ExecutionLimits(),
                         deriveNormal: DerivedNormal? = nil, mesh: HostMesh? = nil) throws -> GeneratedImage {
        try withHandle {
            try generate($0, seed: seed, width: width, height: height, overrides: overrides, limits: limits,
                         deriveNormal: deriveNormal, mesh: mesh)
        }
    }

    private func generate(_ handle: OpaquePointer?, seed: UInt32, width: UInt32, height: UInt32,
                          overrides: [InputOverride], limits: ExecutionLimits, deriveNormal: DerivedNormal?,
                          mesh: HostMesh?) throws -> GeneratedImage {
        // Passing nil follows the checked API's structured invalid-handle path.
        var parameters: OpaquePointer?
        try checked { iprop_parameters_create(handle, &parameters, $0) }
        defer { iprop_parameters_free(parameters) }
        var seen = Set<Data>()
        for override in overrides {
            let bytes = Array(override.name.utf8)
            guard bytes.count <= UInt32.max, seen.insert(Data(bytes)).inserted else {
                throw IpropError(status: 4, reason: bytes.count > UInt32.max ? 4000 : 4006,
                    stage: 3, byteOffset: 0, locationFlags: 0, offsetSpace: 0,
                    functionIndex: 0, pc: 0, debugLine: 0,
                    message: "Invalid or duplicate input name", messageTruncated: false)
            }
            try bytes.withUnsafeBytes { data in
                let view = iprop_utf8_view(data: data.baseAddress?.assumingMemoryBound(to: CChar.self),
                                           byte_count: UInt32(bytes.count))
                try checked { error in
                    switch override.value {
                    case .float(let f): return iprop_parameters_set_f32_named(parameters, view, f, error)
                    case .uint(let u): return iprop_parameters_set_u32_named(parameters, view, u, error)
                    case .int(let i): return iprop_parameters_set_i32_named(parameters, view, i, error)
                    case .color(let c):
                        return iprop_parameters_set_color_named(parameters, view,
                            iprop_color_rgba8(r: c.r, g: c.g, b: c.b, a: c.a), error)
                    }
                }
            }
        }
        var options = iprop_generate_options_ex()
        iprop_generate_options_ex_init(&options, UInt32(MemoryLayout<iprop_generate_options_ex>.size))
        options.flags = 1 // IPROP_GENERATE_PART_OUTPUTS (UINT32_C macros are not imported by Swift).
        options.seed = seed; options.size_x = width; options.size_y = height
        var control = iprop_execution_limits_ex()
        iprop_execution_limits_ex_init(&control, UInt32(MemoryLayout<iprop_execution_limits_ex>.size))
        control.cancellation = limits.cancellation?.handle
        var request = iprop_derived_normal_ex()
        iprop_derived_normal_ex_init(&request, UInt32(MemoryLayout<iprop_derived_normal_ex>.size))
        if let deriveNormal {
            request.depth = deriveNormal.depth; request.rounding = deriveNormal.rounding; request.detail = deriveNormal.detail
        }
        var result: OpaquePointer?
        try withExtendedLifetime(limits.cancellation) {
            try withMeshDescriptor(mesh) { descriptor in
                try checked { error in
                    // Nil requests behave exactly as iprop_generate_controlled.
                    deriveNormal == nil
                        ? iprop_generate_mesh(handle, &options, parameters, &control, nil, descriptor, &result, error)
                        : iprop_generate_mesh(handle, &options, parameters, &control, &request, descriptor, &result, error)
                }
            }
        }
        defer { iprop_result_free(result) }
        var image = iprop_image_view_ex()
        iprop_image_view_ex_init(&image, UInt32(MemoryLayout<iprop_image_view_ex>.size))
        try checked { iprop_result_query_image(result, &image, $0) }
        var stats = iprop_result_stats_ex()
        iprop_result_stats_ex_init(&stats, UInt32(MemoryLayout<iprop_result_stats_ex>.size))
        try checked { iprop_result_query_stats(result, &stats, $0) }
        var count: UInt32 = 0
        try checked { iprop_result_output_count(result, &count, $0) }
        var outputs: [Output] = []
        for index in 0..<count {
            var slot = iprop_output_slot_ex()
            iprop_output_slot_ex_init(&slot, UInt32(MemoryLayout<iprop_output_slot_ex>.size))
            try checked { iprop_result_output_slot(result, index, &slot, $0) }
            var values: [Float] = []
            var parts: [PartSnapshot] = []
            if slot.kind == OutputKind.part.rawValue {
                parts = try readPartSnapshots(result, index, slot.element_count)
            } else {
                var old = iprop_result_output_view_ex()
                iprop_result_output_view_ex_init(&old, UInt32(MemoryLayout<iprop_result_output_view_ex>.size))
                try checked { iprop_result_output_get(result, index, &old, $0) }
                if old.element_count != 0 {
                    values = Array(UnsafeBufferPointer(start: old.values, count: Int(old.element_count) * Int(old.stride_floats)))
                }
            }
            outputs.append(Output(index: slot.output_index, owner: slot.owner, name: string(slot.name),
                kind: OutputKind(rawValue: slot.kind)!, isList: slot.is_list != 0,
                count: slot.element_count, values: values, parts: parts))
        }
        return GeneratedImage(width: image.width, height: image.height, rowStride: image.row_stride,
            pixelFormat: image.pixel_format, alphaMode: image.alpha_mode, storageOrigin: image.origin,
            rgba: Data(bytes: image.pixels!, count: Int(image.byte_count)), outputs: outputs,
            statistics: Statistics(imageByteCount: stats.image_byte_count,
                outputElementCount: stats.output_element_count),
            resources: try readPartResources(result), images: try readAuxiliaryImages(result))
    }
}

/// Owned copies of every auxiliary image of a result, in result order.
private func readAuxiliaryImages(_ result: OpaquePointer?) throws -> [AuxiliaryImage] {
    var count: UInt32 = 0
    try checked { iprop_result_aux_image_count(result, &count, $0) }
    var images: [AuxiliaryImage] = []
    for index in 0..<count {
        var view = iprop_aux_image_view_ex()
        iprop_aux_image_view_ex_init(&view, UInt32(MemoryLayout<iprop_aux_image_view_ex>.size))
        try checked { iprop_result_aux_image_get(result, index, &view, $0) }
        // A kind or source this package does not know is skipped, not an error.
        guard let kind = ImageKind(rawValue: view.kind), let source = ImageSource(rawValue: view.source) else { continue }
        let rgba = view.byte_count == 0 ? Data() : Data(bytes: view.pixels!, count: Int(view.byte_count))
        images.append(AuxiliaryImage(index: view.image_index, kind: kind, source: source, name: string(view.name),
            width: view.width, height: view.height, rowStride: view.row_stride, pixelFormat: view.pixel_format,
            alphaMode: view.alpha_mode, storageOrigin: view.origin, rgba: rgba))
    }
    return images
}
