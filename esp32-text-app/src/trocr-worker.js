// Reads one line of handwriting at a time with TrOCR, away from the UI thread.
import { env, pipeline } from '@huggingface/transformers';

const base = self.location.origin;
env.allowRemoteModels = false;   // the model is inside the APK
env.allowLocalModels = true;
env.localModelPath = '/models/';
env.useBrowserCache = false;
env.useWasmCache = false;
env.backends.onnx.wasm.wasmPaths = {
  mjs: `${base}/ort/ort-wasm-simd-threaded.asyncify.mjs`,
  wasm: `${base}/ort/ort-wasm-simd-threaded.asyncify.wasm`,
};
env.backends.onnx.wasm.numThreads = 1;

let readerPromise = null;
function getReader() {
  if (!readerPromise) {
    readerPromise = pipeline('image-to-text', 'trocr-small-handwritten', { device: 'wasm', dtype: 'q8' })
      .catch((err) => { readerPromise = null; throw err; });
  }
  return readerPromise;
}

self.onmessage = async ({ data: { id, lines } }) => {
  try {
    const reader = await getReader();
    const texts = [];
    for (let i = 0; i < lines.length; i++) {
      self.postMessage({ id, progress: i + 1, total: lines.length });
      const out = await reader(lines[i], { max_new_tokens: 64 });
      texts.push(out[0].generated_text);
    }
    self.postMessage({ id, text: texts.join('\n').trim() });
  } catch (err) {
    self.postMessage({ id, error: String((err && err.message) || err) });
  }
};
