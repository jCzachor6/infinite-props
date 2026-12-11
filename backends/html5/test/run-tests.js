// run-tests.js — the Node conformance runner for the WASM backend.
//
//   node test/run-tests.js [path-to-wasm-build-dir] [path-to-native-tools]
//
// Requires the emscripten build, native ipa/ipc/ipgen tools and the test
// assets prepared by prepare.sh. Python prepares the common binding fixtures.
// Exits 0 on success, 1 on failure.

"use strict";

const fs = require("fs");
const path = require("path");

const root = path.join(__dirname, "..");
const buildDir = path.resolve(process.cwd(), process.argv[2] || path.join(root, "../../build/wasm"));
const toolsDir = path.resolve(process.cwd(), process.argv[3] || path.join(root, "../../build/tools"));

function report(value) {
    if (process.env.IPROP_CONFORMANCE_REPORT_DIR) {
        const directory = process.env.IPROP_CONFORMANCE_REPORT_DIR;
        fs.mkdirSync(directory, { recursive: true });
        fs.writeFileSync(path.join(directory, "conformance.json"), JSON.stringify(value, null, 2) + "\n");
    }
}

async function main() {
    const createModule = require(path.join(buildDir, "iprop.js"));
    const Module = await createModule({ locateFile: function () { return path.join(buildDir, "iprop.wasm"); } });
    const api = require(path.join(root, "js", "api.js"))(() => Promise.resolve(Module));

    const iprop = await api.create(path.join(buildDir, "iprop.wasm"));
    const publishCorpus = process.env.IPROP_PIXEL_CORPUS_DIR
        ? require("./pixel-corpus.js").record(iprop, process.env.IPROP_PIXEL_CORPUS_DIR) : null;
    const conformance = require(path.join(__dirname, "conformance.js"));

    const fetchBytes = async function (name) {
        const buffer = await fs.promises.readFile(path.join(__dirname, "assets", name));
        return new Uint8Array(buffer.buffer, buffer.byteOffset, buffer.byteLength);
    };

    const result = await conformance.run(iprop, fetchBytes);
    // Source builds include an internal-core test executable; the web SDK
    // deliberately ships only iprop.js/iprop.wasm and the ordinary JS API.
    const geometryProbe=path.join(buildDir,"geometry_representation_probe.js");
    const voronoiProbe=path.join(buildDir,"voronoi_probe.js");
    const contoursProbe=path.join(buildDir,"contours_probe.js");
    const regionsProbe=path.join(buildDir,"regions_probe.js");
    const gapBevelProbe=path.join(buildDir,"gap_bevel_probe.js");
    const dynamicPartsProbe=path.join(buildDir,"dynamic_parts_probe.js");
    const partExportsProbe=path.join(buildDir,"part_exports_probe.js");
    const native = require("./native-conformance.js").run(iprop, toolsDir,
        {...(fs.existsSync(geometryProbe)?{wasm:geometryProbe}:{}),
         ...(fs.existsSync(voronoiProbe)?{voronoiWasm:voronoiProbe}:{}),
         ...(fs.existsSync(contoursProbe)?{contoursWasm:contoursProbe}:{}),
         ...(fs.existsSync(regionsProbe)?{regionsWasm:regionsProbe}:{}),
         ...(fs.existsSync(gapBevelProbe)?{gapBevelWasm:gapBevelProbe}:{}),
         ...(fs.existsSync(dynamicPartsProbe)?{dynamicPartsWasm:dynamicPartsProbe}:{}),
         ...(fs.existsSync(partExportsProbe)?{partExportsWasm:partExportsProbe}:{})});
    const executionLimits = require("./execution-limits-conformance.js");
    const tool = name => path.join(toolsDir, name + (process.platform === "win32" ? ".exe" : ""));
    const cancellation = executionLimits.run(iprop, tool);
    const worker = await executionLimits.workerCancellation(iprop, tool);
    const compression = require("./compression-conformance.js").run(iprop, toolsDir);
    report({ passed: result.passed && native.passed, golden: result, native, compression, executionLimits: { ...cancellation, worker } });
    if (result.passed && native.passed) {
        console.log("conformance: PASS (" + conformance.GOLDEN.length + " entries)");
        console.log("native/WASM compression: PASS (" + compression.images + " exact current images; " + compression.rejections + " matching rejected envelopes)");
        console.log("native/WASM: PASS (" + native.comparisons +
                    " pixel-exact images and structured outputs; native pins verified)");
        console.log("native/WASM runtime errors: PASS (" + native.trapComparisons +
                    " matching trap reasons)");
        console.log("native/WASM vector boundaries: PASS (" + native.vectorComparisons +
                    " bit-exact results)");
        console.log("native/WASM vector overloads: PASS (" + native.vectorOverloads.signatures + " signatures; " +
            native.vectorOverloads.comparisons + " exact generations; " + native.vectorOverloads.traps + " matching traps)");
        console.log("native/WASM color boundaries: PASS (" + native.colorComparisons +
                    " exact RGBA results)");
        console.log("native/WASM 0.7 math: PASS (" + native.mathComparisons +
                    " boundary bits, traps, version gates and archived-format rejections)");
        console.log("native/WASM asset constants: PASS (" + native.constantOverloads +
                    " eligible overloads; " + native.constantComparisons +
                    " exact generations, 8 compiler configurations and IPA/IPDIS)");
        console.log("native/WASM collections: PASS (" + native.collections.comparisons +
            " exact generations; " + native.collections.traps + " matching traps; " +
            native.collections.rejections + " malformed/version rejections)");
        console.log("native/WASM samplers: PASS (" + native.samplers.comparisons +
            " exact generations; " + native.samplers.traps + " matching traps; " +
            native.samplers.rejections + " malformed/version rejections)");
        console.log("native/WASM steppers: PASS (" + native.steppers.comparisons +
            " exact generations; " + native.steppers.pins + " independent pins; " + native.steppers.traps +
            " matching traps; " + native.steppers.rejections + " malformed/version rejections)");
        console.log("native/WASM list methods: PASS (" + native.listMethods.signatures + " signatures; " +
            native.listMethods.comparisons + " exact generations; " + native.listMethods.pins + " independent pins; " +
            native.listMethods.traps + " matching traps; " + native.listMethods.rejections + " malformed/version rejections)");
        console.log("native/WASM sampling palettes: PASS (" + native.samplingPalettes.comparisons +
            " exact generations; " + native.samplingPalettes.traps + " matching traps; " +
            native.samplingPalettes.rejections + " malformed/version rejections)");
        console.log("native/WASM point distributions: PASS (" + native.pointDistributions.comparisons +
            " exact generations; " + native.pointDistributions.traps + " matching traps; " +
            native.pointDistributions.rejections + " malformed/version rejections)");
        console.log("native/WASM density: PASS (" + native.density.comparisons +
            " exact generations; " + native.density.vectors + " independent vectors; " +
            native.density.traps + " matching traps; " + native.density.rejections + " malformed/version rejections)");
        console.log("native/WASM surfaces: PASS (" + native.surfaces.comparisons +
            " exact generations; " + native.surfaces.pins + " preserved-tool pins; " +
            native.surfaces.traps + " matching traps; " + native.surfaces.rejections + " malformed/version rejections)");
        console.log("native/WASM source-over: PASS (" + native.sourceOver.comparisons +
            " exact generations; " + native.sourceOver.pins + " independent pins; " + native.sourceOver.alpha_pairs +
            " alpha pairs; " + native.sourceOver.traps + " matching traps; " + native.sourceOver.rejections + " malformed/version rejections)");
        console.log("native/WASM masks: PASS (" + native.masks.comparisons +
            " exact generations; " + native.masks.pins + " independent pins; " + native.masks.coverage_pairs +
            " coverage pairs; " + native.masks.traps + " matching traps; " + native.masks.rejections + " malformed/version rejections)");
        console.log("native/WASM resource exports: PASS (" + native.resourceExports.comparisons +
            " exact generations; " + native.resourceExports.pins + " independent pins; " +
            native.resourceExports.traps + " matching traps; " + native.resourceExports.rejections + " malformed/version rejections)");
        console.log("native/WASM blur: PASS (" + native.blur.comparisons + " exact generations; " + native.blur.pins +
            " independent 2D pins; " + native.blur.traps + " matching traps; " + native.blur.rejections + " malformed/version rejections)");
        console.log("native/WASM 0.8 compatibility: PASS (" + native.compatibilityV08.generations +
            " frozen/reference generations; " + native.compatibilityV08.traps + " matching traps; " +
            native.compatibilityV08.compilerErrors + " constant diagnostics)");
        console.log("native/WASM noise: PASS (" + native.noise.vectors + " independent vectors; " +
            native.noise.generations + " exact generations; " + native.noise.traps + " matching traps; " +
            native.noise.compilerErrors + " constant diagnostics; " + native.noise.rejections + " bytecode rejections)");
        console.log("native/WASM noise masks: PASS (" + native.noiseMasks.vectors + " independent A8 images; " +
            native.noiseMasks.generations + " exact generations; " + native.noiseMasks.traps + " matching traps; " +
            native.noiseMasks.rejections + " bytecode rejections)");
        console.log("native/WASM geometry: PASS (" + native.geometry.types + " distinct handles; " +
            native.geometry.vectors + " independent topology/metadata vectors; " + native.geometry.generations +
            " exact generations; " + native.geometry.traps + " matching traps; " + native.geometry.rejections + " bytecode rejections; core probes native=" +
            native.geometry.nativeRepresentation + ", WASM=" + native.geometry.wasmRepresentation + ")");
        console.log("native/WASM contours: PASS (" + native.contours.vectors + " reference vectors; " +
            native.contours.generations + " exact generations; " + native.contours.traps + " matching traps; " +
            native.contours.rejections + " bytecode rejections; complete-topology probes native=" +
            native.contours.nativeRepresentation + ", WASM=" + native.contours.wasmRepresentation + ")");
        console.log("native/WASM Voronoi: PASS (" + native.voronoi.vectors + " reference vectors; " +
            native.voronoi.generations + " exact generations; " + native.voronoi.traps + " matching traps; " +
            native.voronoi.rejections + " bytecode rejections; complete-topology probes native=" +
            native.voronoi.nativeRepresentation + ", WASM=" + native.voronoi.wasmRepresentation + ")");
        console.log("native/WASM regions: PASS (" + native.regions.vectors + " vectors; " +
            native.regions.generations + " exact generations; " + native.regions.traps + " matching traps; " +
            native.regions.rejections + " bytecode rejections; complete-topology probes native=" +
            native.regions.nativeRepresentation + ", WASM=" + native.regions.wasmRepresentation + ")");
        console.log("native/WASM gaps/bevels: PASS (" + native.gapBevel.vectors + " vectors; " +
            native.gapBevel.generations + " exact generations; " + native.gapBevel.traps + " matching traps; " +
            native.gapBevel.rejections + " bytecode rejections; complete-topology probes native=" +
            native.gapBevel.nativeRepresentation + ", WASM=" + native.gapBevel.wasmRepresentation + ")");
        console.log("native/WASM dynamic parts: PASS (" + native.dynamicParts.vectors + " vectors; " +
            native.dynamicParts.generations + " exact generations; " + native.dynamicParts.traps + " matching traps; " +
            native.dynamicParts.rejections + " bytecode rejections; core native=" + native.dynamicParts.internalNative +
            ", WASM=" + native.dynamicParts.internalWasm + ")");
        console.log("native/WASM part exports: PASS (" + native.partExports.generations + " full typed generations; " +
            native.partExports.nativeWasmPairs + " complete pairs; " + native.partExports.traps + " traps; " +
            native.partExports.rejections + " bytecode rejections; checked C API=" + native.partExports.checkedCapi +
            "; core native=" + native.partExports.internalNative + ", WASM=" + native.partExports.internalWasm + ")");
        console.log("native/WASM normal maps: PASS (" + native.normalMaps.vectors + " independent vectors; " +
            native.normalMaps.generations + " exact generations; " + native.normalMaps.probePairs + " public C entry comparisons; " +
            native.normalMaps.orientations + " part orientations; " + native.normalMaps.traps + " matching traps; " +
            native.normalMaps.rejections + " bytecode rejections)");
        console.log("native/WASM material maps: PASS (" + native.materialMaps.pins + " hand-computed pins; " +
            native.materialMaps.generations + " exact generations with " + native.materialMaps.images + " auxiliary images; " +
            native.materialMaps.traps + " matching traps; " + native.materialMaps.compilerErrors + " compiler errors; " +
            native.materialMaps.rejections + " record rejections)");
        console.log("native/WASM named seeds: PASS (" + native.namedSeeds.vectors + " independent vectors; " +
            native.namedSeeds.checked + " exact seeds; " + native.namedSeeds.generations + " exact generations; " +
            native.namedSeeds.rejections + " bytecode rejections)");
        console.log("public WASM shared part fixtures: PASS (" + native.partExports.sharedBindingScenes + " complete C++/C scenes and independent lifetime)");
        console.log("native/WASM cancellation: PASS (" + cancellation.pipelines + " pipelines; " + cancellation.nativePairs +
            " exact C/WASM pixel and output pairs; " + cancellation.cancellations + " cancelled; worker cancellation inside noise.mask)");
        if (publishCorpus) publishCorpus();
        process.exit(0);
    }
    for (const failure of result.failures.concat(native.failures)) {
        console.error("conformance: FAIL - " + failure);
    }
    process.exit(1);
}

main().catch(function (error) {
    report({ passed: false, error: error.message, stack: error.stack });
    console.error("conformance: ERROR - " + error.stack);
    process.exit(1);
});
