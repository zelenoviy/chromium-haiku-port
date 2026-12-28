# ADR-0014. Skia font manager: system fontconfig and the Linux font path

**Status:** Accepted, 2026-12-09

## Context
Haiku ships fontconfig (HaikuPorts package `fontconfig`) with a complete configuration for Haiku font
directories, generic family aliases and hinting settings.

## Decision
Use the system fontconfig from the sysroot (`fontconfig_devel`) and enable Chromium's Linux font code
for `is_haiku`: `SkFontMgr_New_FCI`, font fallback and `FontRenderParams` from fontconfig. Use the
bundled FreeType, as the BSD ports do, and the bundled HarfBuzz unless the system version fits.
If the system fontconfig version does not fit Chromium, fall back to the bundled
`//third_party/fontconfig`.

## Consequences
- Font matching, fallback and rendering settings follow the system configuration.
- Stock Haiku lacks some CJK regional variants, Arabic/Hebrew fonts and colour emoji; the package
  should depend on or recommend the corresponding Noto packages.

## Alternatives
- A custom font manager scanning font directories: repeats what fontconfig already does and ignores
  system settings.
