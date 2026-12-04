# React Nitro List / ShadowList: simulator benchmark

This report describes the original benchmark revision. Its paths and source hashes
refer to that run's local artifacts. The demo's README gives the commands for
collecting fresh results with the current sources.

## Goal and outcome

Compare the same 2,000 React-rendered feed rows on React Nitro List and ShadowListKit. Phase 3 uses **34.9% less fast-scroll CPU** and **1.7% less sampled peak footprint**, with **2.2% more React row renders**. The historical memory excess is no longer present in the median; raw render-count parity is still not established. Unrelated build load affected the final two cohorts, limiting attribution of timing and render-count changes. No all-metrics victory is claimed.

Each primary before/after timing cohort contains five successful runs per screen; separately labelled diagnostics are excluded from timing aggregates. Both lists pass the independent full-feed geometry sweep. These are **iOS Simulator measurements on a Mac, not measurements on an iPhone**. They describe this app, SDK, workload and machine; they are not device performance predictions.

## Setup

- MacBook Pro, model **Mac16,5**, **Apple M4 Max**, 16 CPU cores (12 performance + 4 efficiency), 48 GiB RAM; macOS 27.0.1 (26A434).
- Xcode 27.1 (27A9275); dedicated simulator **shadowlist-nitro-demo**, iPhone Duo / iOS 27.1 (24A94425), **B2615FE6-749C-4B82-B371-8BA47A89790E**. Viewport: 466 × 576 points.
- React Nitro CLI/renderer **0.0.1-alpha.16**, React 19.3.0, Bun 1.4.5, default Starlight layout, bundled Static Hermes application, **Release / arm64 simulator**. No dev server or network image requests.
- Repository base: `d7f77399c782db96ebb6cc64bb91ab3e917c7001`; work remains uncommitted. No React Native or Expo dependencies were added. Small UIKit/core changes and regression tests are listed below; yarn workspace manifests and the Nitro implementation are unchanged.
- Other users' simulators remained running and untouched. This was not an isolated or thermally controlled Mac. Timing trials had no recorder, profiler, heap walk, geometry sweep or UI automation attached.

## Shared parity work

Read the app's performance skill, installed SDK guidance, [List docs](https://react-nitro-docs.vercel.app/docs/components/list) and [Image docs](https://react-nitro-docs.vercel.app/docs/components/image), then inspected the installed native sources rather than assuming UIKit defaults.

Both hosts use the same `createListDataSource`, `isContentEqualByType` comparison of every row field, `memo(Row)`, stable renderers/style/layout objects, keyed items, `text`/`photo` reuse types and image `recyclingKey`. The seed is `0x51ad01`: 2,000 rows, 1–12 explicit text lines each, avatar/title headers, 666 photo rows. Three bundled landscapes use 130/210/300-point heights; avatars are 36 × 36. Photo width is bounded by the row's content width. All image frames hide overflow.

Both preload the same four JPEGs once before mounting. alpha.16's imported loader has one request token, so sharing a loader between cells can cancel another cell's load. Passing the preloaded native images to the same React `Image` components avoids that issue on both hosts. Decode time is included in launch latency, excluded from subsequent scrolling.

The adapter compares item versions/keys/dimensions, skips unchanged binds, coalesces frame/snapshot application on the main queue, and batches actual height changes. It ignores equal heights and reuses cells for changed-content snapshots. An equal-content `replaceData` causes zero React row renders on both hosts. Content changes can invalidate unknown offscreen heights; unchanged measured bounds do not schedule a size reload.

## Integration architecture

1. One deterministic dataset and one React row component serve both screens.
2. `--screen nitro|shadow` chooses the host at process launch.
3. Nitro uses its unmodified SDK `List`, native cell classes and flow layout.
4. Shadow replaces only the public `ListView` factory through `registerView`.
5. The app-local Nitrogen spec implements the SDK's List host method contract.
6. `FeedListView` supplies stable keys and separate text/photo reuse pools to ShadowListKit.
7. Every recycled `FeedCell` owns a React Nitro view container and stable cell ID.
8. The unchanged SDK `List` mounts real React portals into those containers through its synchronous renderer callback.
9. Starlight measures the React subtrees; `sizeThatFits` supplies measured heights to the C++ core.
10. SwiftPM links the root ShadowListKit package. No node_modules patch or native-only row replica is used; Phase 3 updates the kit/core lifecycle.

## Final native configuration

| Setting | React Nitro List | ShadowList |
|---|---|---|
| Estimated item size | Flow layout 466 × **260 pt** | **260 pt**, same cross-axis width |
| Axis / layout | Vertical, one column, zero spacing | Vertical, one column, zero spacing |
| Actual height | React/Starlight measured, self-sizing cells | Same React/Starlight measurement through `sizeThatFits` |
| Type pools | `text`, `photo` reuse identifiers | Same identifiers |
| Prefetch | UIKit `isPrefetchingEnabled=true`; no prefetch data source | No prefetch data source; no explicit ahead preparation |
| Overscan / mount window | No SDK window option; private adaptive UIKit range | `overscan=0`, `mountOverscan=0` viewport multipliers |
| Insets | `.never` (raw 2), zero content/section insets | `.never` (raw 2), zero content insets |
| Safe area | Shared parent layout, outside list | Identical |
| Self-sizing invalidation | `.enabled` (raw 1); main-queue coalesced flow-layout invalidation for height changes | Height-change guard; coalesced index-set remeasurement; bind-time callbacks suppressed |
| Host updates | One pending snapshot/frame application after React commit | Same main-queue coalescing; key/version-based selective changes |
| Snapshot animations | SDK data-source default `false` | Same flag |
| Scripted scrolling | Nonanimated offsets; deceleration rate 0.998 used by the script | Identical |
| Driver sampling | CADisplayLink requested at 60 Hz | Same instance implementation |
| Retained native cells | 7 in final snapshot (8 in v2 audit) | 8 in final snapshot (9 in v2 audit; 15–17 before) |

