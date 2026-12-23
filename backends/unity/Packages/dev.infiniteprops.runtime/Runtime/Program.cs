using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
using Microsoft.Win32.SafeHandles;

namespace InfiniteProps
{
    public enum OutputKind : uint { Point, Rect, Circle, Part }
    public enum InputKind : uint { Color, Float, UInt }

    public readonly struct InputValue
    {
        internal readonly InputKind Kind;
        internal readonly float F;
        internal readonly uint U;
        internal readonly Native.Color C;
        private InputValue(InputKind kind, float f, uint u, Native.Color c) { Kind = kind; F = f; U = u; C = c; }
        public static InputValue Float(float value) => new InputValue(InputKind.Float, value, 0, default);
        public static InputValue UInt(uint value) => new InputValue(InputKind.UInt, 0, value, default);
        public static InputValue Int(int value) => UInt(unchecked((uint)value));
        public static InputValue Color(byte r, byte g, byte b, byte a = 255) =>
            new InputValue(InputKind.Color, 0, 0, new Native.Color { R = r, G = g, B = b, A = a });
        public InputKind Type => Kind;
        public float FloatValue => Kind == InputKind.Float ? F : throw new InvalidOperationException();
        public uint UIntValue => Kind == InputKind.UInt ? U : throw new InvalidOperationException();
        public byte[] ColorValue => Kind == InputKind.Color ? new[] { C.R, C.G, C.B, C.A } : throw new InvalidOperationException();
    }

    public sealed class Input
    {
        public uint Index { get; internal set; }
        public string Name { get; internal set; }
        public InputValue DefaultValue { get; internal set; }
    }
    public sealed class Metadata
    {
        public uint Width { get; internal set; }
        public uint Height { get; internal set; }
        public float OriginX { get; internal set; }
        public float OriginY { get; internal set; }
        public byte[] EmissionColor { get; internal set; }
        public float EmissionOffsetX { get; internal set; }
        public float EmissionOffsetY { get; internal set; }
        public float EmissionRadius { get; internal set; }
        public uint ContainerFlags { get; internal set; }
    }
    public sealed class Output
    {
        public uint Index { get; internal set; }
        public uint Owner { get; internal set; }
        public string Name { get; internal set; }
        public OutputKind Kind { get; internal set; }
        public bool IsList { get; internal set; }
        public uint Count { get; internal set; }
        public float[] Values { get; internal set; }
        public IReadOnlyList<PartSnapshot> Parts { get; internal set; }
    }
    public sealed class Statistics
    {
        public ulong ImageByteCount { get; internal set; }
        public ulong OutputElementCount { get; internal set; }
    }
    /// <summary>What an auxiliary image holds: a normal map or a material map.</summary>
    public enum ImageKind : uint { Normal = 1, Roughness = 2, Metallic = 3, Ao = 4, Emission = 5, Transmission = 6, Subsurface = 7, Thickness = 8, Clearcoat = 9, ClearcoatRoughness = 10, Specular = 11, Anisotropy = 12 }
    public enum ImageSource : uint { Authored = 1, Derived = 2 }

    /// <summary>An auxiliary image a program can publish: an image output of its root.</summary>
    public sealed class DeclaredImage
    {
        public uint Index { get; internal set; }
        public ImageKind Kind { get; internal set; }
        public string Name { get; internal set; }
    }

    /// <summary>Asks for a normal map derived from the finished image when the
    /// program publishes none. Depth is the height of full coverage and
    /// rounding a Gaussian sigma, both in image pixels; detail is the share of
    /// brightness in the height (0..1). Zero selects each default: the longer
    /// side / 16, the longer side / 32 and 0.5.</summary>
    public sealed class DerivedNormal
    {
        public float Depth { get; }
        public float Rounding { get; }
        public float Detail { get; }
        public DerivedNormal(float depth = 0, float rounding = 0, float detail = 0)
        { Depth = depth; Rounding = rounding; Detail = detail; }
    }

