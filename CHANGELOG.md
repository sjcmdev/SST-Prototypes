# Changelog

## Unreleased - ScapsLab professional runtime

- Shared session/run logs, private Windows crash dumps, reviewed diagnostics export and typed terminal errors.
- Strict headless CLI validation; ScapsLab tutorial verification/report flags and positional project paths remain available.
- Generated BuildInfo/About, Windows VERSIONINFO and exact EXE/private-PDB manifests include the actual scaps_core source and CMake recipe.
- Validated user settings, section reset/Undo and dirty-project recovery copies reuse Core Command/Job/file services.
- scaps_batch writes completed and failed member rows before returning exit contract v1: 0 complete; 2 input/schema; 3 numerical/partial; 4 IO; 5 internal; 124 timeout; 130 cancellation.

Migration: remove unsupported CLI arguments. Preferences move to LOCALAPPDATA/SemiconductorStudio/<app>/config (or SST_PORTABLE_ROOT/<app>/config); existing files are copied only when missing. Review a recovered copy and use Save As. Keep the matching EXE, private PDB and build manifest together. The owner must supply SST_SOURCE_REVISION for a release; absent revisions remain explicitly unknown.

Project schemas, scientific defaults and numerical tolerances are unchanged. This development port does not certify a release.
