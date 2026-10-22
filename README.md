# plainroot-state

`plainroot-state` is an independent, in-process library for typed application
state. Applications own their stores and choose their scope. It can be used by
graphical applications, command-line programs, and other consumers without a
UI, event loop, Lua runtime, settings service, or validation dependency.

The library provides immutable snapshots and optimistic transactions. A
transaction edits a private draft and publishes all its values atomically only
when its base revision is still current. A stale writer receives an explicit
conflict and decides whether and how to retry.

Persistent desktop preferences remain owned by `plainroot-settingsd`;
configuration loading remains in `plainroot-config`. Domain validation will
live in a separate library and can later be called before a state commit.

## Build and run the CLI example

The project builds on its own with Meson:

```sh
meson setup build
meson compile -C build
meson test -C build --print-errorlogs
./build/plainroot-state-cli
```

The test suite covers the C ABI, typed C++ API, update hooks, ordered
notifications, callback lifetime, queue limits, and concurrent writers racing
from the same snapshot.

Meson installs `libplainroot-state`, the C and C++ headers, and
`plainroot-state.pc`. The installed library can be consumed through
`dependency('plainroot-state')` or `pkg-config --cflags --libs plainroot-state`.

## Values and schemas

A store has an immutable schema declared at creation. It supports `bool`,
signed 64-bit integer, unsigned 64-bit integer, finite `double`, and UTF-8 text.
Every declared value begins unset. Unset is distinct from `false`, zero, and an
empty string. Reads never convert between types. Text equality compares UTF-8
bytes without Unicode normalization. Non-finite doubles are rejected and
negative zero is stored as positive zero.

The C ABI is versioned and exposes opaque store, snapshot, and transaction
handles. A key contains a schema identity, index, and declared value type; the
library checks it at each operation so a key from another store cannot be
silently reused. The C++ header provides move-only RAII handles and typed
`Key<T>` helpers over the same C implementation.

## Snapshot, transaction, and update behavior

- Snapshots are immutable and retain one consistent store revision. They stay
  readable after newer commits, store closure, and release of the caller's
  store handle.
- Transactions are based on one snapshot. Their edits are private until
  commit. A successful changed commit advances the revision once; a current
  no-op returns `UNCHANGED` without advancing it.
- Version 0.1 uses whole-store revision conflicts. A stale transaction returns
  `CONFLICT`, even if its edits would be a no-op against the newer state. A
  valid commit attempt consumes the transaction; retrying requires a new
  snapshot and transaction.
- A commit on a closed store returns `CLOSED`. Closing is idempotent, prevents
  future commits, and leaves retained snapshots readable. Releasing a handle
  does not close other retained users.
- The owner thread may clear a wakeup after close to release its borrowed
  callback context; installing a new wakeup on a closed store is rejected.
- Store and snapshot reads, store closure, and commits are synchronized.
  A transaction is single-owner and must not be used concurrently. The
  library starts no worker threads.

`Store::update` runs one transform, an optional normalizer, then an optional
check against a private draft. All callbacks run once on the calling thread
outside store locks. The transform can return `IGNORED` to cancel without a
commit; a check can return `REJECTED`. The draft is sealed before the check, so
attempted writes from that callback return `SEALED`. Callback exceptions become
`CALLBACK_FAILED`. The library never retries callbacks after a conflict.

A nested write to the same store from an update callback returns
`REENTRANT_OPERATION`. Read snapshots from callbacks are allowed. The C++
wrapper accepts lambdas through `UpdateCallbacks`; the C ABI exposes equivalent
transform, normalize, and check callbacks.

## Subscriptions and dispatch

Subscriptions name the keys they depend on. An empty key list means all keys.
Each successful changed commit captures its interested subscribers and queues
one batch with the exact before and after snapshots, revision, and changed
keys. Commits with no interested subscribers retain no history. A subscription
registered after a commit cannot receive that older queued batch.

Use `subscribe_and_snapshot` to register and read one consistent initial
snapshot. If a concurrent commit wins first, it is already reflected in that
snapshot and will not be delivered to the new subscription. If registration
wins first, the later commit is queued for it.

Each store assigns its creating thread as the dispatcher owner. Registration,
dispatch, unsubscribe, callback-data destruction, and notification discard
must run there. A CLI can call `dispatch` directly; an application event loop
can post a dispatch request to its owner thread. The library creates no worker
thread. Dispatch processes only batches present when the call begins, up to its
explicit budget; updates triggered by callbacks wait for a later dispatch.
Recursive dispatch returns `REENTRANT_OPERATION`. The dispatch report records
processed batches, callback failures, and whether work remains.

The pending-batch queue is bounded (default 1,024). If a commit needs a batch
but the queue is full, it fails with `LIMIT_EXCEEDED` before publishing any
value or revision. A wakeup callback only signals queued work and may run on a
committing thread. If it fails, the commit remains published and the caller
receives `WAKEUP_FAILED`; manual dispatch can still process the batch.

Selectors and filters may suppress delivery to one subscription. They run
before its reaction and outside store locks. Returning an error or throwing
disables that subscription, reports `CALLBACK_FAILED`, and leaves unrelated
subscribers running. Unsubscribe suppresses queued calls that have not started.
If a destroy callback was provided, it runs once on the dispatcher owner after
the active callback returns. Callers must explicitly unsubscribe active
subscriptions before releasing the store. Callback arguments are borrowed for
the duration of the callback. C callers may retain a batch or snapshot; C++
callbacks can request owned before/after snapshots from `ChangeBatchView`.

## Resource limits

The default maximums are 4,096 keys, 1 MiB per text value, 16 MiB for one
snapshot's accounted value payload, 1,024 subscriptions, and 1,024 pending
batches. Callers can override these limits through store options; zero selects
the default. Snapshot accounting includes the value slots and UTF-8 payload
bytes, but excludes allocator bookkeeping. The limits bound each transaction
draft and published snapshot, not the total memory held by snapshots that
callers retain. New store-option fields are appended, and the C API accepts the
older struct-size prefix.

## Status

The standalone store, update hooks, bounded ordered notifications, and owner-
thread dispatch are in place. `plainroot-toolkit` now adapts notifications to
its application loop, and Lua views can bind selected values to an
application-owned store. Independent validation and form state remain later
roadmap stages. See the
[state management roadmap](../plainroot-docs/plainroot-state-roadmap.md) for
the API decisions and delivery sequence.

## License

Copyright © 2026 Alexei Nasra. This project is licensed under the GNU Lesser
General Public License, version 3 or any later version. See [LICENSE](LICENSE)
and [COPYING](COPYING).