    /// <summary>A named region of a host mesh: its triangles' places in the
    /// index buffer and, six per triangle, the (u, v) of their corners on the
    /// region's canvas. UV (0, 0) is the top-left corner and v grows downward.</summary>
    public sealed class HostMeshRegion
    {
        public string Name { get; }
        public uint[] Triangles { get; }
        public float[] Uvs { get; }
        public HostMeshRegion(string name, uint[] triangles, float[] uvs)
        {
            Name = name ?? throw new ArgumentNullException(nameof(name));
            Triangles = triangles ?? throw new ArgumentNullException(nameof(triangles));
            Uvs = uvs ?? throw new ArgumentNullException(nameof(uvs));
        }
    }

    /// <summary>A host mesh: three vertex indices per triangle and one global
    /// (u, v) per index, in index order, addressing the generated image.</summary>
    public sealed class HostMesh
    {
        public uint[] Indices { get; }
        public float[] Uvs { get; }
        public IReadOnlyList<HostMeshRegion> Regions { get; }
        public HostMesh(uint[] indices, float[] uvs, IReadOnlyList<HostMeshRegion> regions)
        {
            Indices = indices ?? throw new ArgumentNullException(nameof(indices));
            Uvs = uvs ?? throw new ArgumentNullException(nameof(uvs));
            Regions = regions ?? throw new ArgumentNullException(nameof(regions));
        }
    }

    /// <summary>The regions a program paints through a host mesh and its
    /// regional draws, in source order. A draw's width and height are zero
    /// when it takes the image's size.</summary>
    public sealed class MeshContract
    {
        public struct Region { public string Name; public bool Optional; }
        public struct Draw { public uint Region, Width, Height; }
        public IReadOnlyList<Region> Regions { get; internal set; }
        public IReadOnlyList<Draw> Draws { get; internal set; }
    }

    /// <summary>An image published beside the main one, owned by its result. A
    /// normal map stores one direction per pixel: R is x rightward, G is y
    /// upward and B is z toward the viewer, each byte b decoding as
    /// b / 127.5 - 1. Roughness, metallic and AO maps hold one value in R, G
    /// and B (255 is fully rough, metal, unoccluded). These are linear data,
    /// not colour; an emission map holds the colour of the glow, encoded like
    /// the main image (sRGB). Alpha is 255 everywhere (AlphaMode == 2): use the
    /// main image's alpha for coverage.</summary>
    public sealed partial class AuxiliaryImage
    {
        public uint Index { get; internal set; }
        public ImageKind Kind { get; internal set; }
        public ImageSource Source { get; internal set; }
        public string Name { get; internal set; }
        public uint Width { get; internal set; }
        public uint Height { get; internal set; }
        public ulong RowStride { get; internal set; }
        public uint PixelFormat { get; internal set; }
        public uint AlphaMode { get; internal set; }
        public uint StorageOrigin { get; internal set; }
        public byte[] Rgba { get; internal set; }
    }

    public sealed partial class GeneratedImage
    {
        public uint Width { get; internal set; }
        public uint Height { get; internal set; }
        public ulong RowStride { get; internal set; }
        public uint PixelFormat { get; internal set; }
        public uint AlphaMode { get; internal set; }
        public uint StorageOrigin { get; internal set; }
        public byte[] Rgba { get; internal set; }
        public IReadOnlyList<Output> Outputs { get; internal set; }
        public Statistics Statistics { get; internal set; }
        /// <summary>Images published beside the main one, in result order.</summary>
        public IReadOnlyList<AuxiliaryImage> Images { get; internal set; }
        /// <summary>The normal map published with this image, authored or derived, or null.</summary>
        public AuxiliaryImage Normal { get { return Image(ImageKind.Normal); } }
        /// <summary>The auxiliary image of a kind published with this image, or null.</summary>
        public AuxiliaryImage Image(ImageKind kind)
        {
            foreach (var image in Images) if (image.Kind == kind) return image;
            return null;
        }
        public Output FindOutput(string name, uint owner = 0)
        {
            foreach (var output in Outputs) if (output.Owner == owner && output.Name == name) return output;
            return null;
        }
    }

