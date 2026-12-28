// The shader translator: the Switch 2's machine code (Ampere, NVN2) to GLSL, through the Ryujinx shader library (MIT, ryujinx-shader/), for uam to compile for the first Switch.
// A server: one shader after another from standard input, the answers on standard output; the end of the input ends it.
//   in:  one line of words: stage (vs ps cs gs), the constant bank of the stage, for compute the group's three sizes, shared bytes, local bytes a thread and the eight numbers
//        of the c0 layout (else zeros), the length of the code, the length of the shader's own constants; then the code and the constants
//   out: "ok <bytes of GLSL> <bytes of bindings>", then both; or "no <bytes of the reason>", then the reason
//   the bindings, a line each: cb <binding> <slot>; sb <binding> <slot> <bank> <offset>; tx and im <binding> <handle> <length> <bank>; gp (a pass-through geometry shader)
// The answers to the library's questions are Ounce2NX's (traumzip, MIT) with the port's own changes.
using Ryujinx.Graphics.Shader;
using Ryujinx.Graphics.Shader.Translation;
using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.Json.Nodes;

sealed class Accessor : IGpuAccessor
{
    readonly byte[] _code;
    readonly JsonObject _job;
    public readonly List<string> Notes = new();
    // OpenGL style: one binding range per resource kind. Uniform buffers start
    // at 1: the library keeps binding 0 for its own support buffer
    // (ResourceManager adds it at SupportBuffer.Binding), and a game buffer
    // given 0 replaces it, so later support buffer loads index the wrong type.
    int _ubo = 1, _ssbo, _tex, _img;

    readonly byte[] _c1;
    readonly JsonObject _host;
    public Accessor(byte[] code, byte[] c1, JsonObject job, JsonObject host)
    {
        _code = code; _job = job; _host = host;
        _c1 = c1;
    }
    bool H(string name, bool dflt) => _host != null && _host[name] is JsonNode n ? (bool)n : dflt;
    // The GLSL goes to uam, whose nvc0 backend flushes denormal inputs of graphics-stage float comparisons.
    public bool Glsl;
    public bool QueryHostFlushesGraphicsCompareDenormals() => H("QueryHostFlushesGraphicsCompareDenormals", Glsl);
    // uam's patched GLSL front end keeps !(a < b) unordered, and its != is unordered (TGSI FSNE).
    public bool QueryHostNegatedFloatCompareIsUnordered() => H("QueryHostNegatedFloatCompareIsUnordered", Glsl);
    // uam's GLSL has no separate textures and samplers; it has GL_ARB_bindless_texture, and the runtime binds the game's pools as deko3d's descriptor sets.
    public bool QueryHostBindlessPoolHandles() => H("QueryHostBindlessPoolHandles", Glsl);
    // The runtime's support buffer has render scale 1 everywhere, always (nvn_dk.c).
    public bool QueryHostNeverScalesRenderTargets() => H("QueryHostNeverScalesRenderTargets", Glsl);
    // Float temporaries without "precise" (uam may fuse a multiply and an add, and reassociate). Off by default; the host
    // file's QueryHostReducedPrecisionFragment asks for it in pixel shaders only, for an A/B pack (vertex positions stay
    // exact, so depth passes still match).
    // Short predicated blocks before their branch (ConditionalHoist); the host file's false builds without them.
    public bool QueryHostConditionalHoist() => H("QueryHostConditionalHoist", true);
    public bool QueryHostReducedPrecision() =>
        H("QueryHostReducedPrecision", false) ||
        (H("QueryHostReducedPrecisionFragment", false) && (string)_job["stage"] == "ps");

    public int QueryConstantBuffer1Size() => _c1.Length;
    public uint ConstantBuffer1Read(int offset)
    {
        if (offset >= 0 && offset + 4 <= _c1.Length) return BitConverter.ToUInt32(_c1, offset);
        Notes.Add($"c1 read out of bounds +{offset:X} (length {_c1.Length})");
        return 0;
    }
    public int[] QueryAmpereComputeC0Layout() => _job["nvn2_cs"] is JsonArray l ? l.Select(v => (int)v).ToArray() : null;
    public int QueryAmpereStageBank() => _job["stage_bank"] is JsonNode b ? (int)b : -1;

