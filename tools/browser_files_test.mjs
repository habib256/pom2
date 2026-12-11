// POM2 — GPL-3.0-or-later. Deterministic DOM/FS boundary checks.
import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import vm from 'node:vm';

const created = [], calls = [], files = new Map(), revoked = [];
let pickerFailure = false;
const context = {
  Module: { ccall: (...args) => calls.push(Array.from(args.at(-1))) },
  document: {
    body: { appendChild() {} },
    createElement(tag) {
      const listeners = {};
      const element = { tag, style: {}, files: [], removed: false,
        addEventListener(event, handler) { listeners[event] = handler; },
        async fire(event) { await listeners[event](); },
        click() { if (pickerFailure) throw new Error('picker denied'); },
        remove() { this.removed = true; },
      };
      created.push(element);
      return element;
    },
  },
  FS: { mkdirTree() {}, writeFile(path, bytes) { files.set(path, [...bytes]); },
    analyzePath(path) { return {exists: files.has(path) || [...files.keys()].some(file => file.startsWith(path + '/'))}; },
    readFile(path) { if (!files.has(path)) throw new Error('missing file'); return new Uint8Array(files.get(path)); },
  },
  URL: { createObjectURL() { return 'blob:test'; }, revokeObjectURL(url) { revoked.push(url); } },
  Blob, Uint8Array, console: { warn() {} }, setTimeout(fn) { fn(); },
};
vm.runInNewContext(await readFile(new URL('../wasm/browser_files.js', import.meta.url), 'utf8'), context);
const choose = context.Module.pom2ChooseFile;
const last = () => created.at(-1);
choose(0);
assert.equal(last().accept, '.txt,.bas,.a,text/plain');
const first = last();
choose(1);
assert.equal(last(), first, 'a second picker replaced an active selection');
first.files = [{ name: '../../escape', size: 3, async arrayBuffer() { return new Uint8Array([65, 13, 66]).buffer; } }];
await first.fire('change');
assert.deepEqual(files.get('/uploads/listing.txt'), [65, 13, 66]);
assert.deepEqual(calls.at(-1), [0, '/uploads/listing.txt', '']);
assert(first.removed && !context.Module.pom2FilePickerActive);
choose(1);
assert.equal(last().accept, '.pom2session');
last().files = [{ size: 32 * 1024 * 1024 + 1 }];
await last().fire('change');
assert.match(calls.at(-1)[2], /32 MiB/);
assert(!files.has('/uploads/import.pom2session'));
choose(0);
last().files = [{ size: 1024 * 1024 + 1 }];
await last().fire('change');
assert.match(calls.at(-1)[2], /1 MiB/);
choose(0);
await last().fire('cancel');
assert.deepEqual(calls.at(-1), [0, '', '']);
assert(!context.Module.pom2FilePickerActive);
choose(1);
last().files = [{ size: 1, async arrayBuffer() { throw new Error('unreadable'); } }];
await last().fire('change');
assert.match(calls.at(-1)[2], /unreadable/);
choose(1);
last().files = [{ size: 4, async arrayBuffer() { return new Uint8Array([1, 2, 3, 4]).buffer; } }];
await last().fire('change');
assert.deepEqual(calls.at(-1), [1, '/uploads/import.pom2session', '']);
assert.deepEqual(files.get('/uploads/import.pom2session'), [1, 2, 3, 4]);
pickerFailure = true;
choose(0);
assert.match(calls.at(-1)[2], /picker denied/);
assert(last().removed && !context.Module.pom2FilePickerActive);
pickerFailure = false;
const diskPickerStarted = choose(2);
assert(last().accept.split(',').includes('.2img'));
assert(last().accept.split(',').includes('.nb2'));
assert.match(last().accept, /\.woz/);
assert.equal(diskPickerStarted, true);
last().files = [{ name: '../../same.WOZ', size: 3,
  async arrayBuffer() { return new Uint8Array([87, 79, 90]).buffer; } }];
await last().fire('change');
const diskPath = calls.at(-1)[1];
assert.deepEqual(calls.at(-1), [2, '/uploads/disk-1/same.WOZ', '']);
choose(2);
last().files = [{ name: 'same.WOZ', size: 2,
  async arrayBuffer() { return new Uint8Array([1, 2]).buffer; } }];
await last().fire('change');
assert.deepEqual(calls.at(-1), [2, '/uploads/disk-2/same.WOZ', '']);
assert.deepEqual(files.get(diskPath), [87, 79, 90], 'reimport overwrote mounted media');
context.Module.pom2DiskUploadId = 0; // Existing directories still reserve their names.
choose(2);
last().files = [{ name: 'space and unicode-é.2IMG', size: 1,
  async arrayBuffer() { return new Uint8Array([3]).buffer; } }];