    public sealed class IpropException : Exception
    {
        public uint Status { get; }
        public uint Reason { get; }
        public uint Stage { get; }
        public ulong ByteOffset { get; }
        public uint LocationFlags { get; }
        public uint OffsetSpace { get; }
        public uint FunctionIndex { get; }
        public uint PC { get; }
        public uint DebugLine { get; }
        public bool MessageTruncated { get; }
        internal IpropException(uint status, Native.Error e) : base(Native.ReadCString(e.Message))
        {
            Status = status; Reason = e.Reason; Stage = e.Stage; ByteOffset = e.ByteOffset;
            LocationFlags = e.LocationFlags; OffsetSpace = e.OffsetSpace;
            FunctionIndex = e.FunctionIndex; PC = e.PC; DebugLine = e.DebugLine;
            MessageTruncated = e.MessageTruncated != 0;
        }
    }

    /// <summary>A program never changes, so threads may generate from one instance
    /// at the same time. Dispose ends it for new calls; generations that still run
    /// finish, and the last one releases the native program. Returned arrays own
    /// their data.</summary>
    public sealed partial class Program : IDisposable
    {
        private volatile bool disposed;
        private readonly Native.ProgramHandle handle;
        public Metadata Metadata { get; }
        public IReadOnlyList<Input> Inputs { get; }
        /// <summary>The auxiliary images this program can publish; empty for most programs.</summary>
        public IReadOnlyList<DeclaredImage> Images { get; }
        /// <summary>The regions this program paints through a host mesh, or null
        /// when it does not enable <c>mesh_regions</c>.</summary>
        public MeshContract Mesh { get; }
        public Program(byte[] bytes)
        {
            if (bytes == null) throw new ArgumentNullException(nameof(bytes));
            using (var error = new Native.ErrorBuffer())
            {
                var library = Native.Sized<Native.Library>();
                error.Check(Native.iprop_library_query_ex(ref library, ref error.Value));
                // Bits 18-22: part outputs, result resources, execution limits
                // (cancellation), auxiliary images and the derived normal image;
                // bits 24 and 25: mesh regions and programs that threads may share.
                if (library.ApiMajor != 0 || library.ApiMinor < 10 || library.AbiMajor != 0 || library.AbiMinor != 6 ||
                    (library.Capabilities & (31UL << 18)) != (31UL << 18) || (library.Capabilities & (3UL << 24)) != (3UL << 24))
                    throw new NotSupportedException("Infinite Props requires C API 0.10 / ABI 0.6 with typed results, cancellation, auxiliary images, mesh regions and shared programs");
                IntPtr pointer;
                error.Check(Native.iprop_program_load_ex(bytes.Length == 0 ? new byte[1] : bytes,
                    (ulong)bytes.LongLength, out pointer, ref error.Value));
                handle = new Native.ProgramHandle(pointer);
                try
                {
                    var meta = Native.Sized<Native.Meta>();
                    error.Check(Native.iprop_program_query(handle, ref meta, ref error.Value));
                    Metadata = new Metadata { Width = meta.Width, Height = meta.Height,
                        OriginX = meta.OriginX, OriginY = meta.OriginY,
                        EmissionColor = meta.HasEmission == 0 ? null : new[] { meta.EmissionColor.R, meta.EmissionColor.G, meta.EmissionColor.B, meta.EmissionColor.A },
                        EmissionOffsetX = meta.EmissionX, EmissionOffsetY = meta.EmissionY,
                        EmissionRadius = meta.EmissionRadius, ContainerFlags = meta.ContainerFlags };
                    uint count;
                    error.Check(Native.iprop_program_input_count(handle, out count, ref error.Value));
                    var inputs = new List<Input>();
                    for (uint i = 0; i < count; ++i)
                    {
                        var input = Native.Sized<Native.InputInfo>();
                        error.Check(Native.iprop_program_input_get(handle, i, ref input, ref error.Value));
                        var c = input.Color;
                        inputs.Add(new Input { Index = input.Index, Name = Native.ReadString(input.Name),
                            DefaultValue = input.Type == 0 ? InputValue.Color(c.R, c.G, c.B, c.A) :
                                input.Type == 1 ? InputValue.Float(input.F) : InputValue.UInt(input.U) });
                    }
                    Inputs = inputs.AsReadOnly();
                    error.Check(Native.iprop_program_aux_image_count(handle, out count, ref error.Value));
                    var images = new List<DeclaredImage>();
                    for (uint i = 0; i < count; ++i)
                    {
                        var info = Native.Sized<Native.AuxInfo>();
                        error.Check(Native.iprop_program_aux_image_get(handle, i, ref info, ref error.Value));
                        // A kind this package does not know is skipped, not an error.
                        if (!Enum.IsDefined(typeof(ImageKind), info.Kind)) continue;
                        images.Add(new DeclaredImage { Index = info.Index, Kind = (ImageKind)info.Kind, Name = Native.ReadString(info.Name) });
                    }
                    Images = images.AsReadOnly();
                    var contract = Native.Sized<Native.MeshContractInfo>();
                    error.Check(Native.iprop_program_mesh_contract(handle, ref contract, ref error.Value));
                    if (contract.HasContract != 0)
                    {
                        var regions = new List<MeshContract.Region>();
                        for (uint i = 0; i < contract.RegionCount; ++i)
                        {
                            var region = Native.Sized<Native.MeshRegionInfo>();
                            error.Check(Native.iprop_program_mesh_region_get(handle, i, ref region, ref error.Value));
                            regions.Add(new MeshContract.Region { Name = Native.ReadString(region.Name), Optional = region.Optional != 0 });
                        }
                        var draws = new List<MeshContract.Draw>();
                        for (uint i = 0; i < contract.DrawCount; ++i)
                        {
                            var draw = Native.Sized<Native.MeshDrawInfo>();
                            error.Check(Native.iprop_program_mesh_draw_get(handle, i, ref draw, ref error.Value));
                            draws.Add(new MeshContract.Draw { Region = draw.Region, Width = draw.Width, Height = draw.Height });
                        }
                        Mesh = new MeshContract { Regions = regions.AsReadOnly(), Draws = draws.AsReadOnly() };
                    }
                }
                catch { handle.Dispose(); throw; }
            }
        }