    public bool QueryHostSupportsBgraFormat() => H("QueryHostSupportsBgraFormat", true);
    public bool QueryHostSupportsFragmentShaderInterlock() => H("QueryHostSupportsFragmentShaderInterlock", true);
    public bool QueryHostSupportsGeometryShader() => H("QueryHostSupportsGeometryShader", true);
    // False: uam's GLSL front end has no NV_geometry_shader_passthrough ("unrecognized layout identifier
    // `passthrough'"); the library then writes a plain geometry shader that copies every attribute of each
    // vertex of the input primitive, the same result when that primitive is the one the draw sends.
    public bool QueryHostSupportsGeometryShaderPassthrough() => H("QueryHostSupportsGeometryShaderPassthrough", false);

    // A geometry shader's input primitive. The shader code does not name it (the draw's primitive decides
    // it), and the library takes points without one: a geometry shader that reads triangles then reads one
    // vertex of each, and a pass-through one (header bit 24: each primitive goes on unchanged, to the
    // viewports or layer it picks) draws a point at each triangle's first vertex. Job "gs_input" names it;
    // without it a pass-through geometry shader takes triangles and any other points (unchanged). Other
    // stages keep points, the library's default.
    public static readonly string[] GsInputNames = { "points", "lines", "lines_adjacency", "triangles", "triangles_adjacency" };
    public InputTopology GsInput()
    {
        if ((string)_job["stage"] != "gs") return InputTopology.Points;
        if (_job["gs_input"] is JsonNode n)
        {
            int i = Array.IndexOf(GsInputNames, (string)n);
            if (i < 0) throw new ArgumentException($"gs_input {(string)n}");
            return (InputTopology)i;
        }
        // P3R fork: triangles for every geometry shader without "gs_input". All 71 of P3R's (UE4's
        // WriteToSliceMainGS and kin: triangle in, a triangle out to the layer from attribute 1) read
        // vertices 0, 1 and 2; as points their vertices 1 and 2 became the out-of-range index 0x80000000, so
        // every triangle came out degenerate and the volume passes drew nothing (pixel shader runs 0).
        return InputTopology.Triangles;
    }
    public bool GsPassthrough => (string)_job["stage"] == "gs" && _code.Length >= 4 && (BitConverter.ToUInt32(_code, 0) & (1u << 24)) != 0;
    // Job "gs_viewport_relative" (o2n_shbuild.py: NVN2 control section byte 0x5a): each viewport's copy of a
    // primitive goes to the layer of the viewport's index (NV_viewport_array2 viewport_relative; uam sets the
    // DKSH flag and deko3d the 3D engine's method 0x47c). Inferred from the shaders that set the byte; confirmed on
    // the console with one title's shadow cascades (4 viewports, one array layer each).
    // Job "gs_attributes" (o2n_shbuild.py, from programs.tsv): the locations a pass-through geometry shader forwards.
    public int QueryGeometryPassthroughMask() =>
        _job["gs_attributes"] is JsonArray a ? a.Aggregate(0, (m, v) => m | (1 << (int)v)) : -1;
    public bool QueryGeometryLayerViewportRelative() => _job["gs_viewport_relative"] is JsonNode n && (bool)n;
    public GpuGraphicsState QueryGraphicsState() => new(
        false, GsInput(), false, TessPatchType.Triangles, TessSpacing.EqualSpacing, false, false, false, false,
        false, 1f, AlphaTestOp.Always, 0f, default, true, default, false, false, false, false);
    // Per-job override of the texture type for a handle (TXQ has no type): "sampler_types":
    // {"<handle>": "Texture3D", ...}. Default as the library: Texture2D.
    public SamplerType QuerySamplerType(int handle, int cbufSlot = -1) =>
        _job["sampler_types"] is JsonObject o && o[handle.ToString()] is JsonNode n
            ? Enum.Parse<SamplerType>((string)n) : SamplerType.Texture2D;
    // Per-job image formats by handle (from the runtime's logs/shader-images.txt): "image_formats":
    // {"<handle>": "R32Float", ...}; image slot r is handle 72 + 2r. The declared type only: uam keeps an
    // image load formatted (SULD.P), which the hardware converts by the format of the image bound.
    public TextureFormat QueryTextureFormat(int handle, int cbufSlot = -1) =>
        cbufSlot < 0 && _job["image_formats"] is JsonObject o && o[handle.ToString()] is JsonNode n
            ? Enum.Parse<TextureFormat>((string)n) : TextureFormat.R8G8B8A8Unorm;
    // False: every image gets a format qualifier, which uam's GLSL front end needs to compile an
    // image load (the shipped packs were all translated with this answer).
    public bool QueryHostSupportsImageLoadFormatted() => H("QueryHostSupportsImageLoadFormatted", false);
    public bool QueryHostSupportsLayerVertexTessellation() => H("QueryHostSupportsLayerVertexTessellation", true);
    public bool QueryHostSupportsNonConstantTextureOffset() => H("QueryHostSupportsNonConstantTextureOffset", true);
    // GLSL (and so uam) takes textureGatherOffsets' four offsets as constants only; one offset may be a register
    public bool QueryHostSupportsNonConstantTextureGatherOffsets() => H("QueryHostSupportsNonConstantTextureGatherOffsets", false);
    public bool QueryHostSupportsScaledVertexFormats() => H("QueryHostSupportsScaledVertexFormats", true);
    public bool QueryHostSupportsSeparateSampler() => H("QueryHostSupportsSeparateSampler", true);
    public bool QueryHostSupportsShaderBallot() => H("QueryHostSupportsShaderBallot", true);
    public bool QueryHostSupportsShaderBarrierDivergence() => H("QueryHostSupportsShaderBarrierDivergence", true);
    public bool QueryHostSupportsShaderFloat64() => H("QueryHostSupportsShaderFloat64", true);
    public bool QueryHostSupportsShaderNonUniformIndexing() => H("QueryHostSupportsShaderNonUniformIndexing", false);
    public bool QueryHostSupportsSnormBufferTextureFormat() => H("QueryHostSupportsSnormBufferTextureFormat", true);
    public bool QueryHostSupportsTextureGatherOffsets() => H("QueryHostSupportsTextureGatherOffsets", true);
    // False: uam's GLSL front end has no EXT_texture_shadow_lod (no texture(sampler2DArrayShadow, vec4, float)).
    // The library then drops the LOD or bias of a 2D array or cube shadow lookup: exact for an explicit LOD 0 and in
    // shaders other than pixel shaders (their implicit LOD is the base level), and for any shadow texture with one level.
    public bool QueryHostSupportsTextureShadowLod() => H("QueryHostSupportsTextureShadowLod", false);
    public bool QueryHostSupportsTransformFeedback() => H("QueryHostSupportsTransformFeedback", true);
    public bool QueryHostSupportsViewportIndexVertexTessellation() => H("QueryHostSupportsViewportIndexVertexTessellation", true);
    public bool QueryHostSupportsViewportMask() => H("QueryHostSupportsViewportMask", true);
    public bool QueryHostSupportsDepthClipControl() => H("QueryHostSupportsDepthClipControl", true);

