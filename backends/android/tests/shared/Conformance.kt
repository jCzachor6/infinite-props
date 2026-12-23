package dev.infiniteprops.tests

import dev.infiniteprops.*
import java.util.concurrent.Callable
import java.util.concurrent.Executors

fun verifyBindings(load: (String) -> ByteArray) {
    val program = Program(load("bindings.iprop"))
    check(program.metadata.width == 8u && program.metadata.height == 4u && program.metadata.originX == 2f)
    check(program.inputs.map { it.name } == listOf("tint", "amount", "offset"))
    val inputs = mapOf("tint" to InputValue.RGBA(Color(18, 52, 86)),
        "amount" to InputValue.F32(Float.fromBits(Int.MIN_VALUE)), "offset" to InputValue.I32(-7))
    val image = program.generate(UInt.MAX_VALUE, inputs)
    check(image.rgba.contentEquals(load("bindings.rgba"))) { "CLI RGBA oracle mismatch" }
    check(image.output("anchor")!!.values.map { it.toRawBits().toUInt() } == listOf(0x80000000u, 0xc0e00000u))
    check(image.output("marks")!!.count == 2u && image.output("unset")!!.count == 0u)
    check(image.statistics.imageByteCount == 128uL)
    check(!program.generate().rgba.contentEquals(image.rgba))
    check(program.generate(width = 16u, height = 8u).rgba.size == 512)
    for ((name, value, reason) in listOf(Triple("missing", InputValue.U32(0u), 4005), Triple("tint", InputValue.F32(1f), 4004))) {
        try { program.generate(inputs = mapOf(name to value)); error("Expected structured error") }
        catch (e: IpropException) { check(e.reason == reason && e.stage == 3) }
    }
    val expected = program.generate(17u).rgba
    val executor = Executors.newFixedThreadPool(4)
    try {
        val jobs = (0 until 20).map { executor.submit(Callable { check(program.generate(17u).rgba.contentEquals(expected)) }) }
        jobs.forEach { it.get() }
        val running = (0 until 4).map { executor.submit(Callable {
            try { while (true) check(program.generate(17u).rgba.contentEquals(expected)) { "Image of a running generation" } }
            catch (e: IllegalStateException) { check(e.message == "Program is closed") { e.message!! } }
        }) }
        Thread.sleep(10); program.close()
        running.forEach { it.get() }
    } finally { executor.shutdown() }
    program.close()
    check(image.rgba.size == 128 && image.output("box")!!.values.size == 4)
    try { program.generate(); error("Expected closed program") } catch (e: IllegalStateException) { check(e.message == "Program is closed") }
    try { Program(byteArrayOf()).close(); error("Expected format error") } catch (e: IpropException) { check(e.status == 2) }
    Program(load("backend-raw-values.iprop")).use { raw ->
        val result = raw.generate()
        check(result.outputs.map { it.owner } == listOf(0u, 0u, 0u, 2u, 2u, 2u))
        check(result.outputs.take(3).map { it.name } == listOf("pł\u0000suffix", "", "\u0000c\u0000\u0000"))
        check(result.outputs.take(3).flatMap { it.values.toList() }.map { it.toRawBits().toUInt() } ==
            listOf(0x80000000u, 1u, 0x7fc12345u, 0xff800000u, 0x7f800000u, 0xffc12345u, 0x80000001u, 0x3f800000u, 0x80000000u))
        check(result.outputs.drop(3).all { it.count == 0u })
    }
    Program(load("binding-unicode.iprop")).use { names ->
        check(names.inputs[0].name == "pł\u0000suffix")
        check(names.generate(inputs = mapOf("pł\u0000suffix" to InputValue.RGBA(Color(18, 52, 86)))).rgba.contentEquals(byteArrayOf(18, 52, 86, -1)))
        check(names.generate(inputs = mapOf("é" to InputValue.F32(1f), "e\u0301" to InputValue.F32(2f))).output("anchor")!!.values.contentEquals(floatArrayOf(1f, 2f)))
        try { names.generate(inputs = mapOf("pł\u0000suffix\u0000extra" to InputValue.RGBA(Color(0, 0, 0)))); error("Expected unknown name") }
        catch (e: IpropException) { check(e.reason == 4005) }
    }
    Program(load("binding-trap.iprop")).use { trap ->
        try { trap.generate(); error("Expected runtime trap") }
        catch (e: IpropException) { check(e.status == 3 && e.reason == 3008 && e.stage == 4 && (e.locationFlags and 8) != 0 && e.debugLine > 0) }
        check(trap.generate(inputs = mapOf("divisor" to InputValue.I32(1))).output("value")!!.values.contentEquals(floatArrayOf(1f, 0f)))
    }
    Program(load("execution-slow.iprop")).use { slow ->
        val token = CancellationToken()
        check(!token.isCancelled)
        val thread = Thread { Thread.sleep(10); token.cancel(); token.close() }
        thread.start()
        try {
            try { slow.generate(width = 3u, height = 3u, limits = ExecutionLimits(cancellation = token)); error("Cancellation was ignored") }
            catch (failure: IpropException) { check(failure.reason == 3016 && failure.stage == 4 && (failure.locationFlags and 4) != 0) }
        } finally { thread.join(); token.close() }
        try { token.cancel(); error("Closed token accepted") } catch (e: IllegalStateException) { check(e.message == "Cancellation token is closed") }
        CancellationToken().use { cancelled ->
            cancelled.cancel(); check(cancelled.isCancelled)
            repeat(32) {
                try { slow.generate(limits = ExecutionLimits(cancellation = cancelled)); error("Pre-cancel ignored") }
                catch (failure: IpropException) { check(failure.reason == 3016) }
            }
        }
        check(slow.generate(inputs = mapOf("enabled" to InputValue.I32(0))).width == 1u)
    }
    println("Kotlin/JNI cancellation: PASS active cancellation, deferred token close and recovery")
    verifyNormalMaps(load)
    verifyMaterialMaps(load)
    verifyMeshRegions(load)

}

