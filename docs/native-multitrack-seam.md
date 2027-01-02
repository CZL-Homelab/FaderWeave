# Native multitrack seam responsibility and memory account · 原生分轨接缝责任与内存账目

This is an offline R&D boundary for the device-free native multitrack
pieces. Production still records one post-limiter bus; none of these
pieces opens a device or file, and no shared clock, multi-device
synchronisation or hard-realtime guarantee is claimed.

本页只记录设备无关的原生分轨 R&D 边界。生产仍只录一条限幅后总线；这些部件不打开设备或文件，也不声称真实共享时钟、多设备同步或硬实时保证。

## Responsibility table · 调用责任表

| Caller / stage | Owns | Must do | Must not |
| --- | --- | --- | --- |
| Capture source / callback | Source `fw::Frame` spans for the whole synchronous call | Supply one ordered batch matching the reviewed roster, fixed block size, finite samples and the bound ticket/trusted domain assertion | Mutate or invalidate source spans during the call; treat metadata as clock proof |
| `SameClockSyntheticBlockProducer` (test seam, `tests/desktop/multitrack_capture_seam.hpp`) | Pre-allocated per-track byte buffers | Validate the whole batch first, pack LE, then call `SameClockStemAssembler::accept()` in roster order; surface staging faults explicitly; fail closed on full/error | Copy/pack partially before validation; write a sink; allocate during `pushBlock`; retry a failed take |
| `SameClockBlockOwner` (R&D, `apps/native/audio/same_clock_block_owner.hpp`) | References to assembler, staging and coordinator | Call `submit()` once per complete callback with distinct ordered output views; use `CanonicalBlockCopies` explicitly for legitimate one-source multi-tap into independent pre-allocated views | Pass aliased views as independent stems; treat `duplicate_view` as proof of same data; assume stop/abort seals the take |
| `CanonicalBlockCopies` (R&D helper) | One bounded byte buffer per track slot | Copy each source view (possibly the same source twice) into distinct slots during `prepare()`; check shape before writing | Allocate in `prepare()`; feed its own storage back as input; claim hardware-clock provenance |
| `SameClockStemAssembler` (`apps/native/audio/multitrack_assembler.hpp`) | Pre-allocated per-track staging buffers | Check bound ticket/domain/kind/frame/count; store each planned track once; call `MultiTrackStaging::tryEnqueue()` once when all tracks are present; discard pending partial on stop/abort; fail closed on staging error | Issue tickets, call `start()`, enqueue a partial block, or retry rejected payload into a later interval |
| `MultiTrackStaging` (`apps/native/audio/multitrack_staging.hpp`) | Bounded SPSC ring slots + one consumer scratch slot | Producer writes while open and `head - tail < capacity`; consumer copies to scratch then releases `tail`; return explicit `full` and sticky overflow; use `requestAbort()` → producer quiesce → `completeAbort()`; `start()` only from quiescent terminal empty ring | Overwrite an old block, silently drop on full, start a new generation while non-quiescent, or accept a stale/foreign ticket |
| `StagingWriterAdapter` (`apps/native/audio/multitrack_writer.hpp`) | References to staging and coordinator; single consumer thread | Bind a running coordinator ticket matching the staging binding; dequeue one block per `pumpOnce()`; apply per-block mute by planned kind; surface overflow as non-retryable and finish only after producer ack + closed empty ring | Call producer-only `stopDrain()`/`producerStop()`, seal twice, finish after failure/abort, or rebind a terminal adapter |
| `MultiTrackTakeCoordinator` / `fw::MultiTrack` | Authorization gate, sink bindings, common committed prefix | Accept only the current ticket; append every track for one shared frame range and seal each sink exactly once to the last common committed prefix; distinguish complete from recovered prefix and explicit failed-seal disposition | Treat a failed/cancelled seal as complete, write after terminal failure, or reuse a generation/ticket |
| `multitrack_control` prepared helper (`apps/native/audio/multitrack_prepared_control.hpp`) | References to existing controls only; no files, paths or sinks | Validate shape/roster, arm before caller-owned files exist, bind/begin/start owner/writer in order, report the failing stage, roll back only controls acquired by this activation (quiesce a bound owner, abort started staging, stop/reset coordinator), and expose the allocation-free callback handoff gate | Open/create/rename/delete files, own permissions, leak paths, leave an open owner on aborted staging, bypass coordinator authorization, or claim hard realtime |