An exact UIKit window equivalent does **not** exist in the SDK's API. Calibration showed the same 35 new React renders during 15 screens of slow scrolling, plus three initial rows, and comparable visible-cell counts. Zero explicit Shadow overscan was the closest observed match. A preliminary 0.25 measurement overscan was removed before the baseline. UIKit prefetch was left enabled; Nitro was not slowed or reconfigured to favor Shadow. The recorded range fields include the overhang of partially visible cells; they are not access to UIKit's private prepared-cell cache. Retained hidden cells and the distinct estimation algorithms remain real implementation differences.

Sources: installed `NativeListCollectionView.swift`, `HybridListView.swift`, `NativeListCell.swift` and `src/components/List/List.tsx`; repository `ShadowListKitListView+Passes.mm` and `+Data.mm`.

## Methodology

`--benchmark all` runs launch, slow scrolling, fast scrolling, middle/end jumps and update checks in one fresh process. Phase 2 used five N/S baseline pairs and five S/N after-change pairs. Phase 3 v1/v3 used N/S; v2 and the final confirmation used S/N. There is a two-second pause between processes and a 350 ms gap between in-app stages. Measurements are app-written JSON, copied by `scripts/bench.py`, with source hashes, configuration and raw frame samples. Median and min–max spread are shown; quartiles are also in `results.json`. No confidence interval or statistical significance claim is inferred from five trials.

- **Cold:** host launch-request wall clock to the first CADisplayLink observation of row 1, loaded images, populated viewport and matching cell/subtree heights. This includes simctl launch overhead and runtime/image startup. It is fresh-process launch with warm OS caches, not cold boot. CADisplayLink is installed by the JS/module entry; these runs reached content on its first callback, so no cold frame-time distribution exists. Raw zero interval counts mean unavailable, not 0 FPS. CPU covers process/thread time since process creation.
- **Slow:** 15 seconds, one viewport height per second, starting at the top.
- **Fast:** twelve two-second synthetic flings, six down and six back. Each uses the same normalized exponential curve derived from rate 0.998, with a 250 ms endpoint hold. The last downward target follows the changing content extent; success requires row 2,000 and then row 1. These are display-link-driven offsets, **not native gesture/deceleration events** (`isDecelerating` is not active). Normalized progress covers each host's current extent; estimated layout/anchor corrections can make pixel and row trajectories differ. This accelerated full-feed stress pass is much faster than ordinary finger scrolling. Fast sampling can skip rows; the independent geometry sweep checks every one of the 2,000 rows.
- **Jumps:** each host's public native scroll-to-index command, nonanimated, targeting index 1000 and 1999. Latency ends when the requested row is populated and visible with settled geometry. Each stage lasts one second.
- **Updates:** after the end jump, update **index 1999** (title marker plus one text line), clone the equal dataset, then replace all 2,000 titles with changed content. Each stage lasts one second. Both hosts have the same scripted pre-update history. Target indices are recorded and checked.

Two exploratory harness defects were repaired before the final v2 cohorts: the update target depended on native subview order, and the interval from a scenario command to its first callback was not serialized. Per-stage memory sampling was also reset at the stage boundary. **Both complete five-pair batches were rerun** with the corrected common harness; no old measurement was patched or imputed into the final tables. Old full/focused trials remain in raw JSON with a `superseded` reason and are excluded from every aggregate. `update-harness.patch` records the correction. The collector independently checks that frame intervals sum to stage duration and that per-frame main/process CPU deltas sum to their stage totals. Early smoke/calibration trials, including the repaired fast-endpoint failure, are also excluded.

Frame intervals use actual callback times, nearest-rank p50/p95/p99 and average interval FPS. Strict >16.7 ms and >33 ms counts are provided; the former is sensitive to tiny 60 Hz scheduling jitter and must not be equated with actual missed display refreshes. Estimated missed vsyncs are `max(round(dt/16.667)-1,0)`. Hitch time sums positive interval excess over 16.667 ms and divides by stage duration.

`getrusage` measures process user+system CPU; `thread_info` measures main-thread user+system CPU per frame. This is executed CPU time, not blocked wall time or GPU work. `task_vm_info.phys_footprint` is sampled every six callbacks (and at stage boundaries): reported peaks are sampled MiB, can miss short spikes, and include the recorder's in-memory result arrays. Cold memory sampling begins after module entry and cannot establish a pre-module peak.

The same viewport probe checks both hosts' cell identities, labels, loaded images, measured heights and the union of cell coverage. A >2% uncovered fraction counts as a blank frame. Separate unsettled-frame counts detect cell/subtree height differences >1 pt. This is a native view-tree check, not pixel-readback or proof of final compositor scanout. Counts exclude hidden/recycled cells; retained allocations are measured separately with heap tools. React row renders are counted in the same memoized component. Probe p95 is reported rather than assuming equal zero overhead: code is shared, work depends on visible hierarchy size, and no timing is adjusted by subtracting it.

## Phase 3 results

Final cohort: `phase3_confirmation_v3`. Five fresh-process runs per screen, alternating Shadow/Nitro; the preceding v3 cohort alternated Nitro/Shadow, with the unchanged Release harness and configuration. Every table cell is **median [minimum–maximum]**. CPU totals are milliseconds over the scenario; footprint is MiB. Latencies are observed at approximately 16.7 ms intervals. Cold frame distributions are unavailable when first content arrives on the first callback. Source hashes now include the linked UIKit/core source as well as app Swift/TypeScript. Earlier hashes covered app sources only.

### Cold launch

