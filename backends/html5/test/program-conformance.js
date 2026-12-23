// Programs loaded once, and the pool of workers that generates from them.
"use strict";
const assert = require("node:assert/strict");
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const { pathToFileURL } = require("node:url");
const { Worker } = require("node:worker_threads");

// A browser's Worker over Node's: a classic script with importScripts.
class BrowserWorker {
    constructor(url, options) {
        this.worker = new Worker(`
            const { parentPort, workerData } = require("node:worker_threads"), fs = require("node:fs"), vm = require("node:vm");
            delete globalThis.module; // which evaluated code has, and a browser does not
            Object.assign(globalThis, { self: globalThis, require, name: workerData.name, location: { href: workerData.url },
                postMessage: (message, transfer) => parentPort.postMessage(message, transfer),
                importScripts: (...urls) => urls.forEach(url => vm.runInThisContext(fs.readFileSync(new URL(url), "utf8"))) });
            parentPort.on("message", data => globalThis.onmessage({ data }));
            importScripts(workerData.url);`, { eval: true, workerData: { url, name: options.name } });
        this.worker.on("message", data => this.onmessage({ data }));
        this.worker.on("error", error => this.onerror(error));
    }
    postMessage(message, transfer) { this.worker.postMessage(message, transfer); }
    terminate() { this.worker.terminate(); }
}

const failure = action => { try { action(); } catch (error) { return error; } return assert.fail("expected an error"); };
const described = error => ({ message: error.message, ...error });

async function run(iprop, wasmDirectory, files) {
    let images = 0;
    // The same image whether the bytes are passed every time or loaded once,
    // while other programs come and go.
    const programs = files.map(bytes => iprop.load(bytes));
    const expected = files.map(bytes => [0, 1, 2, 3].map(seed => iprop.generate(bytes, { seed })));
    for (const seed of [3, 0, 2, 1]) programs.forEach((program, i) => {
        assert.deepEqual(program.generate({ seed }), expected[i][seed]);
        assert.deepEqual(program.meshContract(), iprop.meshContract(files[i]));
        ++images;
    });
    // Changed bytes are another program, also in the same array.
    const reused = new Uint8Array(files[0]);
    iprop.generate(reused, { seed: 1 });
    reused.fill(0);
    const invalid = described(failure(() => iprop.generate(reused, { seed: 1 })));
    assert.deepEqual(described(failure(() => iprop.load(reused))), invalid);
    assert.equal(invalid.status, 2);
    assert.deepEqual(iprop.generate(files[0], { seed: 1 }), expected[0][1]);
    // A getter among the inputs may replace the program kept from the last call.
    const nested = { get hue() { iprop.generate(files[1], { seed: 1 }); return 0; } };
    assert.deepEqual(iprop.generate(files[2], { seed: 1, uniforms: nested }), iprop.generate(files[2], { seed: 1, uniforms: { hue: 0 } }));
    programs[0].free();
    programs[0].free();
    assert.match(failure(() => programs[0].generate({ seed: 1 })).message, /freed/);
    assert.deepEqual(programs[1].generate({ seed: 1 }), expected[1][1]);
    programs.forEach(program => program.free());

    const directory = fs.mkdtempSync(path.join(os.tmpdir(), "iprop-pool-"));
    const browserWorker = globalThis.Worker;
    globalThis.Worker = BrowserWorker;
    let pool;
    try {
        for (const file of [path.join(__dirname, "../js/pool.js"), path.join(__dirname, "../js/api.js"), path.join(wasmDirectory, "iprop.js"), path.join(wasmDirectory, "iprop.wasm")])
            fs.copyFileSync(file, path.join(directory, path.basename(file)));
        pool = require("../js/pool.js").create({ workers: 3, base: pathToFileURL(directory + path.sep).href });
        const pooled = files.map(bytes => pool.load(bytes)), bad = pool.load(reused);
        const jobs = [0, 1, 2, 3].flatMap(seed => pooled.map((program, i) => program.generate({ seed }).then(result => assert.deepEqual(result, expected[i][seed]))));
        const aborted = new AbortController();
        const dropped = assert.rejects(pooled[0].generate({ seed: 1, signal: aborted.signal }), /no longer needed/);
        aborted.abort(new Error("no longer needed"));
        pooled[1].free(); // its jobs still finish
        await Promise.all(jobs);
        images += jobs.length;
        await dropped;
        await assert.rejects(pooled[1].generate(), /freed/);
        for (let i = 0; i < 2; ++i) await assert.rejects(bad.generate({ seed: 1 }), error => (assert.deepEqual(described(error), invalid), true));
        await assert.rejects(pooled[0].generate({ sed: 1 }), /unknown generation option 'sed'/);
        await assert.rejects(pooled[0].generate({ uniforms: { f: () => {} } })); // cannot be sent
        assert.deepEqual(await pooled[0].generate({ seed: 2 }), expected[0][2]);
        const late = pooled[0].generate({ seed: 3 });
        pool.close();
        await assert.rejects(late, /closed/);
        await assert.rejects(pooled[0].generate(), /closed/);
    } finally {
        if (pool) pool.close();
        globalThis.Worker = browserWorker;
        fs.rmSync(directory, { recursive: true, force: true });
    }
    return { images: images };
}
module.exports = { run };