        /// <summary>Generates one image. A non-null <paramref name="deriveNormal"/>
        /// asks the runtime for a normal map when the program publishes none of
        /// its own; an authored one always wins. A non-null <paramref name="mesh"/>
        /// paints the regions of a program whose <see cref="Program.Mesh"/> is not null.</summary>
        public GeneratedImage Generate(uint seed = 0, IReadOnlyDictionary<string, InputValue> inputs = null,
                                       uint width = 0, uint height = 0, ExecutionLimits limits = null,
                                       DerivedNormal deriveNormal = null, HostMesh mesh = null)
        {
            if (disposed) throw new ObjectDisposedException(nameof(Program));
            // This generation keeps the native program, whoever disposes it meanwhile.
            var kept = false;
            handle.DangerousAddRef(ref kept);
            try
            {
                using (var error = new Native.ErrorBuffer())
                {
                    IntPtr parameters;
                    error.Check(Native.iprop_parameters_create(handle, out parameters, ref error.Value));
                    try
                    {
                        if (inputs != null) foreach (var input in inputs)
                        {
                            var encoded = Native.Utf8.GetBytes(input.Key);
                            var pinned = GCHandle.Alloc(encoded, GCHandleType.Pinned);
                            try
                            {
                                var name = new Native.Utf8View { Data = pinned.AddrOfPinnedObject(), Length = checked((uint)encoded.Length) };
                                var v = input.Value;
                                uint status = v.Kind == InputKind.Color ? Native.iprop_parameters_set_color_named(parameters, name, v.C, ref error.Value) :
                                    v.Kind == InputKind.Float ? Native.iprop_parameters_set_f32_named(parameters, name, v.F, ref error.Value) :
                                    Native.iprop_parameters_set_u32_named(parameters, name, v.U, ref error.Value);
                                error.Check(status);
                            }
                            finally { pinned.Free(); }
                        }
                        var options = Native.Sized<Native.Options>();
                        options.Flags = 1; // IPROP_GENERATE_PART_OUTPUTS, negotiated above.
                        options.Seed = seed; options.Width = width; options.Height = height;
                        IntPtr result;
                        using (var execution = new Native.ExecutionScope(limits, error))
                        using (var meshScope = new Native.MeshScope(mesh))
                        {
                            // Null requests behave exactly as iprop_generate_controlled.
                            var request = Native.Sized<Native.DerivedRequest>();
                            if (deriveNormal != null)
                            {
                                request.Depth = deriveNormal.Depth; request.Rounding = deriveNormal.Rounding; request.Detail = deriveNormal.Detail;
                            }
                            var pinnedRequest = GCHandle.Alloc(request, GCHandleType.Pinned);
                            uint status;
                            try
                            {
                                status = Native.iprop_generate_mesh(handle, ref options, parameters, ref execution.Value,
                                    deriveNormal == null ? IntPtr.Zero : pinnedRequest.AddrOfPinnedObject(), meshScope.Pointer,
                                    out result, ref error.Value);
                            }
                            finally { pinnedRequest.Free(); }
                            error.Check(status);
                            try { return ReadResult(result, error); }
                            finally { Native.iprop_result_free(result); }
                        }
                    }
                    finally { Native.iprop_parameters_free(parameters); }
                }
            }
            finally { handle.DangerousRelease(); }
        }