| Metric | React Nitro List | ShadowList |
|---|---:|---:|
| Latency (ms) | 1977.34 [1918.53–2085.21] | 1939.08 [1885.99–3348.23] |
| Average FPS | — | — |
| Frame p50 (ms) | — | — |
| Frame p95 (ms) | — | — |
| Frame p99 (ms) | — | — |
| Intervals >16.7 ms | — | — |
| Intervals >33 ms | — | — |
| Estimated missed vsyncs | — | — |
| Hitch ms/s | — | — |
| Process CPU (ms) | 2019.59 [1969.98–2107.74] | 1972.96 [1933.72–3348.82] |
| Main-thread CPU (ms) | 1759.92 [1700.44–1860.78] | 1707.44 [1683.22–2998.69] |
| Main CPU/frame p95 (ms) | — | — |
| Sampled peak footprint (MiB) | 31.17 [29.14–31.91] | 31.27 [29.49–31.42] |
| Probe p95 (ms) | — | — |
| Peak active cells | 3 [3–3] | 3 [3–3] |
| Mean active cells | 3 [3–3] | 3 [3–3] |
| React row renders | 3 [3–3] | 3 [3–3] |
| Blank frames | — | — |
| Unsettled frames | — | — |
| Distinct sampled visible rows | 3 [3–3] | 3 [3–3] |

### Slow scroll (15 s)

| Metric | React Nitro List | ShadowList |
|---|---:|---:|
| Latency (ms) | — | — |
| Average FPS | 59.94 [59.93–60.00] | 59.94 [59.93–60.00] |
| Frame p50 (ms) | 16.67 [16.67–16.67] | 16.67 [16.67–16.67] |
| Frame p95 (ms) | 16.71 [16.70–16.76] | 16.70 [16.69–16.71] |
| Frame p99 (ms) | 18.14 [16.76–18.25] | 16.79 [16.71–17.68] |
| Intervals >16.7 ms | 67 [49–103] | 52 [30–61] |
| Intervals >33 ms | 0 [0–0] | 0 [0–0] |
| Estimated missed vsyncs | 1 [0–1] | 1 [0–2] |
| Hitch ms/s | 3.42 [0.59–3.97] | 1.66 [0.75–2.89] |
| Process CPU (ms) | 948.21 [925.10–1009.59] | 758.26 [734.04–978.46] |
| Main-thread CPU (ms) | 825.41 [797.86–841.36] | 626.49 [558.18–646.27] |
| Main CPU/frame p95 (ms) | 1.47 [1.46–1.54] | 0.87 [0.82–1.16] |
| Sampled peak footprint (MiB) | 37.75 [37.60–37.91] | 36.39 [36.33–36.41] |
| Probe p95 (ms) | 0.23 [0.22–0.25] | 0.19 [0.19–0.22] |
| Peak active cells | 5 [5–5] | 5 [5–5] |
| Mean active cells | 3.35 [3.34–3.35] | 3.35 [3.34–3.35] |
| React row renders | 35 [35–35] | 35 [35–35] |
| Blank frames | 0 [0–0] | 0 [0–0] |
| Unsettled frames | 0 [0–0] | 0 [0–0] |
| Distinct sampled visible rows | 38 [38–38] | 38 [38–38] |

### Fast down/back (24 s)

| Metric | React Nitro List | ShadowList |
|---|---:|---:|
| Latency (ms) | — | — |
| Average FPS | 59.54 [59.42–59.71] | 60.00 [60.00–60.00] |
| Frame p50 (ms) | 16.67 [16.67–16.67] | 16.67 [16.67–16.67] |
| Frame p95 (ms) | 16.77 [16.76–16.78] | 16.78 [16.77–16.79] |
| Frame p99 (ms) | 18.24 [17.61–18.27] | 16.89 [16.87–16.92] |
| Intervals >16.7 ms | 154 [134–166] | 267 [226–296] |
| Intervals >33 ms | 6 [2–8] | 0 [0–0] |
| Estimated missed vsyncs | 11 [7–14] | 0 [0–0] |
| Hitch ms/s | 9.18 [6.00–10.99] | 1.44 [1.22–1.48] |
| Process CPU (ms) | 6472.88 [6330.42–6605.52] | 4211.29 [4125.74–4291.41] |
| Main-thread CPU (ms) | 6427.08 [6286.62–6559.70] | 4152.99 [4070.12–4233.06] |
| Main CPU/frame p95 (ms) | 10.46 [10.16–10.74] | 6.10 [5.76–6.35] |
| Sampled peak footprint (MiB) | 46.88 [46.64–47.89] | 46.10 [45.60–47.56] |
| Probe p95 (ms) | 0.18 [0.16–0.19] | 0.15 [0.15–0.16] |
| Peak active cells | 6 [6–6] | 6 [5–6] |
| Mean active cells | 3.11 [3.04–3.13] | 3.23 [3.20–3.27] |
| React row renders | 2519 [2511–2527] | 2575 [2553–2585] |
| Blank frames | 0 [0–0] | 0 [0–0] |
| Unsettled frames | 0 [0–0] | 0 [0–0] |
| Distinct sampled visible rows | 1785 [1766–1792] | 1791 [1777–1792] |

### Jump to index 1000

