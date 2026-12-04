/*
 * Each fresh module has its own loader state, so successful source/locateFile modes can be
 * checked independently without exposing a reset method in the package API.
 */
import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import { test } from 'node:test';

for (const name of ['Kit'] as const) {
  const stem = 'shadowlistkit';
  const path = '../dist/ShadowListKitCore.js';
  for (const mode of ['bytes', 'locateFile'] as const) {
    test(`${name} loader accepts ${mode} and shares one in-flight promise`, async () => {
      const module = await import(`${path}?${mode}`);
      const load = module[`loadShadowList${name}`] as (
        options: object
      ) => Promise<void>;
      const loaded = module[`isShadowList${name}Loaded`] as () => boolean;
      let requests = 0;
      const source = new URL(`../dist/${stem}.wasm`, import.meta.url);
      const options =
        mode === 'bytes'
          ? { source: await readFile(source) }
          : {
              locateFile: (file: string) => {
                requests++;
                assert.equal(file, `${stem}.wasm`);
                return source.pathname;
              },
            };
      assert.equal(loaded(), false);
      const first = load(options);
      assert.equal(load(options), first);
      await first;
      assert.equal(loaded(), true);
      assert.equal(requests, mode === 'locateFile' ? 1 : 0);
    });
  }
}

/*
 * Emscripten 7 reads no wasmBinary unless a build asks for it, and a module that ignored the
 * bytes would load its own file instead. Bytes reach the module through instantiateWasm.
 */
test('bytes instantiate through instantiateWasm, which every Emscripten reads', async () => {
  const { ShadowListWasmLoader } =
    await import('../dist/ShadowListWasmLoader.js');
  const bytes = await readFile(
    new URL('../dist/shadowlistkit.wasm', import.meta.url)
  );
  const seen: object[] = [];
  const loader = new ShadowListWasmLoader(
    (options: Record<string, unknown>) => {
      seen.push(options);
      return new Promise((resolve) => {
        const instantiate = options.instantiateWasm as (
          imports: WebAssembly.Imports,
          done: (instance: WebAssembly.Instance) => void
        ) => object;
        // A module with imports the core does not need fails to link, which is enough here.
        instantiate({}, () => resolve('linked'));
      });
    },
    () => {}
  );
  await assert.rejects(loader.load({ source: bytes }));
  assert.equal(seen.length, 1);
  assert.equal('wasmBinary' in seen[0]!, false);
  assert.equal(
    typeof (seen[0] as { instantiateWasm?: unknown }).instantiateWasm,
    'function'
  );
});

/*
 * A list that connects first starts a load with no options. A page whose module is somewhere
 * else then asks with its own, which must get its turn when the first attempt fails.
 */
test('a load asked another way runs after the attempt in flight fails', async () => {
  const { ShadowListWasmLoader } =
    await import('../dist/ShadowListWasmLoader.js');
  const seen: { locateFile?: unknown }[] = [];
  let installed = 0;
  const loader = new ShadowListWasmLoader(
    (options: { locateFile?: unknown }) => {
      seen.push(options);
      return options.locateFile
        ? Promise.resolve('module')
        : Promise.reject(new Error('not found'));
    },
    () => {
      ++installed;
    }
  );
  const own = loader.load();
  const asked = loader.load({ locateFile: () => 'elsewhere' });
  await assert.rejects(own);
  await asked;
  assert.equal(seen.length, 2);
  assert.equal(typeof seen[1]!.locateFile, 'function');
  assert.equal(installed, 1);
});

test('a load asked another way shares the attempt in flight when it works', async () => {
  const { ShadowListWasmLoader } =
    await import('../dist/ShadowListWasmLoader.js');
  let created = 0;
  const loader = new ShadowListWasmLoader(
    () => {
      ++created;
      return Promise.resolve('module');
    },
    () => {}
  );
  await Promise.all([
    loader.load(),
    loader.load({ locateFile: () => 'elsewhere' }),
  ]);
  assert.equal(created, 1);
});

/*
 * A caller with no options asks for the module however it comes, like a second part of a page
 * that only waits for the load another part started with its own bytes.
 */
test('a load asked with no options is the attempt in flight', async () => {
  const { ShadowListWasmLoader } =
    await import('../dist/ShadowListWasmLoader.js');
  let created = 0;
  const loader = new ShadowListWasmLoader(
    () => {
      ++created;
      return Promise.resolve('module');
    },
    () => {}
  );
  const asked = loader.load({ locateFile: () => 'elsewhere' });
  assert.equal(loader.load(), asked);
  assert.equal(loader.load({}), asked);
  await asked;
  assert.equal(created, 1);
});
