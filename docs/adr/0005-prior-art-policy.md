# ADR-0005. Policy for using existing ports

**Status:** Accepted, 2026-12-09

## Context
Several earlier ports of Chromium-based browsers to Haiku exist: R Chromium (rainygirl), rchromium-renku
(idumych), qtwebengine-haiku (Subtitld), HaikuPorts recipes and the FreeBSD and OpenBSD ports.
Some repositories do not state a license.

## Decision
- From sources without a license, take only ideas and lists of problem areas; write the code anew.
- Code from licensed sources may be reused with credit to its authors.
- Check every borrowed change: whether it is correct, whether it is a hack, and whether it fits `is_haiku`.
- Record every borrowing in [CREDITS.md](../CREDITS.md).

## Consequences
Slower than copying, but the code is understood and license-clean.
