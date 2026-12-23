# Android / Kotlin

The JNI/Kotlin wrapper requires C API 0.10 / ABI 0.6. `OutputKind.PART` exposes
ordered `parts` with the complete [C snapshot](../../docs/c-api-part-outputs.md).
`image.resource(id)` resolves nonzero IDs in the shared `resources` table;
zero is an absent optional texture and `UInt.MAX_VALUE` denotes no region for
a raster shape. Each resource owns one A8/RGBA byte array or ordered geometry
rings with explicit holes. Original mappings, effective D4/translation, scales
and float bits are preserved. Results survive close and later generation.

A Kotlin API, JNI bridge and Android Bitmap adapter packaged as an AAR.
The JNI bridge statically links the runtime and C API; generation works
offline with compiled `.iprop` assets. See the
[shared contract](../../docs/native-bindings.md).

## Build

Use JDK 17+, Gradle 9.4.1, Android SDK platform 36, Build Tools 36.0.0,
NDK 28.2.13676358 and Android CMake 3.31.6. AGP 9.2.1 supplies Kotlin.
From a source checkout:

```sh
gradle -p backends/android :iprop:assembleRelease
```

Set `ANDROID_HOME` to the SDK, or set `sdk.dir` in an untracked
`backends/android/local.properties`. The AAR is
`backends/android/iprop/build/outputs/aar/iprop-release.aar`. It includes
arm64-v8a, armeabi-v7a and x86_64 JNI libraries, static libc++, 16 KiB page
alignment and R8 keep rules for JNI names/error construction. Minimum API: 23.
Native source lives in the full checkout; when using SDK-installed wrapper
sources, pass `-PipropSource=/path/to/infinite-props`.

Add the AAR as a local dependency to your app. Also add Kotlin stdlib if your
app does not already use Kotlin; a local AAR has no Maven dependency metadata.
Put compiled assets under the app's `src/main/assets/` directory.

## Use

```kotlin
import dev.infiniteprops.*

val bytes = context.assets.open("stone.iprop").use { it.readBytes() }
val image = Program(bytes).use { program ->
    program.generate(seed = 7u, inputs = mapOf(
        "tint" to InputValue.RGBA(Color(138, 146, 153))
    ))
}
val bitmap = image.toBitmap()
val collider = image.output("collider", owner = 0u)
```

Use `InputValue.F32`, `.U32`, or `.I32` for numeric inputs. Threads may generate
from one `Program` at the same time. `use` ends it for new calls; generations
that still run finish. Results own their arrays. The caller owns returned
Bitmaps.
`toBitmap()` preserves all RGBA bytes without premultiplication, including RGB
under zero alpha. For drawing through Android Canvas/View use the explicit
`toPremultipliedBitmap()` conversion; its alpha conversion is lossy. Raw `rgba`
retains the runtime's legacy alpha tag.

`image.normal` is the [normal map](../../docs/native-bindings.md#normal-maps-and-other-auxiliary-images)
published with the image, or `null`; `image.images` lists every auxiliary
image and `program.images` what the program declares. Pass
`deriveNormal = DerivedNormal()` to derive one for a prop that publishes none.
`AuxiliaryImage.toBitmap()` keeps the exact bytes for a texture upload; a
normal map is data, so upload it without an sRGB conversion.

The [material maps](../../docs/language/material-maps.md#the-maps) of a prop come in the same list, after the normal map and
in kind order: `image.image(ImageKind.ROUGHNESS)` finds one, or `null`. Every
map is linear data, uploaded like a normal map, except emission, the colour of
the glow, encoded like the main image (sRGB); a map that holds one value keeps
it in R, G and B.

```kotlin
val lit = program.generate(seed = 7u, deriveNormal = DerivedNormal())
val normalBitmap = lit.normal?.toBitmap()
```

`generate(..., limits = ExecutionLimits(cancellation = token))` takes an
optional `CancellationToken`; only cancellation stops a running generation. A
separate thread can call `token.cancel()` during a synchronous generation. Use
`use` or `close()` for tokens; closing defers native destruction until active
generation leases finish. A cancelled generation throws `IpropException` with
reason 3016. The same tests run through host JNI and Android instrumentation.

## Verify

Prepare shared fixtures and the complete [pixel corpus](../../docs/native-bindings.md#required-pixel-equality-gate), then run the real JNI bridge on a host JVM:

```sh
python3 backends/android/tests/run-host.py --kotlinc /path/to/kotlinc --java-home /path/to/jdk
```

This enables CheckJNI and tests actual native calls, float bits, names,
outputs, errors, ownership and concurrency. Device/emulator tests additionally
exercise every corpus case through the packaged Android libraries and compare
the complete Bitmap buffer byte-for-byte:

```sh
gradle -p backends/android :iprop:connectedDebugAndroidTest
```

No device is needed for `assembleRelease` or `assembleDebugAndroidTest`.