/** Every image kind in tag order (its C tag is its position + 1): the kind,
 * its name, which names the CLI oracle, and its output in binding-maps.ips. */
private val imageKinds = listOf(
    Triple(ImageKind.NORMAL, "normal", "relief"),
    Triple(ImageKind.ROUGHNESS, "roughness", "gloss"),
    Triple(ImageKind.METALLIC, "metallic", "metal"),
    Triple(ImageKind.AO, "ao", "shade"),
    Triple(ImageKind.EMISSION, "emission", "glow"),
    Triple(ImageKind.TRANSMISSION, "transmission", "pane"),
    Triple(ImageKind.SUBSURFACE, "subsurface", "flesh"),
    Triple(ImageKind.THICKNESS, "thickness", "depth"),
    Triple(ImageKind.CLEARCOAT, "clearcoat", "varnish"),
    Triple(ImageKind.CLEARCOAT_ROUGHNESS, "clearcoat_roughness", "sheen"),
    Triple(ImageKind.SPECULAR, "specular", "shine"),
    Triple(ImageKind.ANISOTROPY, "anisotropy", "strands"))

/** Material maps (spec/maps.md) against the CLI-rendered shared fixture. */
fun verifyMaterialMaps(load: (String) -> ByteArray) {
    val kinds = imageKinds.map { it.first }
    // The list covers every kind, in tag order.
    check(kinds == ImageKind.entries) { "imageKinds must list every ImageKind in order" }
    Program(load("binding-maps.iprop")).use { program ->
        // Declared out of order in the source; listed by kind.
        check(program.images == imageKinds.mapIndexed { i, (kind, _, output) -> DeclaredImage(i.toUInt(), kind, output) })
        val result = program.generate(5u)
        check(result.rgba.contentEquals(load("binding-maps.rgba"))) { "CLI RGBA oracle mismatch with material maps" }
        check(result.images.map { it.kind } == kinds && result.normal === result.images[0])
        for ((i, entry) in imageKinds.withIndex()) {
            val (kind, name, output) = entry
            val image = result.image(kind)!!
            check(image.index == i.toUInt() && image.source == ImageSource.AUTHORED && image.name == output)
            check(image.width == 8u && image.height == 4u && image.rowStride == 32uL && image.alphaMode == 2u)
            check(image.pixelFormat == result.pixelFormat && image.storageOrigin == result.storageOrigin)
            check(image.rgba.contentEquals(load("binding-maps.$name.rgba"))) { "CLI $name map oracle mismatch" }
            check((3 until image.rgba.size step 4).all { image.rgba[it] == (-1).toByte() }) { "$name map alpha" }
        }
        // The seed moves one roughness pixel; the other images stay.
        val moved = program.generate(6u)
        for (kind in kinds) {
            val same = moved.image(kind)!!.rgba.contentEquals(result.image(kind)!!.rgba)
            check(same == (kind != ImageKind.ROUGHNESS)) { "seed 6 and the $kind map" }
        }
        // An authored normal map wins over a derive request; the maps stay.
        val requested = program.generate(5u, deriveNormal = DerivedNormal()).images
        check(requested.map { it.kind to it.source } == result.images.map { it.kind to it.source })
        check(requested.indices.all { requested[it].rgba.contentEquals(result.images[it].rgba) })
    }
    Program(load("bindings.iprop")).use { program ->
        val plain = program.generate(5u)
        check(program.images.isEmpty() && plain.images.isEmpty() && kinds.all { plain.image(it) == null })
    }
    println("Kotlin/JNI material maps: PASS every map against the CLI in kind order and declarations")
}