    public void Log(string message) => Notes.Add(message);
    public ReadOnlySpan<ulong> GetCode(ulong address, int minimumSize) =>
        address >= (ulong)_code.Length ? default
            : MemoryMarshal.Cast<byte, ulong>(new ReadOnlySpan<byte>(_code)[(int)address..]);
    public SetBindingPair CreateConstantBufferBinding(int index) => new(0, _ubo++);
    public SetBindingPair CreateStorageBufferBinding(int index) => new(0, _ssbo++);
    // A pool array (the game's whole texture or sampler pool, read through a handle the shader computes) is not
    // declared when QueryHostBindlessPoolHandles, so it takes bindings from its own range: from _tex, its length
    // (2^20) pushed every later texture past uam's 32 bindings.
    int _pool = 1 << 24;
    public SetBindingPair CreateTextureBinding(int count, bool isBuffer)
    {
        if (count >= QuerySamplerArrayLengthFromPool() && QueryHostBindlessPoolHandles()) { int p = _pool; _pool += count; return new(0, p); }
        int b = _tex; _tex += count; return new(0, b);
    }
    public SetBindingPair CreateImageBinding(int count, bool isBuffer) { int b = _img; _img += count; return new(0, b); }
    public int QuerySamplerArrayLengthFromPool() => 1 << 12;
    public int QueryTextureArrayLengthFromBuffer(int slot) => 32;
    public int QueryTextureArrayLengthFromPool() => 1 << 20;
    int Local(int i) => _job["local"] is JsonArray a && a.Count > i ? (int)a[i] : 1;
    public int QueryComputeLocalSizeX() => Local(0);
    public int QueryComputeLocalSizeY() => Local(1);
    public int QueryComputeLocalSizeZ() => Local(2);
    public int QueryComputeSharedMemorySize() => _job["shared"] is JsonNode n ? (int)n : 0;
    // Local memory per thread in bytes: NVN2 compute control +0x68 (job "lmem"). Without it Ryujinx
    // assumes 4 KiB, which uam lays out as 16 KiB per thread (one vec4 slot per word).
    public int QueryComputeLocalMemorySize() => _job["lmem"] is JsonNode n ? Math.Max(16, ((int)n + 15) & ~15) : 0x1000;
}

