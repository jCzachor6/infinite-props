"use strict";
// Material maps (spec/material-maps.md): hand-computed pins of the shared
// binding fixture, then native and WASM agreement on every published image and
// the image list in kind order; traps, compiler errors and malformed export
// records.
const assert = require("node:assert/strict"), fs = require("node:fs"), path = require("node:path");
const {execFileSync, spawnSync} = require("node:child_process");
const {decodePng} = require("./png.js");
const {outputBits, sections} = require("./harness.js");
const repo = path.resolve(__dirname, "../../..");
// The image kinds in kind order: the kind number (the C API tag and
// iprop.IMAGE_<NAME>), the kind name (`output <name>`, the kind ipgen prints
// and its `--<name>-output`) and the output name in the shared fixture
// backends/test/binding-maps.ips. A new kind is one more entry.
const KINDS = [
    [1, "normal", "relief"],
    [2, "roughness", "gloss"],
    [3, "metallic", "metal"],
    [4, "ao", "shade"],
    [5, "emission", "glow"],
    [6, "transmission", "pane"],
    [7, "subsurface", "flesh"],
    [8, "thickness", "depth"],
    [9, "clearcoat", "varnish"],
    [10, "clearcoat_roughness", "sheen"],
    [11, "specular", "shine"],
    [12, "anisotropy", "strands", "direction"],
];
// The material maps: every kind but the normal map. A fourth field marks a
// kind that takes a direction layer, as a normal map does.
const MAPS = KINDS.slice(1);
const layerOf = entry => entry[3] === "direction" ? "y" : "x";
const NAMES = new Map(KINDS.map(([kind, name]) => [kind, name])), SOURCE = ["", "authored", "derived"];

