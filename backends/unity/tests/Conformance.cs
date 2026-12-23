using System;
using System.IO;
using System.Linq;
using System.Collections.Generic;
using System.Threading.Tasks;
using System.Threading;
using InfiniteProps;

static class Conformance
{
    static void Require(bool value, string message) { if (!value) throw new Exception(message); }
    static void Main(string[] args)
    {
        string path = args[0];
        PartOutputConformance.Run(path);
        ExecutionControls(path);
        NormalMaps(path);
        MaterialMaps(path);
        MeshRegions(path);
        if (args.Length > 1) InfiniteProps.Tests.PixelCorpus.Run(args[1]);
        var program = new Program(File.ReadAllBytes(Path.Combine(path, "bindings.iprop")));
        Require(program.Metadata.Width == 8 && program.Metadata.Height == 4 && program.Metadata.OriginX == 2, "metadata");
        Require(program.Inputs.Select(x => x.Name).SequenceEqual(new[] { "tint", "amount", "offset" }), "reflection");
        var inputs = new Dictionary<string, InputValue> { ["tint"] = InputValue.Color(18, 52, 86),
            ["amount"] = InputValue.Float(BitConverter.Int32BitsToSingle(unchecked((int)0x80000000))), ["offset"] = InputValue.Int(-7) };
        var result = program.Generate(uint.MaxValue, inputs);
        Require(result.Rgba.SequenceEqual(File.ReadAllBytes(Path.Combine(path, "bindings.rgba"))), "native RGBA oracle");
        Require(result.FindOutput("anchor").Values.Select(BitConverter.SingleToInt32Bits).SequenceEqual(new[] { unchecked((int)0x80000000), unchecked((int)0xc0e00000) }), "signed zero and signed input");
        Require(result.FindOutput("marks").Count == 2 && result.FindOutput("unset").Count == 0, "lists and unset slots");
        Require(result.Statistics.ImageByteCount == 128, "statistics");
        Require(!program.Generate().Rgba.SequenceEqual(result.Rgba), "parameters reset each call");
        Require(program.Generate(width: 16, height: 8).Rgba.Length == 512, "size override");
        foreach (var item in new[] { ("missing", InputValue.UInt(0), 4005u), ("tint", InputValue.Float(1), 4004u) })
        {
            try { program.Generate(inputs: new Dictionary<string, InputValue> { [item.Item1] = item.Item2 }); throw new Exception("expected error"); }
            catch (IpropException e) { Require(e.Reason == item.Item3 && e.Stage == 3, "structured error"); }
        }
        var expected = program.Generate(17).Rgba;
        Parallel.For(0, 20, i => Require(program.Generate(17).Rgba.SequenceEqual(expected), "concurrent calls"));
        var running = Enumerable.Range(0, 4).Select(_ => Task.Factory.StartNew(() =>
        {
            try { while (true) Require(program.Generate(17).Rgba.SequenceEqual(expected), "image of a running generation"); }
            catch (ObjectDisposedException) { }
        }, TaskCreationOptions.LongRunning)).ToArray();
        Thread.Sleep(10); program.Dispose(); program.Dispose(); Task.WaitAll(running);
        Require(result.Rgba.Length == 128 && result.FindOutput("box").Values.Length == 4, "result ownership");
        try { program.Generate(); throw new Exception("expected disposed error"); } catch (ObjectDisposedException) { }
        try { using (new Program(Array.Empty<byte>())) { } throw new Exception("expected format error"); } catch (IpropException e) { Require(e.Status == 2, "format status"); }
        using (var raw = new Program(File.ReadAllBytes(Path.Combine(path, "backend-raw-values.iprop"))))
        {
            var image = raw.Generate();
            Require(image.Outputs.Select(x => x.Owner).SequenceEqual(new uint[] { 0, 0, 0, 2, 2, 2 }), "owners");
            Require(image.Outputs.Take(3).Select(x => x.Name).SequenceEqual(new[] { "pł\0suffix", "", "\0c\0\0" }), "byte counted UTF8");
            Require(image.Outputs.Take(3).SelectMany(x => x.Values).Select(x => unchecked((uint)BitConverter.SingleToInt32Bits(x))).SequenceEqual(
                new uint[] { 0x80000000, 1, 0x7fc12345, 0xff800000, 0x7f800000, 0xffc12345, 0x80000001, 0x3f800000, 0x80000000 }), "exact f32 bits");
            Require(image.Outputs.Skip(3).All(x => x.Count == 0), "empty slots preserved");
        }
        using (var names = new Program(File.ReadAllBytes(Path.Combine(path, "binding-unicode.iprop"))))
        {
            Require(names.Inputs[0].Name == "pł\0suffix", "input UTF8/NUL reflection");
            Require(names.Generate(inputs: new Dictionary<string, InputValue> { ["é"] = InputValue.Float(1), ["e\u0301"] = InputValue.Float(2) }).FindOutput("anchor").Values.SequenceEqual(new float[] { 1, 2 }), "no Unicode normalization");
            Require(names.Generate(inputs: new Dictionary<string, InputValue> { ["pł\0suffix"] = InputValue.Color(18, 52, 86) }).Rgba.SequenceEqual(new byte[] { 18, 52, 86, 255 }), "exact named override");
            try { names.Generate(inputs: new Dictionary<string, InputValue> { ["pł\0suffix\0extra"] = InputValue.Color(0, 0, 0) }); throw new Exception("expected unknown name"); }
            catch (IpropException e) { Require(e.Reason == 4005, "no name truncation"); }
        }
        using (var trap = new Program(File.ReadAllBytes(Path.Combine(path, "binding-trap.iprop"))))
        {
            try { trap.Generate(); throw new Exception("expected trap"); }
            catch (IpropException e) { Require(e.Status == 3 && e.Reason == 3008 && e.Stage == 4 && (e.LocationFlags & 8) != 0 && e.DebugLine > 0, "located runtime failure"); }
            Require(trap.Generate(inputs: new Dictionary<string, InputValue> { ["divisor"] = InputValue.Int(1) }).FindOutput("value").Values.SequenceEqual(new float[] { 1, 0 }), "recovery after trap");
        }
        Console.WriteLine("Unity C# / native C API conformance passed");
    }
    // Auxiliary images against the CLI-rendered shared fixtures.
    static void NormalMaps(string path)
    {
        Func<string, byte[]> load = name => File.ReadAllBytes(Path.Combine(path, name));
        using (var program = new Program(load("binding-normal.iprop")))
        {
            Require(program.Images.Count == 1 && program.Images[0].Index == 0 && program.Images[0].Kind == ImageKind.Normal &&
                program.Images[0].Name == "relief", "declared normal output");
            var result = program.Generate(5);
            Require(result.Rgba.SequenceEqual(load("binding-normal.rgba")), "native RGBA oracle with a normal output");
            var normal = result.Normal;
            Require(result.Images.Count == 1 && ReferenceEquals(result.Images[0], normal), "one auxiliary image");
            Require(normal.Index == 0 && normal.Kind == ImageKind.Normal && normal.Source == ImageSource.Authored && normal.Name == "relief", "authored tags");
            Require(normal.Width == 8 && normal.Height == 4 && normal.RowStride == 32, "normal image layout");
            Require(normal.PixelFormat == result.PixelFormat && normal.AlphaMode == 2 && normal.StorageOrigin == result.StorageOrigin, "normal image format");
            Require(normal.Rgba.SequenceEqual(load("binding-normal.normal.rgba")), "native normal map oracle");
            Require(Enumerable.Range(0, normal.Rgba.Length / 4).All(i => normal.Rgba[i * 4 + 3] == 255), "opaque normal image");
            // The seed moves one painted direction; a size override scales the image.
            Require(!program.Generate(6).Normal.Rgba.SequenceEqual(normal.Rgba), "seed-dependent direction");
            var scaled = program.Generate(5, width: 16, height: 8).Normal;
            Require(scaled.Width == 16 && scaled.Height == 8 && scaled.Rgba.Length == 512, "scaled normal image");
            // An authored image wins over a derive request and stays identical.
            var requested = program.Generate(5, deriveNormal: new DerivedNormal(depth: 9)).Normal;
            Require(requested.Source == ImageSource.Authored && requested.Rgba.SequenceEqual(normal.Rgba), "authored wins");
        }
        using (var program = new Program(load("bindings.iprop")))
        {
            Require(program.Images.Count == 0, "no declared image");
            var plain = program.Generate(5);
            Require(plain.Images.Count == 0 && plain.Normal == null, "derived images are opt-in");
            foreach (var item in new[] { (new DerivedNormal(), "bindings-derived"),
                                         (new DerivedNormal(2, 0.5f, 0.25f), "bindings-derived-custom") })
            {
                var result = program.Generate(5, deriveNormal: item.Item1);
                var normal = result.Normal;
                Require(normal.Kind == ImageKind.Normal && normal.Source == ImageSource.Derived && normal.Name == "normal", "derived tags");
                Require(normal.Rgba.SequenceEqual(load(item.Item2 + ".normal.rgba")), "native derived normal oracle: " + item.Item2);
                Require(normal.Width == 8 && normal.Height == 4 && normal.AlphaMode == 2, "derived layout");
                // The request leaves the main image alone.
                Require(result.Rgba.SequenceEqual(plain.Rgba), "main image unchanged");
            }
            foreach (var request in new[] { new DerivedNormal(depth: -1), new DerivedNormal(depth: float.PositiveInfinity), new DerivedNormal(rounding: 64.5f),
                                            new DerivedNormal(rounding: -0.5f), new DerivedNormal(detail: 1.5f), new DerivedNormal(detail: float.NaN) })
            {
                try { program.Generate(5, deriveNormal: request); throw new Exception("expected an argument error"); }
                catch (IpropException failure) { Require(failure.Status == 4 && failure.Stage == 3 && failure.Message.Contains("out of range"), "invalid derive request"); }
            }
            Require(program.Generate(5).Normal == null, "recovery after argument errors");
        }
        Console.WriteLine("Production C# normal maps: PASS authored and derived images against the CLI, declarations and argument errors");
    }
    // Every image of the shared binding-maps fixture, in kind order: the kind,
    // its name (in the oracle file names) and the fixture's output name. A new
    // kind is one entry here and one name in ImageKind.
    static readonly (ImageKind Kind, string Name, string Output)[] MapImages = {
        (ImageKind.Normal, "normal", "relief"),
        (ImageKind.Roughness, "roughness", "gloss"),
        (ImageKind.Metallic, "metallic", "metal"),
        (ImageKind.Ao, "ao", "shade"),
        (ImageKind.Emission, "emission", "glow"),
        (ImageKind.Transmission, "transmission", "pane"),
        (ImageKind.Subsurface, "subsurface", "flesh"),
        (ImageKind.Thickness, "thickness", "depth"),
        (ImageKind.Clearcoat, "clearcoat", "varnish"),
        (ImageKind.ClearcoatRoughness, "clearcoat_roughness", "sheen"),
        (ImageKind.Specular, "specular", "shine"),
        (ImageKind.Anisotropy, "anisotropy", "strands"),
    };
    // Material maps (spec/maps.md) against the CLI-rendered shared fixture.
    // Mesh regions (spec format §37) on the shared binding-mesh fixture: the
    // contract, pinned pixels through two half-image quads and the argument errors.
    static void MeshRegions(string path)
    {
        Func<string, byte[]> load = name => File.ReadAllBytes(Path.Combine(path, name));
        float[] canvas = { 0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1 };
        Func<float, float, float[]> quad = (x0, x1) => new[] { x0, 0, x1, 0, x1, 1, x0, 0, x1, 1, x0, 1 };
        Func<float, HostMesh> hostMesh = rightFrom => new HostMesh(Enumerable.Range(0, 12).Select(i => (uint)i).ToArray(),
            quad(0, 0.5f).Concat(quad(rightFrom, rightFrom + 0.5f)).ToArray(),
            new[] { new HostMeshRegion("left", new uint[] { 0, 1 }, canvas), new HostMeshRegion("right", new uint[] { 2, 3 }, canvas) });
        Action<Program, HostMesh, string> refused = (program, mesh, text) =>
        {
            try { program.Generate(mesh: mesh); throw new Exception("expected a failure: " + text); }
            catch (IpropException failure)
            {
                Require(failure.Status == 4 && failure.Stage == 3 && failure.Message.Contains(text), text + ": " + failure.Message);
            }
        };
        using (var program = new Program(load("binding-mesh.iprop")))
        {
            var contract = program.Mesh;
            Require(contract != null && contract.Regions.Select(r => (r.Name, r.Optional)).SequenceEqual(new[] { ("left", false), ("right", true) }), "the regions");
            Require(contract.Draws.Select(d => (d.Region, d.Width, d.Height)).SequenceEqual(new[] { (0u, 0u, 0u), (1u, 2u, 2u) }), "the draws");
            var result = program.Generate(3, mesh: hostMesh(0.5f));
            var rough = result.Image(ImageKind.Roughness);
            Require(result.Width == 8 && result.Height == 4 && rough != null, "the image and its roughness map");
            for (var y = 0; y < 4; ++y)
                for (var x = 0; x < 8; ++x)
                {
                    var at = (y * 8 + x) * 4;
                    Require(result.Rgba.Skip(at).Take(4).SequenceEqual(x < 4 ? new byte[] { 255, 0, 0, 255 } : new byte[] { 0, 255, 0, 255 }), $"pixel {x},{y}");
                    Require(rough.Rgba.Skip(at).Take(4).SequenceEqual(x < 4 ? new byte[] { 0x40, 0x40, 0x40, 255 } : new byte[] { 255, 255, 255, 255 }), $"roughness {x},{y}");
                }
            refused(program, null, "mesh region 'left' is required but was not supplied");
            refused(program, hostMesh(0), "cover the same atlas texel");
        }
        using (var program = new Program(load("bindings.iprop")))
        {
            Require(program.Mesh == null, "no contract");
            refused(program, hostMesh(0.5f), "does not enable mesh_regions");
        }
        Console.WriteLine("C# mesh regions: PASS contract, pinned pixels and roughness, argument errors");
    }

