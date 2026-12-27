// Cuts the photo into text lines (boxes come from ML Kit) and sends them to TrOCR.
const MAX_LINES = 25;
let worker = null;
let nextId = 0;

function loadImage(src) {
  return new Promise((resolve, reject) => {
    const img = new Image();
    img.onload = () => resolve(img);
    img.onerror = () => reject(new Error('Could not open the photo'));
    img.src = src;
  });
}

async function cutLines(dataUrl, boxes) {
  const img = await loadImage(dataUrl);
  const sorted = [...(boxes || [])].sort((a, b) => a.y - b.y || a.x - b.x).slice(0, MAX_LINES);
  // No boxes found: treat the whole photo as one line
  if (sorted.length === 0) return [dataUrl];
  return sorted.map((box) => {
    const pad = Math.round(box.h * 0.15);
    const x = Math.max(0, box.x - pad);
    const y = Math.max(0, box.y - pad);
    const w = Math.max(1, Math.min(img.width - x, box.w + 2 * pad));
    const h = Math.max(1, Math.min(img.height - y, box.h + 2 * pad));
    const canvas = document.createElement('canvas');
    canvas.width = w;
    canvas.height = h;
    canvas.getContext('2d').drawImage(img, x, y, w, h, 0, 0, w, h);
    return canvas.toDataURL('image/png');
  });
}

export async function readWithTrocr(dataUrl, boxes, onProgress) {
  const lines = await cutLines(dataUrl, boxes);
  if (!worker) {
    worker = new Worker(new URL('./trocr-worker.js', import.meta.url), { type: 'module' });
  }
  const id = ++nextId;
  return new Promise((resolve, reject) => {
    let timer = null;
    const stop = (err) => {
      clearTimeout(timer);
      worker.terminate();
      worker = null;
      reject(err);
    };
    // Give up if nothing happens for 90 seconds
    const restartTimer = () => {
      clearTimeout(timer);
      timer = setTimeout(() => stop(new Error('TrOCR took too long')), 90000);
    };
    worker.onerror = (e) => stop(new Error(e.message || 'TrOCR could not start'));
    worker.onmessage = ({ data }) => {
      if (data.id !== id) return;
      restartTimer();
      if (data.error) stop(new Error(data.error));
      else if (data.progress) onProgress(data.progress, data.total);
      else {
        clearTimeout(timer);
        resolve(data.text);
      }
    };
    restartTimer();
    worker.postMessage({ id, lines });
  });
}
