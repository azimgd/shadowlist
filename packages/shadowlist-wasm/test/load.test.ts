/*
 * loadShadowListKit with the module handed over as source, the way a page that fetched
 * shadowlist-wasm/shadowlistkit.wasm itself loads it, and loads that fail. Run ./build.sh first.
 */
import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import { createRequire } from 'node:module';
import { test } from 'node:test';

import {
  ShadowListKitCore,
  ShadowListKitListState,
  awaitShadowListKitLoaded,
  forgetShadowListKitLoaded,
  isShadowListKitLoaded,
  keySplice,
  loadShadowListKit,
} from '../dist/ShadowListKitCore.js';

/*
 * A list's state and what waits for the module, both from before any load worked.
 */
const early = new ShadowListKitListState();
const EARLY_KEYS = ['a', 'b', 'c'];
const heard: string[] = [];

/*
 * A module importing x.y, which the core's imports do not have.
 */
const UNLINKABLE = new Uint8Array([
  0, 97, 115, 109, 1, 0, 0, 0, 1, 4, 1, 96, 0, 0, 2, 7, 1, 1, 120, 1, 121, 0, 0,
]);

test('a diff before the module loads throws and leaves the keys to wait', () => {
  awaitShadowListKitLoaded(() => heard.push('kept'));
  const dropped = () => heard.push('dropped');
  awaitShadowListKitLoaded(dropped);
  forgetShadowListKitLoaded(dropped);
  // What reloadData does before the load, then what applyChanges does.
  assert.equal(
    early.commitKeys(null, [], EARLY_KEYS, keySplice([], EARLY_KEYS), {
      record: [1, 2, 3],
    }),
    null
  );
  assert.throws(() =>
    early.commitKeys(
      null,
      EARLY_KEYS,
      EARLY_KEYS,
      keySplice(EARLY_KEYS, EARLY_KEYS),
      { diff: true, update: [1, 2, 3] }
    )
  );
});

test('rejects bytes that are not a module', async () => {
  await assert.rejects(
    loadShadowListKit({ source: new Uint8Array([0, 1, 2, 3]) })
  );
  assert.equal(isShadowListKitLoaded(), false);
});

test('rejects a compiled module that does not instantiate', async () => {
  await assert.rejects(
    loadShadowListKit({ source: await WebAssembly.compile(UNLINKABLE) })
  );
  assert.equal(isShadowListKitLoaded(), false);
});

test('loads from a compiled module given as source after a failed load', async () => {
  const require = createRequire(import.meta.url);
  const bytes = await readFile(
    require.resolve('shadowlist-wasm/shadowlistkit.wasm')
  );
  await loadShadowListKit({ source: await WebAssembly.compile(bytes) });
  assert.equal(isShadowListKitLoaded(), true);
  const core = new ShadowListKitCore(() => 50);
  core.destroy();
});

test('what waited through failed loads hears the one that worked', async () => {
  await new Promise((resolve) => setTimeout(resolve, 0));
  assert.deepEqual(heard, ['kept']);
  awaitShadowListKitLoaded(() => heard.push('late'));
  await new Promise((resolve) => setTimeout(resolve, 0));
  assert.deepEqual(heard, ['kept', 'late']);
});

test('keys and versions taken before the load reach the first core', () => {
  const core = new ShadowListKitCore(() => 50);
  core.setSettings(100, 1, 1, 1, 1, false, false, false, false, 0);
  early.seedCore(core, EARLY_KEYS);
  core.pass[ShadowListKitCore.PASS_WINDOW_ALONG] = 500;
  core.pass[ShadowListKitCore.PASS_WINDOW_CROSS] = 300;
  core.runPasses();
  assert.equal(core.rowCount, 3);
  assert.equal(core.indexOfKey('c'), 2);
  // The versions recorded before the load are the ones the next diff compares against.
  const packed = Array.from(
    early.commitKeys(
      core,
      EARLY_KEYS,
      EARLY_KEYS,
      keySplice(EARLY_KEYS, EARLY_KEYS),
      { diff: true, update: [1, 5, 3] }
    )!
  );
  assert.deepEqual(packed, [0, 0, 0, 1, 1]);
  core.destroy();
});