    static void MaterialMaps(string path)
    {
        Func<string, byte[]> load = name => File.ReadAllBytes(Path.Combine(path, name));
        Require(Enum.GetValues(typeof(ImageKind)).Cast<ImageKind>().SequenceEqual(MapImages.Select(entry => entry.Kind)) &&
            MapImages.Select(entry => (uint)entry.Kind).SequenceEqual(Enumerable.Range(1, MapImages.Length).Select(number => (uint)number)), "kind values");
        using (var program = new Program(load("binding-maps.iprop")))
        {
            // Declared out of order in the source; listed by kind.
            Require(program.Images.Select(image => (image.Index, image.Kind, image.Name)).SequenceEqual(
                MapImages.Select((entry, i) => ((uint)i, entry.Kind, entry.Output))), "declared images");
            var result = program.Generate(5);
            Require(result.Rgba.SequenceEqual(load("binding-maps.rgba")), "native RGBA oracle with material maps");
            Require(result.Images.Count == MapImages.Length, "every image published");
            for (int i = 0; i < MapImages.Length; ++i)
            {
                var image = result.Images[i];
                var entry = MapImages[i];
                Require(image.Index == i && image.Kind == entry.Kind && image.Source == ImageSource.Authored && image.Name == entry.Output, "tags of " + entry.Name);
                Require(image.Width == 8 && image.Height == 4 && image.RowStride == 32 && image.AlphaMode == 2 &&
                    image.PixelFormat == result.PixelFormat && image.StorageOrigin == result.StorageOrigin, "layout of " + entry.Name);
                Require(image.Rgba.SequenceEqual(load("binding-maps." + entry.Name + ".rgba")), "native oracle of " + entry.Name);
                Require(Enumerable.Range(0, image.Rgba.Length / 4).All(p => image.Rgba[p * 4 + 3] == 255), "opaque " + entry.Name);
                Require(ReferenceEquals(result.Image(entry.Kind), image), "lookup of " + entry.Name);
            }
            Require(ReferenceEquals(result.Normal, result.Images[0]), "the normal map comes first");
            // The seed moves one roughness pixel; every other image stays.
            var moved = program.Generate(6);
            foreach (var entry in MapImages)
                Require(moved.Image(entry.Kind).Rgba.SequenceEqual(result.Image(entry.Kind).Rgba) == (entry.Kind != ImageKind.Roughness),
                    "seed-dependent roughness only: " + entry.Name);
            // An authored normal map wins over a derive request; the maps stay.
            var requested = program.Generate(5, deriveNormal: new DerivedNormal());
            Require(requested.Images.Count == MapImages.Length && Enumerable.Range(0, MapImages.Length).All(i => requested.Images[i].Kind == MapImages[i].Kind &&
                requested.Images[i].Source == ImageSource.Authored && requested.Images[i].Rgba.SequenceEqual(result.Images[i].Rgba)), "authored wins, maps stay");
        }
        using (var program = new Program(load("bindings.iprop")))
        {
            Require(program.Images.Count == 0 && program.Generate(5).Images.Count == 0, "no material map");
            // A derived normal map is the only image such a program gets.
            var derived = program.Generate(5, deriveNormal: new DerivedNormal());
            Require(derived.Images.Count == 1 && derived.Normal != null && MapImages.Skip(1).All(entry => derived.Image(entry.Kind) == null),
                "a derived normal map only");
        }
        Console.WriteLine("Production C# material maps: PASS every image against the CLI in kind order, declarations, lookup by kind and a program without maps");
    }
    static void ExecutionControls(string path)
    {
        using (var program = new Program(File.ReadAllBytes(Path.Combine(path, "execution-slow.iprop"))))
        using (var cancel = new CancellationTokenSource())
        {
            cancel.CancelAfter(10);
            try { program.Generate(width: 3, height: 3, limits: new ExecutionLimits(cancellation: cancel.Token)); throw new Exception("active cancellation was ignored"); }
            catch (IpropException failure)
            {
                Require(failure.Reason == 3016 && failure.Stage == 4 && (failure.LocationFlags & 4) != 0, "cancel inside native scan");
            }
            cancel.Cancel();
            for (int i = 0; i < 32; ++i)
            {
                try { program.Generate(limits: new ExecutionLimits(cancellation: cancel.Token)); throw new Exception("pre-cancel was ignored"); }
                catch (IpropException failure) { Require(failure.Reason == 3016, "pre-cancel reason"); }
            }
            Require(program.Generate(inputs: new Dictionary<string, InputValue> { ["enabled"] = InputValue.Int(0) }).Width == 1, "recovery after cancel");
        }
        Console.WriteLine("Production C# cancellation: PASS concurrent cancellation and recovery");
    }

}
