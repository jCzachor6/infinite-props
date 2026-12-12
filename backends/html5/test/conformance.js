// conformance.js — the golden seeds and the FNV-1a hashes of their RGBA,
// pinned by the desktop reference. native-conformance.js checks them.
//

module.exports = (function () {

    // Pinned by the desktop reference (ipgen + a hash over decoded RGBA).
    // native-conformance.js verifies these against both a fresh native
    // render and tests/golden/*.png; never derive pins from WASM alone.
    const GOLDEN = [
        { file: "portrait.iprop", seed: 0, hash: 2250220605 },
        { file: "portrait.iprop", seed: 1, hash: 2936451835 },
        { file: "portrait.iprop", seed: 2, hash: 518808934 },
        { file: "portrait.iprop", seed: 7, hash: 1856080556 },
        { file: "portrait.iprop", seed: 26, hash: 1022392143 },
        { file: "noise.iprop", seed: 0, hash: 2689969727 },
        { file: "shapes.iprop", seed: 0, hash: 1401765847 },
    ];

    function fnv1a(bytes) {
        let hash = 0x811c9dc5;
        for (let i = 0; i < bytes.length; ++i) {
            hash ^= bytes[i];
            hash = Math.imul(hash, 0x01000193);
        }
        return hash >>> 0;
    }

    return { GOLDEN: GOLDEN, fnv1a: fnv1a };
})();
