# Repository Guidelines for AI Coding Agents

These notes apply to all AI coding assistants (Copilot, Claude Code, etc.) working in this repository.

## Changelog fragments

A changelog fragment records a change that users need to know about. These criteria apply to every PR, whoever writes
it; `changelog.d/README.md` describes the fragment format. A PR adds a fragment only for these kinds of change:

- A new feature or API, a breaking change, or a deprecation.
- A change users must act on when they upgrade, such as a changed default.
- A fix for a bug that users of a valid program with a valid configuration could hit during normal operations, and
  may have had to work around.
- A security fix.
- A performance improvement users would notice.

Any other change gets no fragment, and when in doubt, a PR adds none. Changes that get no fragment include:

- Cosmetic fixes, such as a wrong label, title, or menu item.
- App metadata fixes, such as a macOS bundle identifier.
- Fixes that only change how invalid input is handled — invalid configuration or property values, malformed or
  crafted wire input, invalid API arguments — even when the previous behavior was a crash. Programs are not
  supposed to provide invalid input, and how it fails is not behavior anyone may rely on.
- Hardening and defensive fixes whose trigger cannot occur during normal operations.
- Comment and whitespace changes, internal refactoring with no behavior change, and internal documentation.
- Test, CI, and build system changes.

## Dismissed audit patterns

This section captures the reasoning behind `ai-audit` findings that have been closed as "not planned". Before opening a
new audit finding (or reporting an existing concern), check whether it falls under one of these patterns — the
rationale has already been considered and rejected. Cite the canonical issue when relevant.

For dismissals newer than this section, also consult:
`gh issue list --repo zeroc-ice/ice --label ai-audit --state closed --search "reason:not-planned"`.

### 1. Slice loader cache pins generated-code assemblies (C#)

`AssemblySliceLoaderFactory` (csharp/src/Ice/Internal/AssemblySliceLoader.cs) caches the Slice loader it builds for
each assembly marked with `SliceAttribute` — and, through its recursive merge, for every marked assembly it
references — in a process-wide cache holding strong references. Unloading such assemblies (e.g. with a collectible
`AssemblyLoadContext`) is unsupported: the cache pins them for the lifetime of the process. Assemblies without the
attribute are never cached. Don't file findings proposing weak-key caching or unload-safety for this cache. Same
disposition as icerpc/icerpc-csharp#4827. (#6658.)