/** Mesh regions (spec format §37) on the shared binding-mesh fixture: the
 * contract, pinned pixels through two half-image quads and the argument errors. */
fun verifyMeshRegions(load: (String) -> ByteArray) {
    val canvas = floatArrayOf(0f, 0f, 1f, 0f, 1f, 1f, 0f, 0f, 1f, 1f, 0f, 1f)
    fun quad(x0: Float, x1: Float) = floatArrayOf(x0, 0f, x1, 0f, x1, 1f, x0, 0f, x1, 1f, x0, 1f)
    fun hostMesh(rightFrom: Float = 0.5f) = HostMesh(IntArray(12) { it }, quad(0f, 0.5f) + quad(rightFrom, rightFrom + 0.5f),
        listOf(HostMeshRegion("left", intArrayOf(0, 1), canvas), HostMeshRegion("right", intArrayOf(2, 3), canvas)))
    fun refused(program: Program, mesh: HostMesh?, text: String) {
        try { program.generate(mesh = mesh); error("expected a failure: $text") }
        catch (failure: IpropException) {
            check(failure.status == 4 && failure.stage == 3 && failure.message!!.contains(text)) { "$text: ${failure.message}" }
        }
    }
    Program(load("binding-mesh.iprop")).use { program ->
        check(program.mesh == MeshContract(
            listOf(MeshContract.Region("left", false), MeshContract.Region("right", true)),
            listOf(MeshContract.Draw(0u, 0u, 0u), MeshContract.Draw(1u, 2u, 2u)))) { "the contract" }
        val result = program.generate(3u, mesh = hostMesh())
        val rough = result.image(ImageKind.ROUGHNESS)!!
        check(result.width == 8u && result.height == 4u)
        for (y in 0 until 4) for (x in 0 until 8) {
            val at = (y * 8 + x) * 4
            val pixel = result.rgba.copyOfRange(at, at + 4).map { it.toInt() and 255 }
            val value = rough.rgba.copyOfRange(at, at + 4).map { it.toInt() and 255 }
            check(pixel == if (x < 4) listOf(255, 0, 0, 255) else listOf(0, 255, 0, 255)) { "pixel $x,$y" }
            check(value == if (x < 4) listOf(0x40, 0x40, 0x40, 255) else listOf(255, 255, 255, 255)) { "roughness $x,$y" }
        }
        refused(program, null, "mesh region 'left' is required but was not supplied")
        refused(program, hostMesh(rightFrom = 0f), "cover the same atlas texel")
    }
    Program(load("bindings.iprop")).use { program ->
        check(program.mesh == null)
        refused(program, hostMesh(), "does not enable mesh_regions")
    }
    println("Kotlin/JNI mesh regions: PASS contract, pinned pixels and roughness, argument errors")
}