| Metric | React Nitro List | ShadowList |
|---|---:|---:|
| Latency (ms) | 16.70 [16.63–16.83] | 16.68 [16.65–16.68] |
| Average FPS | 59.02 [59.00–60.00] | 60.00 [60.00–60.00] |
| Frame p50 (ms) | 16.67 [16.67–16.67] | 16.67 [16.66–16.67] |
| Frame p95 (ms) | 17.49 [16.69–18.22] | 16.69 [16.68–16.70] |
| Frame p99 (ms) | 31.71 [16.71–31.75] | 16.71 [16.70–16.73] |
| Intervals >16.7 ms | 9 [2–12] | 2 [1–4] |
| Intervals >33 ms | 0 [0–0] | 0 [0–0] |
| Estimated missed vsyncs | 1 [0–1] | 0 [0–0] |
| Hitch ms/s | 20.04 [0.34–23.70] | 0.39 [0.28–0.42] |
| Process CPU (ms) | 28.67 [21.14–33.07] | 20.66 [13.12–23.06] |
| Main-thread CPU (ms) | 28.06 [20.72–32.48] | 20.09 [12.82–22.54] |
| Main CPU/frame p95 (ms) | 0.40 [0.34–0.56] | 0.39 [0.27–0.42] |
| Sampled peak footprint (MiB) | 40.97 [40.89–41.08] | 36.83 [36.42–36.91] |
| Probe p95 (ms) | 0.19 [0.19–0.20] | 0.15 [0.14–0.21] |
| Peak active cells | 3 [3–3] | 3 [3–3] |
| Mean active cells | 3 [3–3] | 3 [3–3] |
| React row renders | 3 [3–4] | 3 [3–3] |
| Blank frames | 0 [0–0] | 0 [0–0] |
| Unsettled frames | 0 [0–0] | 0 [0–0] |
| Distinct sampled visible rows | 3 [3–3] | 3 [3–3] |

### Jump to index 1999

| Metric | React Nitro List | ShadowList |
|---|---:|---:|
| Latency (ms) | 16.66 [16.65–16.67] | 16.66 [16.63–16.67] |
| Average FPS | 60.00 [60.00–60.00] | 60.00 [60.00–60.00] |
| Frame p50 (ms) | 16.67 [16.67–16.67] | 16.67 [16.67–16.67] |
| Frame p95 (ms) | 16.70 [16.69–16.70] | 16.69 [16.68–16.70] |
| Frame p99 (ms) | 16.78 [16.70–16.95] | 16.73 [16.70–16.74] |
| Intervals >16.7 ms | 2 [1–4] | 1 [1–5] |
| Intervals >33 ms | 0 [0–0] | 0 [0–0] |
| Estimated missed vsyncs | 0 [0–0] | 0 [0–0] |
| Hitch ms/s | 0.38 [0.35–0.59] | 0.34 [0.29–0.52] |
| Process CPU (ms) | 22.11 [17.31–23.85] | 19.41 [12.25–21.03] |
| Main-thread CPU (ms) | 21.38 [16.76–23.04] | 18.74 [11.87–20.28] |
| Main CPU/frame p95 (ms) | 0.39 [0.33–0.47] | 0.32 [0.29–0.35] |
| Sampled peak footprint (MiB) | 40.63 [40.10–40.86] | 37.96 [37.61–38.13] |
| Probe p95 (ms) | 0.16 [0.15–0.17] | 0.13 [0.12–0.14] |
| Peak active cells | 2 [2–2] | 2 [2–2] |
| Mean active cells | 2 [2–2] | 2 [2–2] |
| React row renders | 2 [2–2] | 2 [2–2] |
| Blank frames | 0 [0–0] | 0 [0–0] |
| Unsettled frames | 0 [0–0] | 0 [0–0] |
| Distinct sampled visible rows | 2 [2–2] | 2 [2–2] |

### Single visible row update

| Metric | React Nitro List | ShadowList |
|---|---:|---:|
| Latency (ms) | 16.64 [16.64–33.30] | 16.66 [16.62–16.68] |
| Average FPS | 59.00 [59.00–59.02] | 60.00 [60.00–60.00] |
| Frame p50 (ms) | 16.67 [16.67–16.67] | 16.67 [16.66–16.67] |
| Frame p95 (ms) | 17.99 [16.71–18.28] | 16.69 [16.68–16.70] |
| Frame p99 (ms) | 31.77 [31.73–33.30] | 16.72 [16.69–16.74] |
| Intervals >16.7 ms | 11 [4–14] | 1 [0–4] |
| Intervals >33 ms | 0 [0–1] | 0 [0–0] |
| Estimated missed vsyncs | 1 [1–1] | 0 [0–0] |
| Hitch ms/s | 20.85 [16.74–22.93] | 0.31 [0.26–0.43] |
| Process CPU (ms) | 40.96 [33.29–42.74] | 23.40 [17.38–26.96] |
| Main-thread CPU (ms) | 39.69 [32.13–41.29] | 22.59 [16.89–26.01] |
| Main CPU/frame p95 (ms) | 1.45 [0.61–1.48] | 0.62 [0.46–0.66] |
| Sampled peak footprint (MiB) | 40.42 [40.05–40.60] | 36.83 [35.85–37.61] |
| Probe p95 (ms) | 0.20 [0.17–0.22] | 0.13 [0.12–0.24] |
| Peak active cells | 2 [2–2] | 2 [2–2] |
| Mean active cells | 2 [2–2] | 2 [2–2] |
| React row renders | 2 [2–2] | 1 [1–1] |
| Blank frames | 0 [0–0] | 0 [0–0] |
| Unsettled frames | 0 [0–0] | 0 [0–0] |
| Distinct sampled visible rows | 2 [2–2] | 2 [2–2] |

### Equal-content replaceData

