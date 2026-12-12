"use strict";
const { test } = require("node:test");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const { spawnSync } = require("node:child_process");
const { inflateSync } = require("node:zlib");

const root = path.resolve(__dirname, "../..");
const compiler = process.env.IPROP_COMPILER || path.join(root, "build/tools/ipc");
const tool = name => path.join(path.dirname(compiler), name + (compiler.endsWith(".exe") ? ".exe" : ""));

function run(binary, args) {
    const result = spawnSync(binary, args, { encoding: "utf8" });
    assert.equal(result.status, 0, result.stderr || String(result.error));
    return result.stdout;
}

function expanded(bytes) {
    if (!(bytes.readUInt32LE(8) & 2)) return bytes;
    const plain = inflateSync(bytes.subarray(24));
    assert.equal(plain.length, bytes.readUInt32LE(20));
    return plain;
}

function hasDebug(bytes) {
    const plain = expanded(bytes);
    let debugSection = false;
    for (let i = 0; i < plain.readUInt32LE(12); ++i) {
        if (plain.readUInt32LE(20 + 12 * i) === 4) debugSection = true;
    }
    const debug = Boolean(plain.readUInt32LE(8) & 1);
    assert.equal(debug, debugSection);
    assert.equal(Boolean(bytes.readUInt32LE(8) & 1), debug);
    return debug;
}

test("production defaults preserve execution and debug remains explicitly available", () => {
    const dir = fs.mkdtempSync(path.join(os.tmpdir(), "iprop-production-"));
    const source = path.join(root, "examples/portrait.ips");
    let counter = 0;
    const compile = flags => {
        const file = path.join(dir, String(counter++) + ".iprop");
        run(compiler, [source, "-o", file, ...flags]);
        return { file, bytes: fs.readFileSync(file) };
    };
    try {
        const production = compile([]);
        const plain = compile(["--no-compress"]);
        const debug = compile(["--debug"]);
        const debugPlain = compile(["--debug", "--no-compress"]);
        assert.equal(hasDebug(production.bytes), false);
        assert.equal(hasDebug(debug.bytes), true);
        assert.equal(production.bytes.readUInt32LE(8) & 2, 2);
        assert.equal(plain.bytes.readUInt32LE(8) & 2, 0);
        assert.deepEqual(expanded(production.bytes), plain.bytes);
        assert.deepEqual(expanded(debug.bytes), debugPlain.bytes);
        assert.ok(production.bytes.length < plain.bytes.length);
        assert.ok(plain.bytes.length < debugPlain.bytes.length);
        for (const flags of [["--strip"], ["--debug", "--strip"], ["--no-compress", "--compress"]]) {
            assert.deepEqual(compile(flags).bytes, production.bytes);
        }
        assert.deepEqual(compile(["--strip", "--debug"]).bytes, debug.bytes);
        assert.deepEqual(compile(["--compress", "--no-compress"]).bytes, plain.bytes);
        assert.match(run(tool("ipdis"), [debug.file, "--source"]), /; line [1-9]/);
        assert.doesNotMatch(run(tool("ipdis"), [production.file, "--source"]), /; line [1-9]/);
        const results = [production, plain, debug, debugPlain].map(({ file }, i) => {
            const png = path.join(dir, i + ".png");
            const meta = JSON.parse(run(tool("ipgen"), [file, "--seed", "26", "--float-bits", "-o", png]));
            return { meta, pixels: fs.readFileSync(png) };
        });
        for (const result of results.slice(1)) assert.deepEqual(result, results[0]);
    } finally { fs.rmSync(dir, { recursive: true, force: true }); }
});
