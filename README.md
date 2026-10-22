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

The test suite covers the C ABI, typed C++ API and transaction semantics, and
concurrent writers racing from the same snapshot.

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

## Snapshot and transaction behavior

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
- Store and snapshot reads, store closure, and commits are synchronized.
  A transaction is single-owner and must not be used concurrently. The
  library starts no worker threads and invokes no callbacks in this stage.

## Resource limits

The default maximums are 4,096 keys, 1 MiB per text value, and 16 MiB for one
snapshot's accounted value payload. Callers can override these limits through
store options; zero selects the default. Snapshot accounting includes the
value slots and UTF-8 payload bytes, but excludes allocator bookkeeping. The
limits bound each transaction draft and published snapshot, not the total
memory held by snapshots that callers retain.

## Status

The initial C ABI, thin C++ wrapper, scalar store/snapshot/transaction layer,
and CLI example are in place. Ordered notifications, callbacks, update hooks,
toolkit integration, and form state remain later roadmap stages. See the
[state management roadmap](../plainroot-docs/plainroot-state-roadmap.md) for
the API decisions and delivery sequence.

## License

Copyright © 2026 Alexei Nasra. This project is licensed under the GNU Lesser
General Public License, version 3 or any later version. See [LICENSE](LICENSE)
and [COPYING](COPYING).
