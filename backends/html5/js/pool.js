// pool.js — generates on several workers at once. No shared memory, so no
// cross-origin isolation either.
//
//   const pool = IpropPool.create();
//   const stone = pool.load(bytes);
//   const images = await Promise.all(seeds.map(seed => stone.generate({ seed })));
//   stone.free();
//   pool.close();
//
// generate() takes the options of Iprop's generate() and resolves to the same
// result. An aborted `signal` rejects at once with its reason: a job that has
// not started never will, one that runs finishes unheard (`cancelFlag` stops
// it). Each worker loads a program once, when it first needs it.
//
// create({ workers, base }): how many workers, by default one fewer than the
// processor has threads, and the URL of the directory with pool.js, api.js,
// iprop.js and iprop.wasm, by default that of this script.

(function (root) {
    const NAME = "iprop-pool";
    const script = root.document && root.document.currentScript;
    const home = script ? script.src : root.location && root.location.href;

    // In a worker: loads what a job names and generates, one job at a time.
    function serve() {
        const programs = new Map();
        let starting;
        function load(iprop, bytes) {
            try { return iprop.load(bytes); }
            catch (error) { return { generate: function () { throw error; }, free: function () {} }; }
        }
        root.onmessage = async function (event) {
            const job = event.data;
            if (job.base) {
                starting = (async function () {
                    root.importScripts(new URL("iprop.js", job.base).href, new URL("api.js", job.base).href);
                    return root.Iprop.create(new URL("iprop.wasm", job.base).href);
                })();
                starting.catch(function () {}); // every job reports it
                return;
            }
            if (job.free) {
                programs.get(job.free).free();
                programs.delete(job.free);
                return;
            }
            try {
                const iprop = await starting;
                if (job.bytes) programs.set(job.program, load(iprop, job.bytes));
                const result = programs.get(job.program).generate(job.options);
                const pixels = [result].concat(result.images, result.resources).map(image => image.data.buffer);
                root.postMessage({ result: result }, Array.from(new Set(pixels)));
            } catch (error) {
                root.postMessage({ error: Object.assign({}, error), message: String(error && error.message || error) });
            }
        };
    }

    function create(options) {
        const { workers = Math.max(1, (root.navigator && root.navigator.hardwareConcurrency || 2) - 1), base = home } = options || {};
        const waiting = [];
        let programs = 0;
        let ended = null; // why nothing runs any more

        // A worker has the job it works on and the next one, so it never waits
        // for a busy page.
        const pool = Array.from({ length: workers }, function () {
            const port = new root.Worker(new URL("pool.js", base).href, { name: NAME });
            const worker = { port: port, jobs: [], loaded: new Set() };
            port.onmessage = function (event) {
                const job = worker.jobs.shift(), message = event.data;
                if (message.result) job.resolve(message.result);
                else job.reject(Object.assign(new Error(message.message), message.error));
                leave(job.program);
                dispatch();
            };
            port.onerror = function (event) { end(new Error("iprop: a worker of the pool failed: " + (event.message || "it did not start"))); };
            port.postMessage({ base: new URL(".", new URL(base, home)).href });
            return worker;
        });

        function dispatch() {
            while (waiting.length > 0) {
                const free = pool.filter(worker => worker.jobs.length < 2).sort((a, b) => a.jobs.length - b.jobs.length);
                if (free.length === 0) return;
                const job = waiting.shift(), program = job.program;
                const least = free.filter(worker => worker.jobs.length === free[0].jobs.length);
                const worker = least.find(worker => worker.loaded.has(program)) || least[0];
                try {
                    worker.port.postMessage({ program: program.id, options: job.options, bytes: worker.loaded.has(program) ? undefined : program.bytes });
                    worker.loaded.add(program);
                    worker.jobs.push(job);
                } catch (error) { // an option that cannot be sent
                    job.reject(error);
                    leave(program);
                }
            }
        }
        // A freed program stays loaded until its last job is done.
        function leave(program) {
            if (--program.uses > 0) return;
            for (const worker of pool) if (worker.loaded.delete(program)) worker.port.postMessage({ free: program.id });
        }
        function end(error) {
            if (ended) return;
            ended = error;
            for (const worker of pool) {
                worker.port.terminate();
                waiting.push(...worker.jobs.splice(0));
            }
            for (const job of waiting.splice(0)) job.reject(error);
        }

        return {
            load: function (bytes) {
                const program = { id: ++programs, bytes: new Uint8Array(bytes), uses: 1 };
                let freed = false;
                return {
                    generate: function (options) {
                        return new Promise(function (resolve, reject) {
                            if (ended) throw ended;
                            if (freed) throw new Error("iprop: the program was freed");
                            const { signal, ...rest } = options || {};
                            const job = { program: program, options: rest, resolve: resolve, reject: reject };
                            if (signal) {
                                signal.throwIfAborted();
                                signal.addEventListener("abort", function () {
                                    reject(signal.reason);
                                    const at = waiting.indexOf(job);
                                    if (at >= 0) { waiting.splice(at, 1); leave(program); }
                                }, { once: true });
                            }
                            ++program.uses;
                            waiting.push(job);
                            dispatch();
                        });
                    },
                    free: function () {
                        if (freed) return;
                        freed = true;
                        leave(program);
                    },
                };
            },
            close: function () { end(new Error("iprop: the pool is closed")); },
        };
    }

    if (root.name === NAME && root.importScripts) serve();
    else if (typeof module === "object" && module.exports) module.exports = { create: create };
    else root.IpropPool = { create: create };
})(typeof self !== "undefined" ? self : globalThis);
