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
configuration loading remains in `plainroot-config`. Input validation lives in
the separate `plainroot-validation` library; callers may validate and parse a
form draft before accepting it without adding a validator dependency here.

## Build and run the CLI example

The project builds on its own with Meson:

```sh
meson setup build
meson compile -C build
meson test -C build --print-errorlogs
./build/plainroot-state-cli
```

The test suite covers the C ABI, typed C++ API, update hooks, ordered
notifications, callback lifetime, queue limits, concurrent writers racing
from the same snapshot, and form draft/validation transitions.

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

## Headless form state

`plainroot/state/form.h` and `form.hpp` provide a thread-safe form controller
that can be used by CLI programs, graphical applications, and other consumers
without a UI or validator dependency. A form has a fixed set of named fields.
Each field tracks raw draft text, its accepted baseline text and typed value,
the current parsed value when valid, touched and dirty state, diagnostics, and
validation status. A field is dirty when its raw text differs from the
accepted baseline or a valid parsed value differs from its accepted typed
value. Accepted values use the same bool, signed/unsigned integer, finite
double, and UTF-8 text types as the state store.

The caller runs validation and parsing through `plainroot-validation` or its
own policy, then returns the result to the form controller. Each validation
attempt has a field-specific generation. A newer edit, validation request, or
reset makes earlier results stale; stale completions are ignored. Diagnostics
are copied as stable codes and caller-formatted messages, so the controller
does not localize or interpret validator output.
For asynchronous work, begin validation first, then use a snapshot only when
the field is still pending at the returned generation. The C++ wrapper provides
`FormValidationRequest` to capture that draft/token pair and reports `STALE` if
an edit races the capture.

`accept()` updates the baseline and accepted typed value only when every field
is valid. `reset()` restores the latest accepted values, clears touched state
and diagnostics, and invalidates pending results. Immutable form snapshots
carry a revision and remain readable after later updates. The controller does
not run callbacks or start threads; consumers decide which thread performs
validation and marshal completion to their UI or CLI event loop as needed.
`clear_validation(field)` removes that field's diagnostics and parsed value,
returns it to the unvalidated state, and invalidates pending validation while
preserving the draft, baseline, and touched state.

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

The standalone store, update hooks, bounded ordered notifications, owner-thread
dispatch, and headless form controller are in place. The separate
`plainroot-validation` library provides parsing and validation. `plainroot-toolkit`
adapts store notifications to its application loop, and Lua views can bind
selected values to an application-owned store or form controller. Lua views
create a local form controller by default; a host can supply a retained
app-owned controller when form drafts must outlive a view. See the
[state management roadmap](../plainroot-docs/plainroot-state-roadmap.md) for
the API decisions and delivery sequence.

## License

Copyright © 2026 Alexei Nasra. This project is licensed under the GNU Lesser
General Public License, version 3 or any later version. See [LICENSE](LICENSE)
and [COPYING](COPYING).
