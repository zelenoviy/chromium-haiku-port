# ADR-0013. FilePathWatcher on the Haiku node monitor

**Status:** Accepted, 2026-12-09

## Context
`base::FilePathWatcher` needs file change notifications. Haiku provides the node monitor
(`watch_node`, `_kern_start_watching`). libbe cannot be linked into Chromium code directly: RTTI does
not work across the boundary between Chromium's libc++ and libstdc++ used by libbe.

## Decision
Implement `base/files/file_path_watcher_haiku.{cc,h}` modelled on the inotify implementation: a reader
thread, a table of watched nodes, and the node monitor kernel calls declared locally, without libbe.
Directories are watched with `B_WATCH_DIRECTORY | B_WATCH_NAME | B_WATCH_CHILDREN | B_WATCH_STAT`,
files with `B_WATCH_NAME | B_WATCH_STAT`. Recursive watches walk the directory tree, as with inotify.
If the path does not exist, the nearest existing ancestor is watched.

## Alternatives
- Public `watch_node()` with a `BLooper` (libbe), or `BPrivate::BPathMonitor`: need libbe.
- Polling with `stat`: wastes CPU and misses quick changes.
