// iprop.js — the browser-facing API around the WASM module.
//
//   const iprop = await Iprop.create("iprop.wasm");
//   const bytes = await (await fetch("portrait.iprop")).arrayBuffer();
//   const result = iprop.generate(new Uint8Array(bytes), { seed: 7 });
//   const glow = iprop.generate(bytes, { seed: 7, uniforms: { renderLayer: 1, magic: "#33ccff" } });
//   iprop.drawToCanvas(canvas, result);
//
// `uniforms` maps declared input names to numbers (u32, f32) or "#RRGGBB" /
// "#RRGGBBAA" colour strings, like `ipgen --uniform`; omitted inputs keep
// their declared defaults.
// generate() returns { width, height, data (Uint8Array RGBA), outputs, ... }.
// load(bytes) keeps a program for many images: { generate(options),
// meshContract(), free() }. generate(bytes) keeps the last one loaded, too.
// `data` is a copy, so results stay valid across calls.
// `signal` (an AbortSignal) or `cancelFlag` (an Int32Array in shared memory)
// cancels a generation while it runs.
// `images` lists the images published beside the main one and `normal` is the
// normal map among them, or null. `deriveNormal: true` asks the runtime to
// derive one for a prop that publishes none. Material maps follow the normal
// map in kind order (IMAGE_ROUGHNESS, IMAGE_METALLIC, IMAGE_AO,
// IMAGE_EMISSION); find one with
// `result.images.find(image => image.kind === iprop.IMAGE_ROUGHNESS)`.
// `mesh` paints the regions of a program that enables mesh_regions:
// { indices, uvs, regions: [{ name, triangles, uvs }] } with three indices per
// triangle, one (u, v) per index, and per region its triangles' places in the
// index buffer with six local UVs each. meshContract(bytes) lists what the
// program declares: { regions: [{name, optional}], draws: [{region, width,
// height}] }, or null.

(function (root, factory) {
    if (typeof module === "object" && module.exports) {
        // Node: export the factory; the runner supplies the module.
        module.exports = factory;
    } else {
        // Browser: the emscripten build exposes createIpropModule globally.
        root.Iprop = factory(root.createIpropModule);
    }
})(typeof self !== "undefined" ? self : this, function (createModule) {
    // Auxiliary image tags of the C API. The image kinds are numbered from 1
    // in this order and exported as IMAGE_<NAME>.
    const IMAGE_KINDS = ["NORMAL", "ROUGHNESS", "METALLIC", "AO", "EMISSION", "TRANSMISSION", "SUBSURFACE", "THICKNESS", "CLEARCOAT", "CLEARCOAT_ROUGHNESS", "SPECULAR", "ANISOTROPY"];
    const NORMAL = 1, AUTHORED = 1, DERIVED = 2;

    function create(wasmUrl) {
        return createModule({ locateFile: function () { return wasmUrl; } })
            .then(function (Module) {
                function generate(fileBytes, inputs) {
                    inputs = inputs || {};
                    const allowed = new Set(["seed", "sizeX", "sizeY", "uniforms", "signal", "cancelFlag", "deriveNormal", "mesh"]);
                    for (const name of Object.keys(inputs)) {
                        if (!allowed.has(name)) throw new Error("unknown generation option '" + name + "'");
                    }
                    const args = [
                        fileBytes,
                        inputs.seed >>> 0 || 0,
                        inputs.sizeX >>> 0 || 0,
                        inputs.sizeY >>> 0 || 0];
                    const controls = ["signal", "cancelFlag"];
                    const controlled = controls.some(name => Object.prototype.hasOwnProperty.call(inputs, name));
                    const derive = inputs.deriveNormal != null && inputs.deriveNormal !== false;
                    const meshed = inputs.mesh != null;
                    if (controlled || derive || meshed) {
                        args.push(inputs.uniforms);
                        const execution = {};
                        for (const name of controls) if (inputs[name] !== undefined) execution[name] = inputs[name];
                        args.push(controlled ? execution : undefined);
                        if (derive || meshed) args.push(derive ? inputs.deriveNormal : null);
                        if (meshed) args.push(inputs.mesh);
                    } else if (inputs.uniforms) args.push(inputs.uniforms);
                    const result = Module.generate.apply(Module, args);
                    const images = result.images || [];
                    return {
                        width: result.width,
                        height: result.height,
                        data: new Uint8Array(result.data),
                        outputs: result.outputs,
                        resources: result.resources,
                        rowStride: result.rowStride,
                        pixelFormat: result.pixelFormat,
                        alphaMode: result.alphaMode,
                        storageOrigin: result.storageOrigin,
                        images: images,
                        normal: images.find(image => image.kind === NORMAL) || null,
                    };
                }

                function drawToCanvas(canvas, result) {
                    canvas.width = result.width;
                    canvas.height = result.height;
                    const clamped = new Uint8ClampedArray(
                        result.data.buffer, result.data.byteOffset, result.data.byteLength);
                    const context = canvas.getContext("2d");
                    context.putImageData(
                        new ImageData(clamped, result.width, result.height), 0, 0);
                }

                function meshContract(fileBytes) { return Module.meshContract(fileBytes); }

                function load(fileBytes) {
                    const program = Module.load(fileBytes);
                    return {
                        generate: function (inputs) { return generate(program, inputs); },
                        meshContract: function () { return meshContract(program); },
                        free: function () { program.free(); },
                    };
                }

                const api = { generate: generate, load: load, drawToCanvas: drawToCanvas, meshContract: meshContract,
                    SOURCE_AUTHORED: AUTHORED, SOURCE_DERIVED: DERIVED };
                IMAGE_KINDS.forEach(function (name, i) { api["IMAGE_" + name] = i + 1; });
                return api;
            });
    }

    return { create: create };
});