| Metric | React Nitro List | ShadowList |
|---|---:|---:|
| Latency (ms) | — | — |
| Average FPS | 60.00 [59.02–60.00] | 60.00 [60.00–60.00] |
| Frame p50 (ms) | 16.67 [16.66–16.67] | 16.67 [16.67–16.67] |
| Frame p95 (ms) | 16.69 [16.68–17.37] | 16.69 [16.69–16.70] |
| Frame p99 (ms) | 16.71 [16.71–32.62] | 16.75 [16.70–16.84] |
| Intervals >16.7 ms | 1 [1–9] | 2 [0–6] |
| Intervals >33 ms | 0 [0–0] | 0 [0–0] |
| Estimated missed vsyncs | 0 [0–1] | 0 [0–0] |
| Hitch ms/s | 0.35 [0.30–19.96] | 0.39 [0.27–0.58] |
| Process CPU (ms) | 27.38 [24.20–29.17] | 21.89 [20.75–23.34] |
| Main-thread CPU (ms) | 26.71 [23.62–28.65] | 21.81 [20.67–23.29] |
| Main CPU/frame p95 (ms) | 0.30 [0.26–0.33] | 0.28 [0.25–0.31] |
| Sampled peak footprint (MiB) | 40.06 [39.89–40.52] | 36.10 [35.77–36.24] |
| Probe p95 (ms) | 0.16 [0.13–0.18] | 0.14 [0.14–0.14] |
| Peak active cells | 2 [2–2] | 2 [2–2] |
| Mean active cells | 2 [2–2] | 2 [2–2] |
| React row renders | 0 [0–0] | 0 [0–0] |
| Blank frames | 0 [0–0] | 0 [0–0] |
| Unsettled frames | 0 [0–0] | 0 [0–0] |
| Distinct sampled visible rows | 2 [2–2] | 2 [2–2] |

### Full replaceData

| Metric | React Nitro List | ShadowList |
|---|---:|---:|
| Latency (ms) | 16.96 [16.66–33.32] | 16.65 [16.65–16.68] |
| Average FPS | 59.02 [59.01–60.00] | 60.00 [60.00–60.00] |
| Frame p50 (ms) | 16.67 [16.67–16.67] | 16.67 [16.67–16.67] |
| Frame p95 (ms) | 16.71 [16.69–16.96] | 16.70 [16.69–16.70] |
| Frame p99 (ms) | 31.74 [16.70–33.32] | 16.71 [16.71–16.86] |
| Intervals >16.7 ms | 5 [1–6] | 3 [1–3] |
| Intervals >33 ms | 0 [0–1] | 0 [0–0] |
| Estimated missed vsyncs | 1 [0–1] | 0 [0–0] |
| Hitch ms/s | 16.80 [0.35–17.27] | 0.34 [0.31–0.52] |
| Process CPU (ms) | 30.55 [22.19–34.42] | 23.57 [22.07–26.20] |
| Main-thread CPU (ms) | 29.54 [21.43–33.59] | 23.51 [21.98–26.12] |
| Main CPU/frame p95 (ms) | 0.33 [0.31–0.41] | 0.28 [0.27–0.32] |
| Sampled peak footprint (MiB) | 40.61 [40.08–41.06] | 36.38 [36.22–37.08] |
| Probe p95 (ms) | 0.17 [0.14–0.21] | 0.14 [0.13–0.15] |
| Peak active cells | 2 [2–2] | 2 [2–2] |
| Mean active cells | 2 [2–2] | 2 [2–2] |
| React row renders | 3 [3–3] | 2 [2–2] |
| Blank frames | 0 [0–0] | 0 [0–0] |
| Unsettled frames | 0 [0–0] | 0 [0–0] |
| Distinct sampled visible rows | 2 [2–2] | 2 [2–2] |

## Phase 3 optimization record

The adapter-only investigation found that the requested measurement-to-mount reuse already exists: `measureCellAtRow` stores the cell in `_mounted` by key, and `mountRow` takes that same cell without calling the data source again. The adapter's item/version/index/width guard already skips an unchanged bind. A second adapter cache would duplicate ownership. A regression test now verifies object identity and one bind across measurement and mount.

The retained changes recycle outgoing item cells before incoming allocation, including allocation during measurement; protect the measured/mounted ranges, persistent and held rows; preserve outgoing headers and deleted cells until after mounting; and detach pooled views while retaining reusable cell objects/IDs. Within each existing type pool, an exact previous-row match is preferred; otherwise the farthest pooled row is reused, preserving nearby content for reversals. This changes no binding correctness rule: the adapter still checks item key/version/index/width before skipping. No arbitrary pool cap, new overscan setting, or new public configuration is used. React portal IDs stay bounded by the native pool instead of creating fresh portal roots to replace discarded cells.

A core change was necessary for the remaining avoidable measurement work. The host driver previously measured the whole range selected from estimates even when an early tall row pushed its tail outside the window. Nine added lines track accumulated growth and stop that single-column, non-inverted sequential batch at the window/overscan boundary. The existing correction loop then selects the corrected range. Batched callbacks, grids and inverted measurement retain their original behavior. A 1,000-point first row with a 100-point estimate now requires one measurement to fill a 600-point viewport.

`phase3/optimization.patch` contains the complete final diff, including regression tests. `phase3/v1-source.tar.gz` and `phase3/v1.patch` preserve the first tested lifecycle implementation. `phase3/attempts.json` records rejected/revised attempts. Historical Phase 2 raw results and the complete report remain available (`phase3/report-phase2.md`); superseded exploratory trials are retained but excluded from aggregates.

| Scenario / metric | Nitro Phase 2 | Nitro Phase 3 | Shadow Phase 2 | Shadow Phase 3 |
|---|---:|---:|---:|---:|
| Cold latency ms | 1838.61 [1817.07–1967.27] | 1977.34 [1918.53–2085.21] | 1831.26 [1804.62–1894.27] | 1939.08 [1885.99–3348.23] |
| Slow CPU ms | 1207.86 [1190.03–1314.20] | 948.21 [925.10–1009.59] | 994.86 [971.63–1010.63] | 758.26 [734.04–978.46] |
| Fast CPU ms | 6866.54 [6758.48–6978.69] | 6472.88 [6330.42–6605.52] | 4405.27 [4333.69–4438.75] | 4211.29 [4125.74–4291.41] |
| Fast p99 ms | 21.03 [17.00–33.28] | 18.24 [17.61–18.27] | 16.98 [16.95–17.02] | 16.89 [16.87–16.92] |
| Fast peak MiB | 47.35 [46.38–49.06] | 46.88 [46.64–47.89] | 52.17 [51.17–53.02] | 46.10 [45.60–47.56] |
| Fast React renders | 2494 [2472–2512] | 2519 [2511–2527] | 2679 [2675–2685] | 2575 [2553–2585] |
| Single update latency ms | 33.32 [33.27–33.33] | 16.64 [16.64–33.30] | 16.67 [16.61–16.73] | 16.66 [16.62–16.68] |
| Full refresh latency ms | 33.28 [33.27–33.32] | 16.96 [16.66–33.32] | 16.65 [16.63–16.65] | 16.65 [16.65–16.68] |

