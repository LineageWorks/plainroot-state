# plainroot-state

`plainroot-state` is a standalone, in-process library for typed application
state. Applications own their stores and choose their scope; a store can be
shared across an application or kept local to one subsystem. The library is
also intended for command-line programs that do not initialize a UI or event
loop.

The initial design uses immutable, revisioned snapshots and atomic
multi-value updates. Callers can supply update transforms, normalization and
check functions, plus observer selectors and filters. Notifications are
delivered through an explicit dispatcher so applications choose where change
reactions run.

The library owns transient process state. Persistent desktop preferences stay
in `plainroot-settingsd`; configuration loading remains in `plainroot-config`.
Validation rules will live in a separate library and can later be called as
pre-commit checks. State itself has no UI, toolkit, Lua, settings-service, or
validation dependency.

## Status

This is the initial project scaffold. The architecture and delivery stages are
recorded in the
[state management roadmap](../plainroot-docs/plainroot-state-roadmap.md). The
public ABI and build targets will be added in the first implementation
milestone.

## License

Copyright © 2026 Alexei Nasra. This project is licensed under the GNU Lesser
General Public License, version 3 or any later version. See [LICENSE](LICENSE)
and [COPYING](COPYING).