        private static GeneratedImage ReadResult(IntPtr result, Native.ErrorBuffer error)
        {
            var image = Native.Sized<Native.Image>();
            error.Check(Native.iprop_result_query_image(result, ref image, ref error.Value));
            var rgba = new byte[checked((int)image.ByteCount)];
            Marshal.Copy(image.Pixels, rgba, 0, rgba.Length);
            var stats = Native.Sized<Native.Stats>();
            error.Check(Native.iprop_result_query_stats(result, ref stats, ref error.Value));
            uint count;
            error.Check(Native.iprop_result_output_count(result, out count, ref error.Value));
            var outputs = new List<Output>();
            for (uint i = 0; i < count; ++i)
            {
                var slot = Native.Sized<Native.OutputSlot>();
                error.Check(Native.iprop_result_output_slot(result, i, ref slot, ref error.Value));
                var values = Array.Empty<float>();
                IReadOnlyList<PartSnapshot> parts = Array.Empty<PartSnapshot>();
                if (slot.Kind == 3) parts = ReadParts(result, i, slot.Count, error);
                else {
                    var old = Native.Sized<Native.OutputView>();
                    error.Check(Native.iprop_result_output_get(result, i, ref old, ref error.Value));
                    values = new float[checked((int)((ulong)old.Count * old.Stride))];
                    if (values.Length != 0) Marshal.Copy(old.Values, values, 0, values.Length);
                }
                outputs.Add(new Output { Index = slot.Index, Owner = slot.Owner,
                    Name = Native.ReadString(slot.Name), Kind = (OutputKind)slot.Kind,
                    IsList = slot.IsList != 0, Count = slot.Count, Values = values, Parts = parts });
            }
            error.Check(Native.iprop_result_aux_image_count(result, out count, ref error.Value));
            var images = new List<AuxiliaryImage>();
            for (uint i = 0; i < count; ++i)
            {
                var view = Native.Sized<Native.AuxImage>();
                error.Check(Native.iprop_result_aux_image_get(result, i, ref view, ref error.Value));
                // A kind or source this package does not know is skipped, not an error.
                if (!Enum.IsDefined(typeof(ImageKind), view.Kind) ||
                    (view.Source != (uint)ImageSource.Authored && view.Source != (uint)ImageSource.Derived)) continue;
                var pixels = new byte[checked((int)view.ByteCount)];
                if (pixels.Length != 0) Marshal.Copy(view.Pixels, pixels, 0, pixels.Length);
                images.Add(new AuxiliaryImage { Index = view.Index, Kind = (ImageKind)view.Kind, Source = (ImageSource)view.Source,
                    Name = Native.ReadString(view.Name), Width = view.Width, Height = view.Height, RowStride = view.RowStride,
                    PixelFormat = view.PixelFormat, AlphaMode = view.AlphaMode, StorageOrigin = view.Origin, Rgba = pixels });
            }
            return new GeneratedImage { Width = image.Width, Height = image.Height, RowStride = image.RowStride,
                PixelFormat = image.PixelFormat, AlphaMode = image.AlphaMode, StorageOrigin = image.Origin,
                Rgba = rgba, Outputs = outputs.AsReadOnly(), Resources = ReadResources(result, error), Images = images.AsReadOnly(), Statistics = new Statistics {
                    ImageByteCount = stats.ImageByteCount, OutputElementCount = stats.OutputElementCount } };
        }
        public void Dispose() { disposed = true; handle.Dispose(); }
    }