/** Auxiliary images against the CLI-rendered shared fixtures. */
fun verifyNormalMaps(load: (String) -> ByteArray) {
    Program(load("binding-normal.iprop")).use { program ->
        check(program.images == listOf(DeclaredImage(0u, ImageKind.NORMAL, "relief")))
        val result = program.generate(5u)
        check(result.rgba.contentEquals(load("binding-normal.rgba"))) { "CLI RGBA oracle mismatch" }
        val normal = result.normal!!
        check(result.images.size == 1 && result.images[0] === normal)
        check(normal.index == 0u && normal.kind == ImageKind.NORMAL && normal.source == ImageSource.AUTHORED && normal.name == "relief")
        check(normal.width == 8u && normal.height == 4u && normal.rowStride == 32uL)
        check(normal.pixelFormat == result.pixelFormat && normal.alphaMode == 2u && normal.storageOrigin == result.storageOrigin)
        check(normal.rgba.contentEquals(load("binding-normal.normal.rgba"))) { "CLI normal map oracle mismatch" }
        check((3 until normal.rgba.size step 4).all { normal.rgba[it] == (-1).toByte() })
        // The seed moves one painted direction; a size override scales the image.
        check(!program.generate(6u).normal!!.rgba.contentEquals(normal.rgba))
        val scaled = program.generate(5u, width = 16u, height = 8u).normal!!
        check(scaled.width == 16u && scaled.height == 8u && scaled.rgba.size == 512)
        // An authored image wins over a derive request and stays identical.
        val requested = program.generate(5u, deriveNormal = DerivedNormal(depth = 9f)).normal!!
        check(requested.source == ImageSource.AUTHORED && requested.rgba.contentEquals(normal.rgba))
    }
    Program(load("bindings.iprop")).use { program ->
        check(program.images.isEmpty())
        val plain = program.generate(5u)
        check(plain.images.isEmpty() && plain.normal == null)
        for ((request, name) in listOf(DerivedNormal() to "bindings-derived",
                DerivedNormal(depth = 2f, rounding = 0.5f, detail = 0.25f) to "bindings-derived-custom")) {
            val result = program.generate(5u, deriveNormal = request)
            val normal = result.normal!!
            check(normal.kind == ImageKind.NORMAL && normal.source == ImageSource.DERIVED && normal.name == "normal")
            check(normal.rgba.contentEquals(load("$name.normal.rgba"))) { "CLI derived normal oracle mismatch: $name" }
            check(normal.width == 8u && normal.height == 4u && normal.alphaMode == 2u)
            // The request leaves the main image alone.
            check(result.rgba.contentEquals(plain.rgba))
        }
        for (request in listOf(DerivedNormal(depth = -1f), DerivedNormal(depth = Float.POSITIVE_INFINITY), DerivedNormal(rounding = 64.5f),
                DerivedNormal(rounding = -0.5f), DerivedNormal(detail = 1.5f), DerivedNormal(detail = Float.NaN))) {
            try { program.generate(5u, deriveNormal = request); error("Expected an argument error") }
            catch (failure: IpropException) { check(failure.status == 4 && failure.stage == 3 && failure.message!!.contains("out of range")) }
        }
        check(program.generate(5u).normal == null)
    }
    println("Kotlin/JNI normal maps: PASS authored and derived images against the CLI, declarations and argument errors")
}