### Pool ordering: v1 → v2

Both variants have five alternating pairs. The second change reduces renders at the cost of some footprint relative to v1; footprint is still at parity with the unmodified Nitro control. This tradeoff is retained to reduce the remaining render gap without enlarging the mount window or introducing an allocation cap. The matched diagnostics retained eight cells in v1 and nine in v2; the footprint cost is included here.

| Metric | Nitro v1 | Nitro v2 | Shadow v1 | Shadow v2 |
|---|---:|---:|---:|---:|
| Fast CPU ms | 6891.53 [6687.70–7083.96] | 6822.21 [6734.83–7011.13] | 4463.03 [4407.91–4508.56] | 4484.26 [4385.30–4506.51] |
| Fast peak MiB | 47.81 [46.61–48.47] | 46.67 [45.50–47.75] | 44.42 [44.03–44.71] | 46.21 [45.94–47.36] |
| Fast React renders | 2519 [2500–2528] | 2518 [2457–2535] | 2591 [2588–2602] | 2563 [2544–2578] |
| Fast delivered intervals | 1428 [1423–1432] | 1423 [1420–1429] | 1441 [1440–1441] | 1441 [1440–1441] |

### Restore attachment during configuration (v3)

Final review found that detaching the reuse pool had moved reattachment until after data-source configuration. A new assertion demonstrated four reused cells without a window during configuration (expected zero). One added line reattaches each dequeued cell before `prepareForReuse`, restoring the original kit contract. The assertion and all 66 UIKit / 238 AppKit tests pass. `phase3/attachment-regression-before.log` records the expected failure; the failed xcodebuild runner hung after reporting the assertion and was terminated by its owned PID. No other process or simulator was stopped.

The full five-pair benchmark was repeated after this compatibility correction. Unrelated host builds appeared during this cohort; `phase3/host-load.jsonl` records read-only CPU/load observations. These trials are retained without selecting by FPS or render count. Timing/trajectory shifts in this cohort must not be attributed to the one-line correction.

### Same final binary: two complete cohorts

The confirmation label was chosen before running and reverses screen order. All ten final-code pairs remain in the raw results; the primary tables use the later complete confirmation, with no FPS-based exclusions. Unrelated build load was high during v3 and the start of confirmation, then subsided (read-only snapshots: compiler/Java/Xcode CPU about 780% earlier, 0–0.2% later). Neither cohort is a controlled idle-host experiment; the early confirmation trial is retained.

| Fast metric | Nitro v3 | Shadow v3 | Nitro confirmation | Shadow confirmation |
|---|---:|---:|---:|---:|
| CPU ms | 9405.30 [8485.30–10029.06] | 4229.08 [4157.94–4548.66] | 6472.88 [6330.42–6605.52] | 4211.29 [4125.74–4291.41] |
| Peak MiB | 48.92 [47.00–51.89] | 46.81 [46.52–47.49] | 46.88 [46.64–47.89] | 46.10 [45.60–47.56] |
| React renders | 2386 [2352–2394] | 2565 [2564–2580] | 2519 [2511–2527] | 2575 [2553–2585] |
| Delivered intervals | 1375 [1351–1387] | 1441 [1440–1441] | 1429 [1427–1433] | 1440 [1440–1441] |
| FPS | 57.25 [56.25–57.75] | 60.00 [60.00–60.00] | 59.54 [59.42–59.71] | 60.00 [60.00–60.00] |

In the confirmation cohort, the remaining raw-render difference is **2.2%**; the primary unadjusted counts take precedence over the smaller gap in v2. Different frame delivery changes how many intermediate rows the wall-clock script visits. These loaded-host observations cannot establish that the compatibility fix caused the difference.

The initial mount-first attempt failed two existing section-rotor tests: reusing an outgoing header changed the accessibility target retained by the previous rotor result. That ordering was reverted for headers. Additional AppKit coverage caught three deletion/animation/swipe assertions: a deleted cell could be reused before the existing completion observation. Deleted cells retain the original ordering as well. These are real corrected regressions, not tests weakened to accept the new behavior.

### Evidence and remaining gap

The separate v2 Time Profiler/signpost recordings are saved as `profiles/phase3-v2-*` (compressed trace archives, exported samples/signposts, summaries, heap and VM captures). Within the fast signpost, weighted main-thread samples total 8,924 ms for Nitro and 4,903 ms for Shadow. Nitro flow-layout `_didPerformUpdateVisibleCellsPassWithLayoutOffset:` accounts for 4,335 ms; Shadow measurement accounts for 1,796 ms, mounting 763 ms and stale recycling 188 ms. These are nested inclusive samples, not additive stage costs, and profiling perturbs the trajectory. The profiles support the location of CPU work; their numbers are not substituted into timing results. Xctrace warned about a missing state-table input source, but CPU and signpost tables were populated and exported.

Phase 2's CPU-only profiles attributed much of Nitro's fast-scroll main-thread work to UICollectionView flow-layout bookkeeping. Shadow's extra retained roots came from allocating a new viewport before returning old cells, with per-type pools retaining that high-water count. The SDK retains a React portal slot for each native cell ID until the item leaves the dataset; dropping native cells without releasing/reusing those IDs would not solve the problem.