static class Program
{
    static ShaderStage StageOf(string s) => s switch
    {
        "vs" => ShaderStage.Vertex, "ps" => ShaderStage.Fragment, "cs" => ShaderStage.Compute, "gs" => ShaderStage.Geometry, _ => throw new ArgumentException(s),
    };

    static byte[] Take(Stream s, int n)
    {
        byte[] b = new byte[n];
        s.ReadExactly(b);
        return b;
    }

    static string Line(Stream s)
    {
        var b = new StringBuilder();
        for (int c; (c = s.ReadByte()) != '\n'; b.Append((char)c)) if (c < 0) return b.Length == 0 ? null : throw new EndOfStreamException();
        return b.ToString();
    }

    static void Give(Stream s, string head, params byte[][] parts)
    {
        s.Write(Encoding.ASCII.GetBytes(head + "\n"));
        foreach (byte[] p in parts) s.Write(p);
        s.Flush();
    }

    static int Main()
    {
        using Stream from = new BufferedStream(Console.OpenStandardInput(), 1 << 16), to = new BufferedStream(Console.OpenStandardOutput(), 1 << 16);
        while (Line(from) is string line)
        {
            string[] w = line.Split(' ');
            int N(int i) => int.Parse(w[i], CultureInfo.InvariantCulture);
            string stage = w[0];
            byte[] code = Take(from, N(15)), c1 = Take(from, N(16));
            JsonArray Numbers(int at, int n) { var a = new JsonArray(); for (int i = 0; i < n; i++) a.Add((JsonNode)N(at + i)); return a; }
            var job = new JsonObject { ["stage"] = stage };
            if (stage == "cs") { job["local"] = Numbers(2, 3); job["shared"] = N(5); job["lmem"] = N(6); job["nvn2_cs"] = Numbers(7, 8); }
            else job["stage_bank"] = N(1);
            if (stage == "gs") job["gs_input"] = "triangles";
            try
            {
                var acc = new Accessor(code, c1, job, null) { Glsl = true };
                var opts = new TranslationOptions(TargetLanguage.Glsl, TargetApi.OpenGL, TranslationFlags.Ampere | (stage == "cs" ? TranslationFlags.Compute : 0));
                ShaderProgram p = Translator.CreateContext(0, acc, opts).Translate();
                if (p.Info.Stage != StageOf(stage)) throw new InvalidDataException($"a {p.Info.Stage} shader, not a {stage}");
                var m = new StringBuilder();
                foreach (var b in p.Info.CBuffers) m.Append(CultureInfo.InvariantCulture, $"cb {b.Binding} {b.Slot}\n");
                foreach (var b in p.Info.SBuffers) m.Append(CultureInfo.InvariantCulture, $"sb {b.Binding} {b.Slot} {b.SbCbSlot} {b.SbCbOffset}\n");
                foreach (var t in p.Info.Textures) m.Append(CultureInfo.InvariantCulture, $"tx {t.Binding} {t.HandleIndex} {t.ArrayLength} {t.CbufSlot}\n");
                foreach (var t in p.Info.Images) m.Append(CultureInfo.InvariantCulture, $"im {t.Binding} {t.HandleIndex} 1 {t.CbufSlot}\n");
                if (acc.GsPassthrough) m.Append("gp\n");
                byte[] glsl = Encoding.UTF8.GetBytes(p.Code.Replace("\r\n", "\n")), meta = Encoding.ASCII.GetBytes(m.ToString());
                Give(to, $"ok {glsl.Length} {meta.Length}", glsl, meta);
            }
            catch (Exception e)
            {
                byte[] why = Encoding.UTF8.GetBytes($"{e.GetType().Name}: {e.Message}");
                Give(to, $"no {why.Length}", why);
            }
        }
        return 0;
    }
}