Ownership/quiescence: the staging and coordinator outlive the assembler,
owner and writer adapter. One producer thread calls producer entry
points sequentially; one consumer thread calls writer entry points
sequentially. A generation/ticket is never reused; a retained token
from an old take is refused by a new take's assembler, staging, owner,
producer or writer. Old/foreign tokens cannot attach to a new take.

## Actual bounded storage · 实际有界存储

Let `T` = track count (≤ 3), `B` = `bytesPerFrame` (≤ 8), `F` =
`maxFramesPerBlock` (≤ 4096), `C` = staging `capacityBlocks` (≤ 256).
Sizes below are payload byte buffers; small object/vector headers and
allocator overhead are separate and platform-dependent.

| Object | Payload allocation at construction | Maximum payload at caps |
| --- | --- | --- |
| `MultiTrackStaging(C, T, B, F)` | `(C + 1) · T · F · B` (C ring slots + one consumer scratch) | `257 · 3 · 4096 · 8 = 25,264,128` bytes (~24.1 MiB) |
| `SameClockStemAssembler` | `kMaxMultiTracks · F · B` | `3 · 4096 · 8 = 98,304` bytes |
| `SameClockSyntheticBlockProducer` (test seam) | `kMaxMultiTracks · F · B` | `98,304` bytes |
| `CanonicalBlockCopies(maxTracks, F, B)` | `maxTracks · F · B` | `98,304` bytes |
| `SameClockBlockOwner` | none (fixed arrays only) | ~0 heap bytes |
| `StagingWriterAdapter` | none owned | 0 own buffers |

Hot-path notes:

- `SameClockBlockOwner::submit()`, `SameClockSyntheticBlockProducer::pushBlock()`
  and `CanonicalBlockCopies::prepare()` do not allocate; full/rejection
  paths copy nothing and leave the committed prefix untouched.
- `StagingWriterAdapter` itself owns no buffers, but `MultiTrack::push()`
  may allocate one zero-fill buffer of up to `F · B` = 32,768 bytes for
  a muted batch, and `coordinator.status()` copies plan/destination
  strings. The writer path is therefore not claimed allocation-free or
  hard-realtime.
- Deterministic barrier tests verify bounded, non-blocking producer
  work while a writer is stalled in a sink; they use no timing threshold
  and make no scheduling-latency claim.

## Verification anchors · 验证入口

- `tests/desktop/same_clock_block_owner_tests.cpp`: owner contract,
  canonical copy for one-source multi-tap, stalled-writer barrier,
  zero-allocation full rejection, callback handoff gate, failed
  activation rollback, producer/writer failure cleanup plus fresh
  generation retry without touching old artifacts, and prepared-control
  lifecycle failures, terminal status, drain completion and next-take
  reset using the real provider/writer/assembler code.
- `tests/desktop/multitrack_capture_producer_tests.cpp`: whole-batch
  validation, zero-allocation push, stale-token isolation, threaded
  drain/abort/full refusal.
- `tests/desktop/multitrack_writer_tests.cpp`: non-retryable overflow,
  reason/prefix stability, drain/abort handshake, foreign ticket checks.
- `tests/desktop/multitrack_wav_tests.cpp`: varied block sizes
  (1, 3, 48, 480, 4096 frames), near-max 64-bit origin interval through
  exclusive 2^32, stop/seal small disposable WAV readback, boundary
  retry, old-token rejection on a newer take, transactional prepared
  take creation/rollback, ordered manifest readback, combined nth-track
  flush/seal failure disposition, owner/generation-bound manifest
  rejection of same-layout older-take artifacts, repeated finalization
  and partial flush/close/seal/patch fault synthesis with retained-file
  preservation, recyclable reset without overwriting retained files,
  owned-handle seal/cleanup safety against replaced paths, symlinks,
  hardlinks and normalization failure, aborted-prefix and failed-read
  classification, and a synthetic end-to-end callback orchestration
  probe with zero-allocation handoff/push and real WAV readback.
