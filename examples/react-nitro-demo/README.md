# ShadowList in React Nitro (iOS)

Standalone React Nitro **0.0.1-alpha.16** / React 19.3 app. Both screens use the
same 2,000 seeded React rows, bundled images, data source, memoization and per-type
renderers. ShadowList replaces only the native List host. No React Native or Expo;
no changes to yarn workspace manifests or dependencies.

The [benchmark report](artifacts/report.md) summarizes the original simulator runs.
The scripts below write raw results, aggregates and the side-by-side recording to
the local `artifacts/` directory.

Run from this directory. The commands pin Bun because the global Bun 1.2.17 is
too old for this SDK. The dedicated simulator is **iPhone Duo / iOS 27.1**, UDID
`B2615FE6-749C-4B82-B371-8BA47A89790E`; use only this simulator.

```sh
npm exec --yes --package=bun@1.4.5 -- bun install --frozen-lockfile
npm exec --yes --package=bun@1.4.5 -- bun run typecheck
npm exec --yes --package=bun@1.4.5 -- bun run ios --build-only --release --device B2615FE6-749C-4B82-B371-8BA47A89790E
xcrun simctl install B2615FE6-749C-4B82-B371-8BA47A89790E .nitro/build/Build/Products/Release-iphonesimulator/ReactNitro.app
xcrun simctl launch --terminate-running-process B2615FE6-749C-4B82-B371-8BA47A89790E com.example.shadowlistnitro --screen nitro
xcrun simctl launch --terminate-running-process B2615FE6-749C-4B82-B371-8BA47A89790E com.example.shadowlistnitro --screen shadow
```

Boot that UDID first if stopped. `--screen` bypasses the Debug dev-server picker;
omit `--release` and install `Debug-iphonesimulator/ReactNitro.app` for Debug.

```sh
python3 scripts/bench.py --label reproduction --runs 5
python3 scripts/verify.py
python3 scripts/video.py
python3 scripts/profile.py --label reproduction
```

Run these separately. Benchmarks reject Debug builds. `bench.py` alternates fresh
processes and collects app-written JSON; `verify.py` checks every row's geometry;
recording and profiling trials are excluded from timing aggregates. Use a new
label for each build: existing raw trial files are retained rather than overwritten.

Phase 3 changes native measurement and recycling in ShadowListKit/core. The report
records each attempted optimization, package tests, before/after cohorts and remaining
gaps.
Benchmark source hashes now include the linked kit/core sources.

Native integration is in `Modules/ShadowFeed/ios`, React rows in `src/`.
`.nitro/` and Nitrogen outputs are disposable; run `bun run react-nitro prepare`
after changing module specs. The binding covers this vertical feed, its stable-key
updates and programmatic scrolling. Android, horizontal layouts, arbitrary
structural edits and animated snapshot transitions are outside this demo.
