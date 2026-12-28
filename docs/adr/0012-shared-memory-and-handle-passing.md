# ADR-0012. Shared memory and handle passing on Haiku

**Status:** Accepted, 2026-12-09

## Context
Mojo passes shared memory regions and file descriptors between processes.
Haiku has no `memfd_create`. `shm_open` objects live in `/var/shared_memory`, a ramfs mounted by
default. The POSIX shared memory path of Chromium (`mkstemp` + `unlink`, plus a read-only descriptor)
works on Haiku. Haiku passes at most **32 file descriptors** in one `SCM_RIGHTS` message (Linux: 253).
Cloneable areas (`B_CLONEABLE_AREA`) can be cloned by any team that knows the area id.

## Decision
- Keep the POSIX shared memory implementation; create the files in `/var/shared_memory` (ramfs).
  If that directory is missing or not writable, fall back to `/tmp` and log it.
- Set `kMaxSendmsgHandles = 32` on Haiku; Mojo splits larger messages itself.
- Do not use areas for shared memory, because cloneable areas are not protected from other teams.

## Consequences
- Between `mkstemp` and `unlink` the file name is visible, so another process of the same user could
  open it in that window, as on Linux without memfd.
- Without a sandbox, a renderer can open files by path anyway; the model stays "the browser creates
  the region, the renderer receives a descriptor".