await last().fire('change');
assert.deepEqual(calls.at(-1), [2, '/uploads/disk-3/space_and_unicode-_.2IMG', '']);
assert.deepEqual(files.get(diskPath), [87, 79, 90]);
choose(2);
last().files = [{ name: 'notes.txt', size: 1 }];
await last().fire('change');
assert.match(calls.at(-1)[2], /supported disk image/);
// An archive goes through as it is: the C++ side unpacks it (MediaSource.h).
assert.match(last().accept, /\.7z/);
for (const name of ['game.7z', 'GAME.ZIP', 'game.dsk.gz', 'disk.NB2']) {
  choose(2);
  last().files = [{ name, size: 1,
    async arrayBuffer() { return new Uint8Array([1]).buffer; } }];
  await last().fire('change');
  assert.equal(calls.at(-1)[2], '', name + ' refused');
  assert(calls.at(-1)[1].endsWith('/' + name), name + ' lost its name');
}
choose(2);
last().files = [{ name: 'huge.hdv', size: 64 * 1024 * 1024 + 1 }];
await last().fire('change');
assert.match(calls.at(-1)[2], /64 MiB/);
choose(2);
await last().fire('cancel');
assert.deepEqual(calls.at(-1), [2, '', '']);
assert(!context.Module.pom2FilePickerActive);
assert.equal(choose(99), false);
assert(context.Module.pom2DownloadFile('/uploads/import.pom2session', 'session.pom2session'));
assert.equal(last().download, 'session.pom2session');
assert(last().removed);
assert.deepEqual(revoked, ['blob:test']);
assert.equal(context.Module.pom2DownloadFile('/missing', 'session.pom2session'), false);
console.log('browser files: import/export, bounds, cancellation and failures passed');

// Lazy images never start downloading during startup. Concurrent requests
// share a transfer, and reusing a mounted image preserves guest writes.
context.AbortController = AbortController;
context.clearTimeout = clearTimeout;
context.setTimeout = setTimeout;
const lazyPath = 'bundled_disks/A2FILECMD.2mg';
context.Module.pom2LazyDisks = [lazyPath];
let downloads = 0;
let response = () => new Response(new Uint8Array([1, 2, 3]));
let requestSignal;
context.fetch = async (path, { signal }) => {
  ++downloads;
  requestSignal = signal;
  return response();
};
const fetchDisk = context.Module.pom2FetchBundledDisk;
assert.equal(downloads, 0);
await assert.rejects(fetchDisk('../outside'), /Unknown/);
const one = fetchDisk(lazyPath), two = fetchDisk(lazyPath);
assert.equal(one, two, 'concurrent fetches duplicated the download');
assert.equal(await one, '/' + lazyPath);
assert.equal(downloads, 1);
files.get('/' + lazyPath)[0] = 42;
await fetchDisk(lazyPath);
assert.equal(downloads, 1);
assert.equal(files.get('/' + lazyPath)[0], 42);
files.delete('/' + lazyPath);
response = () => new Response('missing', {status: 404});
await assert.rejects(fetchDisk(lazyPath), /HTTP 404/);
assert(requestSignal.aborted);
assert(!files.has('/' + lazyPath));
response = () => new Response(new Uint8Array(), {headers: {'Content-Length': '67108865'}});
await assert.rejects(fetchDisk(lazyPath), /64 MiB/);
assert(requestSignal.aborted);
response = () => new Response(new Uint8Array());
await assert.rejects(fetchDisk(lazyPath), /Empty/);
response = () => new Response(new Uint8Array([4, 5]));
assert.equal(context.Module.pom2LoadBundledDisk('A2FILECMD'), true);
assert.equal(choose(2), false, 'picker raced a pending download');
assert.equal(context.Module.pom2LoadBundledDisk('A2FILECMD'), false);
await new Promise(resolve => setTimeout(resolve, 20));
assert.deepEqual(calls.at(-1), [2, '/' + lazyPath, '']);
assert(!context.Module.pom2FilePickerActive);
files.delete('/' + lazyPath);
response = () => { throw new Error('offline'); };
assert(context.Module.pom2LoadBundledDisk('A2FILECMD'));
await new Promise(resolve => setTimeout(resolve, 20));
assert.match(calls.at(-1)[2], /offline/);
assert(!context.Module.pom2FilePickerActive);
console.log('browser lazy disks: deduplication, reuse, bounds, failure and retry passed');

// Browser touch events enter the zoom policy through the canvas listener.
{
  const listeners = new Map(), zoomCalls = [];
  const canvas = { width: 400, height: 100,
    getBoundingClientRect: () => ({ left: 0, top: 0, width: 400, height: 100 }) };
  vm.runInNewContext(await readFile(new URL('../wasm/pinch_zoom.js', import.meta.url), 'utf8'), {
    window: { addEventListener: (type, listener) => listeners.set(type, listener) },
    Module: { canvas, ccall: (name, ret, types, args) => zoomCalls.push([name, ...args]) },
  });
  function touch(type, ...positions) {
    listeners.get(type)({ target: canvas, preventDefault() {}, stopPropagation() {},
      targetTouches: positions.map(clientX => ({ clientX, clientY: 10 })) });
  }
  for (const end of ['touchend', 'touchcancel']) {
    zoomCalls.length = 0;
    touch('touchstart', 0, 100);
    touch('touchstart', 0, 100, 300);
    touch(end, 100, 300);
    touch('touchmove', 100, 300);
    touch('touchmove', 100, 320);
    touch('touchend', 100);
    assert.deepEqual(zoomCalls, [
      ['pom2_pinch_touch_begin'], ['pom2_pinch_zoom', 1.1, 210, 10, 1],
    ]);
  }
  zoomCalls.length = 0;
  touch('touchstart', 80, 80);
  touch('touchmove', 80, 100);
  touch('touchmove', 80, 110);
  assert.deepEqual(zoomCalls, [
    ['pom2_pinch_touch_begin'], ['pom2_pinch_zoom', 1.5, 95, 10, 1],
  ]);
  console.log('browser pinch zoom: contact changes and coincident touches passed');
}
