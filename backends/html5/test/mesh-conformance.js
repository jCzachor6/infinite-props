// Mesh regions through the JS API (spec format §37, docs/c-api-mesh.md): the
// contract of backends/test/binding-mesh.ips, a generation through two
// half-image quads with pinned pixels, and the argument errors.
"use strict";
const assert = require("node:assert/strict"), fs = require("node:fs"), path = require("node:path");
const {execFileSync} = require("node:child_process");

// Two triangles over global u in [x0, x1], carrying the region's whole canvas.
function quad(first, x0, x1) {
    return {
        uvs: [x0, 0, x1, 0, x1, 1, x0, 0, x1, 1, x0, 1],
        region: {triangles: [first, first + 1], uvs: [0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1]},
    };
}

function hostMesh() {
    const left = quad(0, 0, 0.5), right = quad(2, 0.5, 1);
    return {
        indices: Uint32Array.from({length: 12}, (_, i) => i),
        uvs: Float32Array.from([...left.uvs, ...right.uvs]),
        regions: [{name: "left", ...left.region}, {name: "right", ...right.region}],
    };
}

function run(iprop, tool, directory) {
    const repo = path.resolve(__dirname, "../../..");
    const file = path.join(directory, "binding-mesh.iprop");
    execFileSync(tool("ipc"), [path.join(repo, "backends/test/binding-mesh.ips"), "-o", file], {stdio: "pipe"});
    const bytes = new Uint8Array(fs.readFileSync(file));
    let checks = 0;
    const check = (actual, expected, label) => { assert.deepEqual(actual, expected, label); ++checks; };

    check(iprop.meshContract(bytes), {
        regions: [{name: "left", optional: false}, {name: "right", optional: true}],
        draws: [{region: 0, width: 0, height: 0}, {region: 1, width: 2, height: 2}],
    }, "the contract");
    const plain = path.join(directory, "binding-mesh-plain");
    fs.writeFileSync(plain + ".ips", "asset plain {\n  size 2x2\n  draw { rect(0, 0, 2, 2, #ffffff) }\n}\n");
    execFileSync(tool("ipc"), [plain + ".ips", "-o", plain + ".iprop"], {stdio: "pipe"});
    const plainBytes = new Uint8Array(fs.readFileSync(plain + ".iprop"));
    check(iprop.meshContract(plainBytes), null, "no contract");

    const result = iprop.generate(bytes, {seed: 3, mesh: hostMesh()});
    const rough = result.images.find(image => image.kind === iprop.IMAGE_ROUGHNESS);
    check([result.width, result.height, Boolean(rough)], [8, 4, true], "the image and its roughness map");
    for (let y = 0; y < 4; ++y)
        for (let x = 0; x < 8; ++x) {
            const at = (y * 8 + x) * 4;
            check([...result.data.subarray(at, at + 4)], x < 4 ? [255, 0, 0, 255] : [0, 255, 0, 255], `pixel ${x},${y}`);
            check([...rough.data.subarray(at, at + 4)], x < 4 ? [0x40, 0x40, 0x40, 255] : [255, 255, 255, 255], `roughness ${x},${y}`);
        }
    // The optional region may be left out; derived normals combine with a mesh.
    const partial = hostMesh();
    partial.regions.pop();
    const half = iprop.generate(bytes, {mesh: partial, deriveNormal: true});
    check([half.data[3], half.data[(8 + 6) * 4 + 3], Boolean(half.normal)], [255, 0, true], "the optional region left out");

    const refused = (options, pattern, label, program = bytes) => {
        assert.throws(() => iprop.generate(program, options), pattern, label);
        ++checks;
    };
    refused({}, /mesh region 'left' is required but was not supplied/, "no mesh");
    refused({mesh: hostMesh()}, /does not enable mesh_regions/, "a mesh for a program without a contract", plainBytes);
    const odd = hostMesh(); odd.uvs = odd.uvs.slice(1);
    refused({mesh: odd}, /two numbers per index/, "global UVs that are not two per index");
    const overlap = hostMesh(); overlap.uvs.set(quad(2, 0, 0.5).uvs, 12);
    refused({mesh: overlap}, /cover the same atlas texel/, "two triangles over one texel");
    refused({mesh: {indices: [], uvs: []}}, /mesh.regions must be an array/, "no regions");
    refused({mesh: [1]}, /mesh must be an object/, "an array for a mesh");
    for (const bad of [-1, 1.5, NaN, Infinity, 2 ** 32]) {
        const wrong = hostMesh(); wrong.regions[0].triangles = [0, bad];
        refused({mesh: wrong}, /whole numbers in 0\.\.4294967295/, "triangle " + bad);
        const index = hostMesh(); index.indices = Array.from(index.indices); index.indices[5] = bad;
        refused({mesh: index}, /whole numbers in 0\.\.4294967295/, "index " + bad);
    }
    refused({mesh: {indices: [], uvs: [], regions: null}}, /mesh.regions must be an array/, "null regions");
    refused({mesh: {indices: [], uvs: [], regions: [null]}}, /mesh regions must be objects/, "a null region");
    refused({mesh: {indices: [], uvs: [], regions: [undefined]}}, /mesh regions must be objects/, "an undefined region");
    // The module still generates after the errors.
    check([...iprop.generate(bytes, {mesh: hostMesh()}).data.subarray(0, 4)], [255, 0, 0, 255], "after the errors");
    // A draw's blend decides what the empty image keeps of a translucent canvas.
    for (const [blend, pixel] of [[", blend = surface.source_over", [169, 117, 86, 25]], ["", [16, 11, 8, 0]]]) {
        const veil = path.join(directory, "binding-mesh-veil");
        fs.writeFileSync(veil + ".ips", "enable mesh_regions\nasset veil {\n  size 8x4\n  input mesh { region left }\n" +
            `  draw(left${blend}) {\n    layer tint(alpha = surface.source_over) { rect(0, 0, 8, 4, #a9755619) }\n` +
            "    surface.paint(tint, blend = surface.source_over)\n  }\n}\n");
        execFileSync(tool("ipc"), [veil + ".ips", "-o", veil + ".iprop"], {stdio: "pipe"});
        const veiled = iprop.generate(new Uint8Array(fs.readFileSync(veil + ".iprop")), {mesh: hostMesh()});
        check([...veiled.data.subarray(0, 4)], pixel, "a translucent region with" + (blend ? "" : "out") + " a blend");
    }
    return {checks};
}

module.exports = {run};