function run(iprop, tool, directory) {
    const base = path.join(directory, "material-map");
    let generations = 0, images = 0, pins = 0, traps = 0, rejections = 0, compilerErrors = 0;
    KINDS.forEach(([kind, name], i) => {
        assert.equal(kind, i + 1, "kinds are numbered from 1 in kind order");
        if (iprop) assert.equal(iprop["IMAGE_" + name.toUpperCase()], kind, "iprop.IMAGE_" + name.toUpperCase());
    });
    function compile(source, flags = ["--no-compress"], name = base) {
        fs.writeFileSync(name + ".ips", source);
        execFileSync(tool("ipc"), [name + ".ips", ...flags, "-o", name + ".iprop"], {stdio: "pipe"});
        return Buffer.from(fs.readFileSync(name + ".iprop"));
    }
    function nativeArguments(options) {
        const flags = ["--seed", String(options.seed)];
        if (options.sizeX) flags.push("--size", `${options.sizeX}x${options.sizeY}`);
        if (options.deriveNormal) flags.push("--derive-normal");
        return flags;
    }
    // One native generation that writes every published image, and the same
    // one in WASM.
    function generate(data, options = {}) {
        options = {seed: 5, ...options};
        fs.writeFileSync(base + ".iprop", data);
        const png = base + ".png", flags = [...nativeArguments(options), "--float-bits"];
        const plain = JSON.parse(execFileSync(tool("ipgen"), [base + ".iprop", ...flags, "-o", png], {encoding: "utf8"}));
        const listed = (plain.images || []).map(({kind, source, name}) => ({kind, source, name}));
        const written = listed.flatMap(image => ["--" + image.kind.replace(/_/g, "-") + "-output", base + "-" + image.kind + ".png"]);
        const native = JSON.parse(execFileSync(tool("ipgen"), [base + ".iprop", ...flags, ...written, "-o", png], {encoding: "utf8"}));
        for (const image of native.images || []) delete image.path;
        assert.deepEqual(native, plain, "writing the images changes nothing else");
        const rgba = Buffer.from(decodePng(fs.readFileSync(png)).data);
        const pixels = listed.map(image => {
            const decoded = decodePng(fs.readFileSync(base + "-" + image.kind + ".png"));
            assert.deepEqual({x: decoded.width, y: decoded.height}, native.size, image.kind + " image dimensions");
            const bytes = Buffer.from(decoded.data);
            for (let i = 3; i < bytes.length; i += 4) assert.equal(bytes[i], 255, "an auxiliary image is opaque");
            return bytes;
        });
        if (iprop) {
            const wasm = iprop.generate(new Uint8Array(data), options);
            assert.deepEqual(Buffer.from(wasm.data), rgba, "material map native/WASM RGBA");
            assert.deepEqual({x: wasm.width, y: wasm.height}, native.size, "material map dimensions");
            assert.deepEqual(outputBits(wasm.outputs), native.outputs, "material map output bits");
            assert.deepEqual(wasm.images.map(image => ({kind: NAMES.get(image.kind), source: SOURCE[image.source], name: image.name})), listed);
            wasm.images.forEach((image, i) => {
                assert.deepEqual(Buffer.from(image.data), pixels[i], "native/WASM " + listed[i].kind + " image");
                assert.deepEqual([image.index, image.width, image.height, image.rowStride, image.pixelFormat, image.alphaMode, image.storageOrigin],
                    [i, wasm.width, wasm.height, wasm.width * 4, wasm.pixelFormat, 2, wasm.storageOrigin]);
            });
            assert.equal(wasm.normal, listed[0] && listed[0].kind === "normal" ? wasm.images[0] : null);
        }
        ++generations; images += listed.length;
        const byKind = Object.fromEntries(listed.map((image, i) => [image.kind, pixels[i]]));
        return {rgba, images: listed, byKind, size: native.size};
    }
    function trap(data, pattern, options = {}) {
        options = {seed: 5, ...options};
        fs.writeFileSync(base + "-trap.iprop", data);
        const png = base + "-failed.png";
        const native = spawnSync(tool("ipgen"), [base + "-trap.iprop", ...nativeArguments(options), "-o", png], {encoding: "utf8"});
        assert.equal(native.status, 1, native.stderr); assert.equal(native.signal, null); assert.match(native.stderr, pattern);
        assert.equal(fs.existsSync(png), false, "a failed generation published an image");
        if (iprop) assert.throws(() => iprop.generate(new Uint8Array(data), options), pattern);
        ++traps;
    }
    function reject(data, pattern) {
        fs.writeFileSync(base + "-bad.iprop", data);
        const native = spawnSync(tool("ipval"), [base + "-bad.iprop"], {encoding: "utf8"});
        assert.equal(native.status, 1, native.stderr); assert.equal(native.signal, null); assert.match(native.stderr, pattern);
        if (iprop) assert.throws(() => iprop.generate(new Uint8Array(data), {}), pattern);
        ++rejections;
    }
    function refuse(source, pattern) {
        fs.writeFileSync(base + "-error.ips", source);
        const compiled = spawnSync(tool("ipc"), [base + "-error.ips", "-o", base + "-error.iprop"], {encoding: "utf8"});
        assert.equal(compiled.status, 1, compiled.stdout); assert.match(compiled.stderr, pattern);
        ++compilerErrors;
    }
    // The red channel of every pixel, row by row, of an image whose pixels
    // hold one value in R, G and B.
    const greys = bytes => Array.from({length: bytes.length / 4}, (_, i) => {
        assert(bytes[i * 4] === bytes[i * 4 + 1] && bytes[i * 4] === bytes[i * 4 + 2], "a scalar map is grey");
        return bytes[i * 4];
    });
    function pinned(actual, expected, label) { assert.deepEqual(actual, expected, label); ++pins; }

    // The shared binding fixture: declared out of order, published by kind.
    const fixture = compile(fs.readFileSync(path.join(repo, "backends/test/binding-maps.ips"), "utf8"));
    const shared = generate(fixture);
    pinned(shared.images, KINDS.map(([, kind, name]) => ({kind, source: "authored", name})), "publication order");
    // Hand-computed bytes of its roughness, metallic, AO and emission maps.
    const row = (left, right) => [left, left, left, left, right, right, right, right];
    pinned(greys(shared.byKind.roughness), [...row(64, 255), ...row(64, 255), ...row(64, 255), 64, 64, 64, 64, 255, 192, 255, 255],
        "roughness over its white background");
    pinned(greys(shared.byKind.metallic), [0, 0, 255, 255, 0, 0, 0, 0, 0, 0, 255, 255, 0, 0, 0, 0, ...Array(15).fill(0), 128],
        "metallic over its black background");
    pinned(greys(shared.byKind.ao), [...Array(16).fill(255), ...Array(16).fill(191)], "half-covered ambient occlusion");
    const glow = [];
    for (let i = 0; i < 32; ++i) glow.push(Array.from(shared.byKind.emission.subarray(i * 4, i * 4 + 4)));
    pinned(glow.filter(pixel => pixel[0] || pixel[1] || pixel[2]), [[64, 40, 8, 255], [255, 160, 32, 255]], "emission colours");
    pinned(Buffer.from(shared.byKind.emission.subarray(13 * 4, 15 * 4)).toString("hex"), "402808ffffa020ff", "emission positions");
    // The seed moves one roughness pixel and nothing else.
    const moved = generate(fixture, {seed: 6});
    for (const [, name] of KINDS)
        assert.equal(!moved.byKind[name].equals(shared.byKind[name]), name === "roughness", "the seed and the " + name + " image");
    // A size override scales every image with the main one.
    const scaled = generate(fixture, {sizeX: 16, sizeY: 8});
    assert.deepEqual(scaled.size, {x: 16, y: 8});
    // An authored normal map wins over a derive request.
    assert.deepEqual(generate(fixture, {deriveNormal: true}).byKind, shared.byKind);
    if (iprop) {
        // The JavaScript images are owned copies, found by kind.
        const first = iprop.generate(new Uint8Array(fixture), {seed: 5});
        const kept = first.images.map(image => Buffer.from(image.data));
        iprop.generate(new Uint8Array(fixture), {seed: 6});
        assert.deepEqual(first.images.map(image => Buffer.from(image.data)), kept, "images survive a later generation");
        KINDS.forEach(([kind, name], i) => assert.equal(first.images.find(image => image.kind === kind), first.images[i], "the " + name + " image by kind"));
    }

    for (const optimize of [false, true]) {
        const flags = [...(optimize ? [] : ["--no-opt"]), "--no-compress"];
        // An empty layer publishes each map's background, the value that changes nothing.
        const empty = generate(compile(`asset t{size 2x1 ${MAPS.map(([, name], i) => `output ${name} m${i}`).join(" ")}
            draw{rect(0,0,2,1,#336699) layer x(alpha=surface.source_over){} layer y(encoding=surface.normal){}
            ${MAPS.map((entry, i) => `m${i}=${layerOf(entry)}`).join(" ")}}}`, flags));
        assert.deepEqual(empty.images.map(image => image.kind), MAPS.map(([, name]) => name), "every material map of an empty layer");
        for (const [, name] of MAPS) assert(empty.byKind[name].subarray(0, 4).equals(empty.byKind[name].subarray(4)), "a uniform " + name + " background");
        pinned(["roughness", "metallic", "ao", "emission"].map(kind => empty.byKind[kind].toString("hex")),
            ["ffffffffffffffff", "000000ff000000ff", "ffffffffffffffff", "000000ff000000ff"], "backgrounds");
        // Declared and never assigned: not published; the others still are.
        const partial = generate(compile(`asset t{size 1x1 output emission e output roughness r
            draw{layer x(alpha=surface.source_over){pixel(0,0,#808080)} r=x}}`, flags));
        pinned(partial.images.map(image => image.kind), ["roughness"], "an unassigned map is absent");
        // Without a normal output, a derived normal map comes first.
        const derived = generate(compile(`asset t{size 4x4 output ao a
            draw{rect(1,1,2,2,#fff) layer x(alpha=surface.source_over){rect(0,0,2,4,#404040)} a=x}}`, flags), {deriveNormal: true});
        pinned(derived.images.map(image => image.kind + ":" + image.source), ["normal:derived", "ao:authored"], "derived normal first");
        // A part's map, placed and mirrored in the caller's coordinates.
        fs.writeFileSync(path.join(directory, "material-map-piece.ips"), `asset piece{size 4x2 output metallic metal
            draw{rect(0,0,4,2,#888) layer m(alpha=surface.source_over){pixel(0,0,#fff)} metal=m}}`);
        const placed = generate(compile(`import piece from "material-map-piece.ips"
            asset t{size 8x4 output metallic m draw{piece.draw(seed, at={2,1}, mirror_x=1) m=piece.outputs.metal}}`, flags,
            path.join(directory, "material-map-caller")));
        const lit = greys(placed.byKind.metallic).flatMap((value, i) => value ? [[i % 8, Math.floor(i / 8)]] : []);
        pinned(lit, [[5, 1]], "a mirrored part's metallic pixel");
        // A map takes the layer of its kind; the trap names the kind.
        for (const entry of MAPS) {
            const name = entry[1];
            if (layerOf(entry) === "y")
                trap(compile(`asset t{size 2x2 output ${name} x draw{layer c(alpha=surface.source_over){pixel(0,0,#fff)} x=c}}`, flags),
                    new RegExp(name + " output needs a direction layer"));
            else
                trap(compile(`asset t{size 2x2 output ${name} x draw{layer n(encoding=surface.normal){pixel(0,0,color.normal(0.0,0.0,1.0))} x=n}}`, flags),
                    new RegExp(name + " output needs a colour layer"));
        }
    }

    // The compiler: one map of each kind, never a list, always a layer.
    for (const [, name] of MAPS) refuse(`asset t{size 1x1 output ${name} a output ${name} b draw{}}`, new RegExp(`at most one ${name} map`));
    refuse("asset t{size 1x1 output list ao a draw{}}", /resource exports cannot be lists/);
    refuse("asset t{size 1x1 output metallic m draw{layer x{pixel(0,0,#fff)} m=mask.from(x)}}", /output 'm' expects layer, got mask/);
    refuse("asset t{size 1x1 output roughness r output layer r draw{}}", /duplicate output 'r'/);
    // The kind names stay ordinary names elsewhere.
    generate(compile(`asset t{size 1x1 draw{${MAPS.map(([, name], i) => `${name}=${i + 1}`).join(" ")}
        total=${MAPS.map(([, name]) => name).join("+")} pixel(0,0,#fff)}}`));

    // Export records: the u16 at offset 10 is the image kind. A material map
    // names a layer, and an asset has at most one of each kind.
    const kinded = (data, index, kind) => { const copy = Buffer.from(data); copy.writeUInt16LE(kind, sections(copy).get(10) + 4 + index * 12 + 10); return copy; };
    const records = compile("asset t{size 1x1 output mask region output layer plain output layer other draw{}}", ["--no-opt", "--no-compress"]);
    const unknown = KINDS.length + 1;
    for (const kind of [unknown, unknown + 1, 0x20, 0x100, 0x8000, 0xffff]) reject(kinded(records, 1, kind), /unknown resource export image kind/);
    MAPS.forEach(([kind], i) => {
        reject(kinded(records, 0, kind), /a material map output must be a layer export/);
        reject(kinded(kinded(records, 1, kind), 2, kind), /more than one material map of a kind/);
        // Two kinds on two layers are fine, and an unwritten image slot publishes nothing.
        pinned(generate(kinded(kinded(records, 1, kind), 2, MAPS[(i + 1) % MAPS.length][0])).images, [], "unwritten image slots");
    });
    // The module still generates after traps and malformed files.
    assert.deepEqual(generate(fixture).byKind, shared.byKind, "the fixture after failures");
    return {generations, images, pins, traps, rejections, compilerErrors, wasm: Boolean(iprop)};
}
module.exports = {run};
if (require.main === module) {
    const os = require("node:os"), scratch = fs.mkdtempSync(path.join(os.tmpdir(), "iprop-material-map-"));
    const root = path.resolve(process.argv[2] || "build/tools"), tool = name => path.join(root, name + (process.platform === "win32" ? ".exe" : ""));
    try { console.log(JSON.stringify(run(null, tool, scratch))); } finally { fs.rmSync(scratch, {recursive: true, force: true}); }
}
