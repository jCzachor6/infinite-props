# Unity / C#

The UPM package `Packages/dev.infiniteprops.runtime` provides a C# wrapper,
an `.iprop` importer with previews, an `IpropAsset` source object and owned
Texture2D/Sprite helpers. Unity 2022.3+; native targets are macOS arm64/x86_64,
Windows/Linux x86_64, Android and iOS arm64. WebGL uses the separate
[HTML5/WASM backend](../html5/README.md).

The native wrapper requires C API 0.10 / ABI 0.6 and negotiates typed part
resources before loading. `OutputKind.Part` slots expose ordered `Parts` and
empty float `Values`. `GeneratedImage.Resources` owns one copy per result-local
ID; `image.Resource(id)` returns that shared object, or null for an invalid ID.
Geometry keeps rings/parents/holes; raster `Data` preserves exact A8/RGBA.
Snapshots expose every [typed C field](../../docs/c-api-part-outputs.md),
including original mappings, effective D4, rounded translation and scales.
Arrays survive disposal and later generations. Resource ID zero means no
optional texture; `uint.MaxValue` is the raster shape's region index.

## Build and install

From the repository root, build plugins for the platforms you need:

```sh
python3 backends/unity/package-native.py --platform macos
python3 backends/unity/package-native.py --platform android --ndk /path/to/android-ndk
python3 backends/unity/package-native.py --platform ios
```

Windows/Linux builds run on the corresponding host (`--platform windows`
or `--platform linux`). Native build dependencies match the [C API](../capi/README.md).
Windows requires a suitable zlib SDK; select static zlib or ship its runtime
DLL beside the plugin. Pass SDK discovery settings through CMake environment
variables such as `CMAKE_PREFIX_PATH`. iOS postprocessing adds system zlib and
libc++. Android builds use static libc++ and 16 KiB-compatible ELF alignment.

The builder writes platform-scoped plugin import settings. Generated native
files are ignored by Git. Add the local package's `package.json` through
Unity Package Manager's **Add package from disk**, or copy the complete built
package into your project. Package source and stable asset GUIDs are shipped
with the SDK; building plugins requires the full runtime source checkout
(`--source /path/to/source` when running from an installed SDK).

## Use

Import a compiled `.iprop` file into Assets. The importer stores its bytes
in an `IpropAsset` and generates a preview using the inspector's seed.

```csharp
using InfiniteProps;
using System.Collections.Generic;

using (var program = importedAsset.Load())
{
    var image = program.Generate(seed: 7, inputs: new Dictionary<string, InputValue> {
        ["tint"] = InputValue.Color(138, 146, 153)
    });
    spriteRenderer.sprite = image.ToSprite(program.Metadata);
    var collider = image.FindOutput("collider", owner: 0);
}
```

### Normal maps

`image.Normal` is the [normal map](../../docs/native-bindings.md#normal-maps-and-other-auxiliary-images)
published with the image, or null; `image.Images` lists every auxiliary image
and `program.Images` what the program declares. Pass
`deriveNormal: new DerivedNormal()` to derive one for a prop that publishes
none.

```csharp
var image = program.Generate(seed: 7, deriveNormal: new DerivedNormal());
spriteRenderer.sprite = image.ToSprite(program.Metadata);
if (image.Normal != null)
{
    Texture2D normalMap = image.Normal.ToTexture2D();   // linear, caller-owned
    AuxiliaryImage.Bind(spriteRenderer, normalMap);     // _NormalMap for 2D lights
}
```

`ToTexture2D()` creates a linear RGBA32 texture and flips rows like the main
image; green still points up on the displayed sprite, which is Unity's
convention, and the opaque alpha lets `UnpackNormal` read the map as is.
`Bind` sets it as `_NormalMap` through the renderer's property block, the name
the 2D lit sprite shaders of the Universal Render Pipeline sample. This works
on every supported editor version; on Unity 6 the texture can instead be passed
to `Sprite.Create` as a secondary texture. Destroy the texture when the sprite
no longer needs it.

The [material maps](../../docs/language/material-maps.md#the-maps) of a prop come through the same list, after any normal
map and in kind order. `image.Image(ImageKind.Roughness)` returns the image of
a kind, or null. Every map is linear data, and `ToTexture2D()` uploads it like
the normal map, except emission, the colour of the glow, which uploads as sRGB
like the main image. A map that holds one value keeps it in R, G and B.

`InputValue.Float`, `.UInt` and `.Int` preserve explicit binary input types.
Generate on worker threads if needed, as many as you like from one `Program`;
create Unity objects on the main thread.
Dispose programs (SafeHandle also provides a finalization fallback). Returned
arrays own their data. The caller owns generated sprites **and their textures**
and must destroy both; see the included sample.

Only cancellation stops a running generation: a program that never ends runs
until it is cancelled. Pass `limits: new ExecutionLimits(cancellation)` to
`Generate`, where `cancellation` is a standard `System.Threading.CancellationToken`;
its registration sets the native atomic flag while generation is running.
Registration disposal waits for its callback before freeing the native token.
A cancelled generation throws `IpropException` with `Reason` 3016.

Raw RGBA and geometry use top-left coordinates. Texture helpers flip image
rows and Sprite helpers convert the declared origin to a Unity pivot. They
use straight-alpha display interpretation; raw alpha remains tagged with
the runtime's legacy destination compositor. See the
[shared contract](../../docs/native-bindings.md).

## Verify

With .NET SDK 8 and the shared fixtures prepared, put the built native
library on the OS loader path and run:

```sh
dotnet run --project backends/unity/tests/Conformance.csproj -- build/binding-fixtures build/pixel-corpus
```

On macOS set `DYLD_LIBRARY_PATH` to the plugin directory; on Linux use
`LD_LIBRARY_PATH`, on Windows `PATH`. This runs the production C# binding
against the actual C library without an editor. Importer, Texture2D/Sprite
and player-build checks require Unity; the package includes editor tests
for those paths.
Add `dev.infiniteprops.runtime` to the project's `testables` list and launch
Unity with `IPROP_FIXTURES` pointing to the prepared fixtures. Run the package's
EditMode tests through Test Runner or Unity's `-runTests -testPlatform EditMode`.

Generate the complete [shared pixel corpus](../../docs/native-bindings.md#required-pixel-equality-gate)
first. Prepare an isolated Editor test project after building the native plugin:

```sh
python3 backends/unity/tests/prepare-editor.py /path/to/isolated-project
/path/to/Unity -batchmode -projectPath /path/to/isolated-project \
  -runTests -testPlatform EditMode -testResults /path/to/results.xml
```

A real graphics device is required; omit `-nographics`. The Editor suite compares
every generated image, texture upload and unblended GPU render/readback with the
same corpus. Run the Editor suite locally in Gamma and Linear color spaces,
using `-ipropColorSpace Gamma` or `-ipropColorSpace Linear` to assert the active
mode. Unity Editor is currently excluded from CI; adding it after CI license
configuration is tracked in the repository's `TODO.md`. The standalone production
C# binding continues to run against the full corpus in CI.

To repeat locally in Linear after the first Editor run, select the mode and
restart Unity with `-ipropColorSpace Linear` added to the test command:

```sh
python3 backends/unity/tests/prepare-editor.py /path/to/isolated-project --color-space Linear
```