- `tests/desktop/multitrack_prepared_take.hpp` (test seam): validates
  geometry/roster/destination classification before creating disposable
  sinks, delegates control sequencing/rollback to the native prepared
  helper, registers only a fully bound take, and rolls back only files
  created by that failed attempt through the sink's owned-handle file
  identity check; a pre-existing file, symlink, dangling symlink,
  unrelated hardlink or replaced path is never overwritten or removed.
- `tests/desktop/multitrack_take_readback.hpp`:
  `buildTakeReadbackManifest()` records the observed generation,
  ordered roster, shared origin interval, common committed prefix and
  explicit complete/incomplete reason from a real coordinator snapshot
  plus readback-validated artifacts. Its owner/generation-bound overload
  requires the coordinator status, expected owner and every artifact's
  owner identity to name the same gate generation. Metadata alone never
  fabricates a track, file or complete outcome.
- `tests/desktop/same_clock_block_owner_tests.cpp`: preparation
  allocation fault injection leaves the old take untouched, refuses
  partial owner/producer binding, and requires an explicit fresh token
  before any newer take can produce.
- Prepared handoff preconditions are all control-period/allocation
  checks: running coordinator, open fresh staging, open owner, bound
  writer, same issuer/generation/ticket/trusted domain, plus caller
  ownership of open exclusive sinks and their permissions. The callback
  push path remains allocation-free; temporary asynchrony in tests is
  barrier-simulated and makes no hard-realtime or real-clock claim.

## Next minimal native callback/worker interface (R&D, unwired) · 下一阶段最小回调/工作线程接口

The existing prepared objects already form the minimal callback-consumable
handle: `PreparedWavTake` (or caller-owned control objects), the
allocation-free `callbackHandoffReady()` gate and
`SameClockBlockOwner::submit()`. The synthetic orchestration probe in
`tests/desktop/multitrack_wav_tests.cpp` drives one coherent callback into
independent disposable WAV sinks with zero heap allocation in the gate
and push, then explicit producer stop, writer drain/ack and owner-bound
WAV readback. No extra wrapper type is added while unwired; this is R&D
only and opens no audio device, real clock, recording or host session.

The next integration step stays offline and device-free until a
separate reviewed change wires it; none of the interfaces below exists
in production or in Session/Recorder today.

- **Capture callback boundary** (`NativeCaptureWorker`, single
  producer thread): a reviewed capture source calls one method per
  complete callback with the already-bound generation/ticket and
  caller-asserted trusted clock domain:
  `OwnerResult onBlock(std::uint64_t generation, TakeTicket ticket,
  ClockDomain assertedDomain, std::span<const OutputBlock> orderedOutputs,
  std::uint32_t firstFrame, std::uint32_t count,
  std::span<const bool> muted);`
  It forwards to `SameClockBlockOwner::submit()` exactly once. The
  callback must supply every planned track once in roster order, must
  not allocate, open files, take sinks or lock, and must return an
  explicit refusal without retrying into a later interval. `stop()` and
  `abort()` forward producer quiesce only; the writer owns the terminal
  seal/ack.
- **Writer worker boundary** (`NativeWriteWorker`, single consumer
  thread): owns `StagingWriterAdapter` over caller-owned staging and
  coordinator; exposes `bool bind(TakeTicket)`, `WriterResult
  pumpOnce()`, `WriterResult drainAndFinish()`, and the existing
  request/complete abort handshake. A host worker loop decides when to
  pump; it never creates sinks, opens paths, touches Session/Recorder
  or trusts metadata as provenance. Staging and coordinator outlive the
  worker, one producer thread calls capture entries sequentially and one
  consumer thread calls writer entries sequentially.
- **Required before wiring:** a reviewed production sink factory and
  file ownership/permission/cleanup policy, user-visible fault and
  incomplete-prefix reporting, a real shared-clock verification layer
  beyond the caller assertion, and a separate device-trial review.
  Nothing here claims hard real-time scheduling, real device capture or
  cross-platform file success.