    internal static partial class Native
    {
#if UNITY_IOS && !UNITY_EDITOR
        private const string LibraryName = "__Internal";
#elif UNITY_STANDALONE_WIN || UNITY_EDITOR_WIN || IPROP_WINDOWS
        private const string LibraryName = "ipropc-0.6";
#else
        private const string LibraryName = "ipropc";
#endif
        internal static readonly Encoding Utf8 = new UTF8Encoding(false, true);
        // Every descriptor has a leading size word; default(T) also clears flags.
        internal static T Sized<T>() where T : struct
        {
            var memory = Marshal.AllocHGlobal(Marshal.SizeOf<T>());
            try { Marshal.StructureToPtr(default(T), memory, false); Marshal.WriteInt32(memory, Marshal.SizeOf<T>()); return Marshal.PtrToStructure<T>(memory); }
            finally { Marshal.FreeHGlobal(memory); }
        }
        internal static string ReadString(Utf8View view)
        {
            var bytes = new byte[checked((int)view.Length)];
            if (bytes.Length != 0) Marshal.Copy(view.Data, bytes, 0, bytes.Length);
            return Utf8.GetString(bytes);
        }
        internal static string ReadCString(IntPtr p)
        {
            int count = 0; while (Marshal.ReadByte(p, count) != 0) ++count;
            return ReadString(new Utf8View { Data = p, Length = (uint)count });
        }
        internal sealed class ErrorBuffer : IDisposable
        {
            internal Error Value = Sized<Error>();
            internal ErrorBuffer() { Value.Message = Marshal.AllocHGlobal(8192); Value.MessageCapacity = 8192; Marshal.WriteByte(Value.Message, 0); }
            internal void Check(uint status) { if (status != 0) throw new IpropException(status, Value); }
            public void Dispose() { Marshal.FreeHGlobal(Value.Message); }
        }
        internal sealed class ProgramHandle : SafeHandleZeroOrMinusOneIsInvalid
        {
            internal ProgramHandle(IntPtr value) : base(true) { SetHandle(value); }
            protected override bool ReleaseHandle() { iprop_program_free(handle); return true; }
        }
        [StructLayout(LayoutKind.Sequential)] internal struct Color { internal byte R, G, B, A; }
        [StructLayout(LayoutKind.Sequential)] internal struct Utf8View { internal IntPtr Data; internal uint Length; }
        [StructLayout(LayoutKind.Sequential)] internal struct Library { internal uint Size, ProductMajor, ProductMinor, ProductPatch, ApiMajor, ApiMinor, AbiMajor, AbiMinor, FormatMajor, FormatMinorMin, FormatMinorMax; internal ulong Capabilities; }
        [StructLayout(LayoutKind.Sequential)] internal struct Options { internal uint Size, Flags, Seed, Width, Height; }
        [StructLayout(LayoutKind.Sequential)] internal struct Error { internal uint Size, Status, Reason, Stage; internal ulong ByteOffset; internal uint LocationFlags, OffsetSpace, FunctionIndex, PC, DebugLine; internal IntPtr Message; internal uint MessageCapacity; internal ulong MessageRequired; internal uint MessageTruncated; }
        [StructLayout(LayoutKind.Sequential)] internal struct Meta { internal uint Size, Width, Height; internal float OriginX, OriginY; internal uint HasEmission; internal Color EmissionColor; internal float EmissionX, EmissionY, EmissionRadius; internal uint FormatMajor, FormatMinor, ContainerFlags; }
        [StructLayout(LayoutKind.Sequential)] internal struct InputInfo { internal uint Size, Flags, Index, Type; internal Utf8View Name; internal Color Color; internal float F; internal uint U; }
        [StructLayout(LayoutKind.Sequential)] internal struct Image { internal uint Size, Flags, Width, Height; internal ulong ByteCount, RowStride; internal uint PixelFormat, AlphaMode, Origin; internal IntPtr Pixels; }
        [StructLayout(LayoutKind.Sequential)] internal struct Stats { internal uint Size, Flags; internal ulong ImageByteCount, OutputElementCount; }
        [StructLayout(LayoutKind.Sequential)] internal struct OutputView { internal uint Size, Flags, Index, Owner, Kind, IsList, Count, Stride; internal Utf8View Name; internal IntPtr Values; }
        [StructLayout(LayoutKind.Sequential)] internal struct AuxInfo { internal uint Size, Flags, Index, Kind; internal Utf8View Name; }
        [StructLayout(LayoutKind.Sequential)] internal struct AuxImage { internal uint Size, Flags, Index, Kind, Source, Width, Height; internal ulong ByteCount, RowStride; internal uint PixelFormat, AlphaMode, Origin; internal Utf8View Name; internal IntPtr Pixels; }
        [StructLayout(LayoutKind.Sequential)] internal struct DerivedRequest { internal uint Size, Flags; internal float Depth, Rounding, Detail; }
        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)] internal static extern uint iprop_library_query_ex(ref Library info, ref Error error);
        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)] internal static extern uint iprop_program_load_ex(byte[] bytes, ulong count, out IntPtr program, ref Error error);
        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)] internal static extern void iprop_program_free(IntPtr program);
        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)] internal static extern uint iprop_program_query(ProgramHandle program, ref Meta meta, ref Error error);
        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)] internal static extern uint iprop_program_input_count(ProgramHandle program, out uint count, ref Error error);
        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)] internal static extern uint iprop_program_input_get(ProgramHandle program, uint index, ref InputInfo input, ref Error error);
        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)] internal static extern uint iprop_parameters_create(ProgramHandle program, out IntPtr parameters, ref Error error);
        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)] internal static extern void iprop_parameters_free(IntPtr parameters);
        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)] internal static extern uint iprop_parameters_set_f32_named(IntPtr parameters, Utf8View name, float value, ref Error error);
        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)] internal static extern uint iprop_parameters_set_u32_named(IntPtr parameters, Utf8View name, uint value, ref Error error);
        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)] internal static extern uint iprop_parameters_set_color_named(IntPtr parameters, Utf8View name, Color value, ref Error error);
        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)] internal static extern uint iprop_generate_ex(ProgramHandle program, ref Options options, IntPtr parameters, out IntPtr result, ref Error error);
        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)] internal static extern void iprop_result_free(IntPtr result);
        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)] internal static extern uint iprop_result_query_image(IntPtr result, ref Image image, ref Error error);
        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)] internal static extern uint iprop_result_query_stats(IntPtr result, ref Stats stats, ref Error error);
        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)] internal static extern uint iprop_result_output_count(IntPtr result, out uint count, ref Error error);
        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)] internal static extern uint iprop_result_output_get(IntPtr result, uint index, ref OutputView output, ref Error error);
        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)] internal static extern uint iprop_program_aux_image_count(ProgramHandle program, out uint count, ref Error error);
        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)] internal static extern uint iprop_program_aux_image_get(ProgramHandle program, uint index, ref AuxInfo info, ref Error error);
        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)] internal static extern uint iprop_result_aux_image_count(IntPtr result, out uint count, ref Error error);
        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)] internal static extern uint iprop_result_aux_image_get(IntPtr result, uint index, ref AuxImage image, ref Error error);
        [StructLayout(LayoutKind.Sequential)] internal struct MeshContractInfo { internal uint Size, Flags, HasContract, RegionCount, DrawCount; }
        [StructLayout(LayoutKind.Sequential)] internal struct MeshRegionInfo { internal uint Size, Flags, Index, Optional; internal Utf8View Name; }
        [StructLayout(LayoutKind.Sequential)] internal struct MeshDrawInfo { internal uint Size, Flags, Index, Region, Width, Height; }
        [StructLayout(LayoutKind.Sequential)] internal struct MeshRegionRecord { internal Utf8View Name; internal IntPtr Triangles; internal ulong TriangleCount; }
        [StructLayout(LayoutKind.Sequential)] internal struct MeshDescriptor { internal uint Size, Flags; internal IntPtr Indices; internal ulong IndexCount; internal IntPtr GlobalUvs, Regions; internal uint RegionCount; }
        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)] internal static extern uint iprop_program_mesh_contract(ProgramHandle program, ref MeshContractInfo info, ref Error error);
        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)] internal static extern uint iprop_program_mesh_region_get(ProgramHandle program, uint index, ref MeshRegionInfo info, ref Error error);
        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)] internal static extern uint iprop_program_mesh_draw_get(ProgramHandle program, uint index, ref MeshDrawInfo info, ref Error error);
        // The derived request and the mesh are pointers: null asks for neither.
        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)] internal static extern uint iprop_generate_mesh(ProgramHandle program, ref Options options, IntPtr parameters, ref Limits limits, IntPtr derived, IntPtr mesh, out IntPtr result, ref Error error);

        /// <summary>The C descriptor of a mesh in unmanaged memory, freed on
        /// disposal; Pointer is zero for no mesh.</summary>
        internal sealed class MeshScope : IDisposable
        {
            private const int TriangleBytes = 28; // uint32 triangle_index, float local_uv[6]
            private readonly List<IntPtr> blocks = new List<IntPtr>();
            internal IntPtr Pointer { get; }
            internal MeshScope(HostMesh mesh)
            {
                if (mesh == null) return;
                try
                {
                    if (mesh.Uvs.Length != 2 * mesh.Indices.Length)
                        throw new ArgumentException("A mesh needs two UVs per index", nameof(mesh));
                    var indices = Copy(mesh.Indices.Length * 4);
                    for (var i = 0; i < mesh.Indices.Length; ++i) Marshal.WriteInt32(indices + 4 * i, unchecked((int)mesh.Indices[i]));
                    var uvs = Copy(mesh.Uvs.Length * 4);
                    Marshal.Copy(mesh.Uvs, 0, uvs, mesh.Uvs.Length);
                    var recordSize = Marshal.SizeOf<MeshRegionRecord>();
                    var records = Copy(mesh.Regions.Count * recordSize);
                    for (var r = 0; r < mesh.Regions.Count; ++r)
                    {
                        var region = mesh.Regions[r];
                        if (region.Uvs.Length != 6 * region.Triangles.Length)
                            throw new ArgumentException("A mesh region needs six UVs per triangle", nameof(mesh));
                        var triangles = Copy(region.Triangles.Length * TriangleBytes);
                        for (var t = 0; t < region.Triangles.Length; ++t)
                        {
                            var at = triangles + t * TriangleBytes;
                            Marshal.WriteInt32(at, unchecked((int)region.Triangles[t]));
                            Marshal.Copy(region.Uvs, 6 * t, at + 4, 6);
                        }
                        var name = Utf8.GetBytes(region.Name);
                        var text = Copy(name.Length);
                        Marshal.Copy(name, 0, text, name.Length);
                        Marshal.StructureToPtr(new MeshRegionRecord { Name = new Utf8View { Data = text, Length = checked((uint)name.Length) },
                            Triangles = triangles, TriangleCount = (ulong)region.Triangles.Length }, records + r * recordSize, false);
                    }
                    var descriptor = Sized<MeshDescriptor>();
                    descriptor.Indices = indices; descriptor.IndexCount = (ulong)mesh.Indices.Length;
                    descriptor.GlobalUvs = uvs; descriptor.Regions = records; descriptor.RegionCount = checked((uint)mesh.Regions.Count);
                    Pointer = Copy(Marshal.SizeOf<MeshDescriptor>());
                    Marshal.StructureToPtr(descriptor, Pointer, false);
                }
                catch { Dispose(); throw; }
            }
            private IntPtr Copy(int bytes)
            {
                var block = Marshal.AllocHGlobal(Math.Max(bytes, 1));
                blocks.Add(block);
                return block;
            }
            public void Dispose()
            {
                foreach (var block in blocks) Marshal.FreeHGlobal(block);
                blocks.Clear();
            }
        }
    }
}