A separate temporary diagnostic build (`phase3/diagnostic-only.patch`, removed before timing) recorded 2,523 cell requests using eight cell IDs, 1,720 distinct measurement requests with **zero repeated measurements**, 14 unchanged dequeue skips, and 11 occasions where another pooled cell already represented the requested item. Its heap confirmed eight FeedCells; VM data showed 1,680 KiB resident/dirty CoreAnimation memory versus the historical 9,024 KiB profile. This is supporting lifecycle evidence, not a byte-exact attribution of the sampled peak. Stack collection perturbed that diagnostic's frame trajectory, so none of its timing/render totals enters the benchmark aggregates.

A second, lightweight v2 diagnostic adds the same visible-entry counter to both hosts, with no forced layout. Three alternating pairs are saved in `phase3/visible-entry-runs/`; the temporary patch is `phase3/visible-entry-diagnostic.patch` and was removed before the delivery build. A visible entry is an item present in the current sampled viewport but absent from the previous sample; it includes revisits and is not a unique-row count.

| Fast diagnostic, median [min–max], 3 pairs | Nitro | Shadow |
|---|---:|---:|
| Delivered frame intervals | 1428 [1427–1430] | 1441 [1440–1441] |
| Visible-row entries | 2395 [2378–2400] | 2558 [2548–2559] |
| React row renders | 2524 [2511–2524] | 2573 [2564–2574] |
| Renders minus sampled entries | 129 [124–133] | 15 [15–16] |
| Retained native cells after the first pair | 8 | 9 |
| Post-run resident/dirty CoreAnimation | 4464 KiB | 1680 KiB |
| Post-run footprint (not fast sampled peak) | 40.3 MiB | 36.9 MiB |

Shadow presents **6.8% more visible entries**, while rendering **1.9% more rows** in this diagnostic. The subtraction is not a direct count of wasted renders: caching, preparation and cells visited between samples affect it. It does demonstrate that the raw render totals are not equal-work counts. The primary five-pair results remain unadjusted.

**Remaining gaps:** the final raw render count is 2,575 versus 2,519 (+2.2%), down from the Phase 2 gap of +7.4%. The final diagnostic retains eight FeedCells versus seven NativeListCells; the v2 audit retained nine versus eight. Both improved substantially from Phase 2. The final sampled fast peak is 46.10 MiB [45.60–47.56] versus 46.88 MiB [46.64–47.89]; the overlapping ranges support removal of the previous excess, not proof of a memory advantage. Tiny reversals remain in some latency/frame/launch-memory medians (for example single-update latency 16.66 versus 16.64 ms and cold footprint 31.27 versus 31.17 MiB); they are not evidence of meaningful regressions at this sampling resolution. The final cohort is shown above; none of these small samples is a formal equivalence test. On-par-or-better on every raw metric has **not** been established. Further attempts would need to distinguish required visible work from preparation before trading more cache retention for fewer renders; changing the Nitro window or slowing its script would invalidate this comparison.

A separate final-production run per host, with no temporary counters or profiler attached, is saved in `phase3/final-retained/`. After the complete script, heap snapshots contain **7 NativeListCells and 8 FeedCells**. Resident/dirty CoreAnimation is **3,712 KiB / 1,680 KiB**; post-run `vmmap` footprint is **39.9 / 35.8 MiB**. These snapshots are excluded from timing aggregates and are not fast-stage peaks. Counts vary with the sampled trajectory: the earlier v2 audit was 8/9. The final snapshot still retains one more Shadow cell, while its backing-store footprint is lower. No fixed eight-cell cap is claimed.

The wall-clock fast scenario presents different offset samples when one host misses display intervals; the hosts also update estimated content extents differently. Raw renders therefore combine useful visible work, revisits, and preparation. Faster delivery does not imply fewer renders, and equal estimatedItemSize cannot make the private UIKit preparation/estimation algorithm identical. The remaining raw count is reported without subtracting work or slowing Nitro. No React component was replaced by native row UI or hidden from the render counter.

### Validation

- UIKit: all **66 tests passed**, including five new lifecycle/pool regression tests.
- Core: all **670 tests passed**, including the tall-row regression.
- AppKit: all **238 tests passed** after preserving deleted-cell ordering; its sources share the changed mount implementation.
- Final Release build, full-feed verification and any additional trial results are recorded in `validation.json` and `phase3/` logs.

## Verification and video

- Release build and TypeScript checks pass.
- `scripts/verify.py` traverses all 2,000 rows on both hosts, checking identity, loaded/clipped images, cell/text/photo heights and arrival at the end. It asserts geometry parity within 1 pt and exactly 666 photo rows. The final sweep took 1,438 steps per host, covered heights 97–604 pt, and found **zero geometry difference** across all recorded row/text/image fields. Fresh reports and end screenshots are retained in this directory.
- `comparison.mp4` is the retained Phase 2 recording because row appearance and scripted behavior remain unchanged; it is not new Phase 3 performance evidence. It uses two separate `simctl io recordVideo` runs of `--benchmark video`: the same 15-second slow pass and 24-second fast pass. The starts are aligned from launch/content timing, then composed with ffmpeg and labelled **React Nitro List** / **ShadowList**. It is H.264, 932 × 714, 30 FPS, **39.27 seconds / 8,528,500 bytes (8.53 MB)**. The installed ffmpeg lacks `drawtext`; the script creates the text banner with macOS AppKit and overlays it with ffmpeg. Recording timing is not included in performance results.
- Stale phase-1 Debug/photos/top screenshots and the old validation/inventory were removed or regenerated. The iPhone Duo simulator's system status panel overlays part of the upper-right viewport; this affects both recordings and is not app content.

## Reproduce

From `examples/react-nitro-demo`, with this repository present at the same relative package layout:

```sh
npm exec --yes --package=bun@1.4.5 -- bun install --frozen-lockfile
npm exec --yes --package=bun@1.4.5 -- bun run typecheck
# Only if this dedicated simulator is stopped:
xcrun simctl boot B2615FE6-749C-4B82-B371-8BA47A89790E
npm exec --yes --package=bun@1.4.5 -- bun run ios --build-only --release --device B2615FE6-749C-4B82-B371-8BA47A89790E
xcrun simctl install B2615FE6-749C-4B82-B371-8BA47A89790E .nitro/build/Build/Products/Release-iphonesimulator/ReactNitro.app
xcrun simctl launch --terminate-running-process B2615FE6-749C-4B82-B371-8BA47A89790E com.example.shadowlistnitro --screen nitro
xcrun simctl launch --terminate-running-process B2615FE6-749C-4B82-B371-8BA47A89790E com.example.shadowlistnitro --screen shadow
python3 scripts/bench.py --label reproduction --runs 5 --first shadow
python3 scripts/verify.py
python3 scripts/video.py
python3 scripts/profile.py --label reproduction
```

Run these commands sequentially, not concurrently. Use a new result label for a changed source. The collector retains existing trials and rejects failed/mismatched-source reuse. Final headline cohort is `phase3_confirmation_v3`; Phase 2 baselines and intermediate Phase 3 cohorts are preserved; superseded exploratory runs are retained but excluded. Direct scripted launches append `--benchmark all`, `--benchmark updates` or `--benchmark video`; the app writes `Documents/benchmark.json` in its simulator data container. The Python runner supplies `SIMCTL_CHILD_BENCH_LAUNCH_EPOCH` for end-to-end cold timing. Debug builds explicitly reject benchmark mode.

To reproduce Phase 2 native behavior, use a disposable copy of this repository and reverse the native patch from the repository root: `git apply --reverse --check examples/react-nitro-demo/artifacts/phase3/optimization.patch`, then `git apply --reverse examples/react-nitro-demo/artifacts/phase3/optimization.patch`. Build/install and run a new label with the same corrected harness. Reapply the patch to restore Phase 3. For the older pre-callback adapter, additionally restore only `Modules/ShadowFeed/ios/FeedListView.swift` from `artifacts/baseline-source.tar.gz`. No commit/stash/reset is needed.

Package checks, from the repository root (run separately from timing trials):

```sh
cmake -S packages/shadowlist-core-tests -B /tmp/shadowlist-phase3-core -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/shadowlist-phase3-core -j 8
/tmp/shadowlist-phase3-core/shadowlist_core_tests
(cd packages/shadowlist-uikit && xcodebuild test -scheme ShadowListKitTests-Package -destination 'platform=iOS Simulator,id=B2615FE6-749C-4B82-B371-8BA47A89790E' -parallel-testing-enabled NO -maximum-concurrent-test-simulator-destinations 1 -collect-test-diagnostics never -derivedDataPath /tmp/shadowlist-phase3-tests)
swift test --package-path packages/shadowlist-appkit --scratch-path /tmp/shadowlist-phase3-appkit
```

The profiler command is `xcrun xctrace record --device B2615FE6-749C-4B82-B371-8BA47A89790E --template 'Time Profiler' --instrument os_signpost --attach <app-pid> --time-limit 50s --output <path>.trace --no-prompt`. `profile.py` waits for launch, runs it for each host, then saves `heap -s --noContent <pid>` and `vmmap -summary <pid>`. Export with:

```sh
xcrun xctrace export --input artifacts/profiles/reproduction-nitro.trace --xpath '/trace-toc/run[@number="1"]/data/table[@schema="time-profile"]' --output /tmp/nitro-profile.xml
xcrun xctrace export --input artifacts/profiles/reproduction-nitro.trace --xpath '/trace-toc/run[@number="1"]/data/table[@schema="os-signpost" and @category="PointsOfInterest"]' --output /tmp/nitro-signposts.xml
python3 scripts/summarize_profile.py nitro
```

Repeat those three export/summary commands with `shadow`. For ordinary Debug launches, omit `--release` in the build and install `.nitro/build/Build/Products/Debug-iphonesimulator/ReactNitro.app`; use the same `--screen` launch commands without `--benchmark`.

## LOC inventory and files outside examples

The complete package diff is in `phase3/optimization.patch`. Physical LOC and net changes are listed below; no unrelated workspace changes were made.

| File outside examples | Added / removed | Current LOC |
|---|---:|---:|
| `packages/shadowlist-core-tests/tests_host_list_driver.cpp` | +12 / −0 | 1687 |
| `packages/shadowlist-core/host/ListDriver.cpp` | +9 / −0 | 1174 |
| `packages/shadowlist-uikit/Sources/ShadowListKit/Internal/ShadowListKitListCell+Private.h` | +1 / −0 | 40 |
| `packages/shadowlist-uikit/Sources/ShadowListKit/Internal/ShadowListKitListView+Private.h` | +1 / −0 | 745 |
| `packages/shadowlist-uikit/Sources/ShadowListKit/ShadowListKitListView+Passes.mm` | +72 / −9 | 1482 |
| `packages/shadowlist-uikit/Tests/ShadowListKitTests/CellReuseTests.swift` (new) | +131 / −0 | 131 |

Temporary cell-audit instrumentation was removed. The demo changes are `scripts/bench.py` (+3/−1 versus the corrected Phase 2 source, 101 current LOC) for provenance/notes and README documentation (48 current LOC), plus artifacts. Shared rows, data source, native adapter and timing harness retain their Phase 2 production code. The app/kit/core SHA-256 matches the final timing cohort: `cbeca2283604a0dc73bd3e7a50bd3864ada03f1d6b8a9d66267cd89049f4c6c4`. `files.tsv` inventories the demo sources; `validation.json` records delivery hashes. No commit, stash or push was performed.
