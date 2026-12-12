// The WebAssembly interpreter as the pages use it. public/iprop.js, loaded by
// a plain script tag before the page's module, defines createIpropModule.

export interface Output {
    name: string;
    points: { x: number; y: number }[];
    rects: { x: number; y: number; w: number; h: number }[];
}
export type Uniforms = Record<string, number | string>;
// An image published beside the main one. Kind 1 is a normal map: R is x
// rightward, G is y upward, B is z toward the viewer, each byte b / 127.5 - 1.
export interface AuxImage {
    kind: number;
    name: string;
    width: number;
    height: number;
    data: Uint8Array;
}
export interface Runtime {
    generate(file: Uint8Array, seed: number, width: number, height: number, uniforms?: Uniforms):
        { width: number; height: number; data: Uint8Array; outputs: Output[]; images?: AuxImage[] };
}

// Starts the interpreter; `root` leads from the page to the site's root.
export const startRuntime = (root = "") => (window as unknown as {
    createIpropModule(options: { locateFile(): string }): Promise<Runtime>;
}).createIpropModule({ locateFile: () => root + "iprop.wasm" });

// One render as an image, its normal and subsurface maps when the prop
// publishes them, and its outputs; the RGBA views into the module heap are
// copied at once.
export function render(runtime: Runtime, file: Uint8Array, seed: number, uniforms: Uniforms = {}) {
    const result = runtime.generate(file, seed >>> 0, 0, 0, uniforms);
    const image = (kind: number) => {
        const found = result.images?.find((image) => image.kind === kind);
        return found ? new ImageData(new Uint8ClampedArray(found.data), found.width, found.height) : null;
    };
    return {
        image: new ImageData(new Uint8ClampedArray(result.data), result.width, result.height),
        normal: image(1),
        // Kind 7: how much light passes through, the same value in R, G and B.
        subsurface: image(7),
        outputs: result.outputs,
    };
}
