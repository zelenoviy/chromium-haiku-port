# ADR-0010. I/O message pump: `MessagePumpEpoll` on top of `poll()`

**Status:** Accepted, 2026-12-09

## Decision
- Enable `use_epoll` for `is_haiku`; `MessagePumpForIO` is `MessagePumpEpoll`.
- `base/message_loop/epoll_types_haiku.h` provides `epoll_event`, the `EPOLL*` flags and an
  `epoll_ctl()` that does nothing. The pump keeps its own vector of pollfd entries.
- No epoll instance is created; waiting always uses `poll()`.
- Wake-ups use a non-blocking pipe (`pipe2(O_NONBLOCK|O_CLOEXEC)`) instead of eventfd.

## Consequences
- Small diff and shared code with Linux.
- `poll()` is O(n) in the number of file descriptors, which is acceptable for a browser on Haiku.

## Alternatives
- A new `MessagePumpPoll` from scratch: about 1000 lines without benefit.
- Haiku kqueue: incomplete on Haiku, and Chromium has no generic kqueue pump.
