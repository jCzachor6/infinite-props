"use strict";
// A real generation pipeline through the public C entry, ipgen and WASM: equal
// pixels and outputs, structured cancellation and recovery, repeated and invalid
// signals, and a worker cancelling a running call.
const assert = require("node:assert/strict"), fs = require("node:fs"), path = require("node:path"), os = require("node:os");
const {execFileSync} = require("node:child_process");
const {Worker} = require("node:worker_threads");
const {decodePng}=require("./png.js");
const {instructions}=require("./harness.js");
const repo = path.resolve(__dirname, "../../..");
const cases = [{name: "capture", source: "asset Cancelled { size 64x64 output point state draw { layer image(alpha=surface.source_over) { pixel(0,0,#abc) }; surface.paint(image); state = {unit(), unit()} } }"}];
function hash(bytes) {
    let result = 14695981039346656037n;
    for (const byte of bytes) result = BigInt.asUintN(64,(result ^ BigInt(byte))*1099511628211n);
    return result.toString(16);
}
function compile(tool, directory, name, source) {
    fs.mkdirSync(directory,{recursive:true});
    const file = path.join(directory,name.replace(/\W+/g,"-"));
    fs.writeFileSync(file+".ips",source);
    execFileSync(tool("ipc"),[file+".ips","--no-opt","--no-compress","-o",file+".iprop"],{stdio:"pipe"});
    return {file:file+".iprop",bytes:fs.readFileSync(file+".iprop")};
}
function cancelled(action) {
    assert.throws(action,e => e.reason === 3016 && e.stage === 4,"structured cancellation");
}
// Outputs in the C probe's shape: [kind, list, count, [value bits...]].
const KINDS=["point","rect","circle"],KEYS=[["x","y"],["x","y","w","h"],["x","y","r"]];
const wasmOutputs=result=>result.outputs.map(o=>[o.kind,o.isList?1:0,o.count,o.valueBits.flatMap(v=>KEYS[o.kind].map(k=>v[k]))]);
const toolOutputs=outputs=>outputs.map(o=>{const kind=KINDS.indexOf(o.kind);
    return [kind,o.list?1:0,o.values.length,o.values.flatMap(v=>KEYS[kind].map(k=>v[k]))];});
function run(iprop, tool, directory, options={}) {
    const owned = !directory;
    directory = directory || fs.mkdtempSync(path.join(os.tmpdir(),"iprop-cancel-"));
    const probe = options.native || path.resolve(path.dirname(tool("ipc")),"../tests/execution_limits_probe"+(process.platform==="win32"?".exe":""));
    if(options.native) assert(fs.existsSync(probe),"requested public C generation probe exists");
    const hasNative = fs.existsSync(probe);
    let toolPairs=0, nativePairs=0, cancellations=0, recoveries=0, repeatedCancellations=0;
    try {
        for(const item of cases) {
            const {file,bytes}=compile(tool,directory,item.name,item.source);
            const reference=hasNative?JSON.parse(execFileSync(probe,[file],{encoding:"utf8"})):null;
            if(reference) {
                assert.equal(reference.status,0,item.name);
                const png=file.replace(/\.iprop$/,".png");
                const native=JSON.parse(execFileSync(tool("ipgen"),[file,"--seed","26","--float-bits","-o",png],{encoding:"utf8"}));
                assert.equal(hash(decodePng(fs.readFileSync(png)).data),reference.rgbaHash,item.name+" C entry and ipgen pixels");
                assert.deepEqual(toolOutputs(native.outputs),reference.outputs,item.name+" C entry and ipgen outputs");
                ++toolPairs;
            }
            if(iprop) {
                const plain=iprop.generate(bytes,{seed:26});
                if(reference) {
                    assert.equal(hash(plain.data),reference.rgbaHash,item.name+" C/WASM pixels");
                    assert.deepEqual(wasmOutputs(plain),reference.outputs,item.name+" C/WASM outputs");
                    ++nativePairs;
                }
                cancelled(()=>iprop.generate(bytes,{seed:26,signal:{aborted:true}}));++cancellations;
                const recovered=iprop.generate(bytes,{seed:26});
                assert.deepEqual(recovered.data,plain.data); assert.deepEqual(recovered.outputs,plain.outputs); ++recoveries;
            }
        }
        if(iprop) {
            const {bytes}=compile(tool,directory,"repeated-cancel","asset T {size 1x1 draw {pixel(0,0,#abc)} }");
            for(let i=0;i<2048;++i) {
                const signal={get aborted(){if(this.read)throw Error("host getter failed");this.read=true;return false;}};
                cancelled(()=>iprop.generate(bytes,{signal}));++repeatedCancellations;
            }
            assert.equal(iprop.generate(bytes,{}).data[3],255,"module remains usable after cancellation/getter errors");
            assert.throws(()=>iprop.generate(bytes,{signal:{aborted:1}}),/boolean aborted/);
            assert.throws(()=>iprop.generate(bytes,{cancelFlag:new Int32Array(1)}),/shared memory/);
        }
        return {pipelines:cases.length,toolPairs,nativePairs,cancellations,recoveries,repeatedCancellations,internalNative:hasNative};
    } finally {if(owned)fs.rmSync(directory,{recursive:true,force:true});}
}
async function workerCancellation(iprop,tool,directory) {
    const owned=!directory;
    directory=directory||fs.mkdtempSync(path.join(os.tmpdir(),"iprop-cancel-worker-"));
    let worker;
    try {
        const {bytes}=compile(tool,directory,"worker-scan",`asset Slow {size 1x1 output point state draw {
          m=noise.mask({0,0},{1024,1024},noise.mode_cell_edge,{0.1,0.1},0.2,seed); state={unit(),unit()} }}`);
        const flag=new Int32Array(new SharedArrayBuffer(4));
        worker=new Worker(`const {parentPort,workerData}=require('node:worker_threads');
          const flag=new Int32Array(workerData); parentPort.on('message',()=>setTimeout(()=>Atomics.store(flag,0,1),10));
          parentPort.postMessage('ready');`,{eval:true,workerData:flag.buffer});
        await new Promise((resolve,reject)=>{worker.once("message",resolve);worker.once("error",reject);});
        worker.postMessage("cancel");
        const start=performance.now();
        let failure;
        try {iprop.generate(bytes,{seed:26,cancelFlag:flag});} catch(error){failure=error;}
        const elapsedMs=performance.now()-start;
        assert(failure,"shared cancellation interrupted a synchronous WASM generation");
        assert.equal(failure.reason,3016); assert.equal(failure.stage,4);
        assert(failure.locationFlags&4,"cancellation reached an executing instruction");
        const opcode=bytes[instructions(bytes)[failure.pc]];
        assert.equal(opcode,0xe3,"worker interrupted inside noise.mask, before its return");
        return {passed:true,opcode:"noise.mask",elapsedMs,sharedMemory:true};
    } finally {
        if(worker) await worker.terminate();
        if(owned)fs.rmSync(directory,{recursive:true,force:true});
    }
}
module.exports={run,workerCancellation};
if(require.main===module){const tools=path.resolve(process.argv[2]),tool=name=>path.join(tools,name+(process.platform==="win32"?".exe":""));
    const result=run(null,tool,undefined,{native:process.argv[3]});assert.equal(result.toolPairs,cases.length,"every pipeline is compared with the public C entry");
    console.log(JSON.stringify(result));}
