# Copilot PR Review Instructions

## Binary Compatibility Check

**When reviewing PRs, check if changes break public API binary compatibility.**

Binary compatibility includes changes such as:

- Removing or renaming public classes, methods, or functions
- Changing method signatures (parameters, return types)
- Changing class hierarchy or virtual table layout
- Removing or reordering data members of public types
- Changing enum values or constants

### Rules by branch:

- **`main` branch**: Breaking binary compatibility is **allowed**.
- **Release branches** (e.g., `3.7`, `3.8`): Breaking binary compatibility is **not allowed**.

### Template if binary compatibility is broken on a release branch:

```
This PR targets a release branch and includes changes that break public API binary compatibility.
Binary compatibility must be preserved on release branches.

Breaking change(s):
- [Description of the breaking change]
```

## Changelog Validation

**When reviewing PRs, check whether a change that needs a changelog fragment has one under `changelog.d/`.**

Changelog entries are added as fragment files (`changelog.d/<section>/<id>.md`), not by editing `CHANGELOG.md`.
See `changelog.d/README.md` for the convention.

The "Changelog fragments" section of `AGENTS.md` lists the changes that need a fragment. Request a fragment only for
those; when in doubt, do not request one.

### Template if missing:

```
This PR has [description], but doesn't add a changelog fragment under changelog.d/.
Please add one describing this change (see changelog.d/README.md).

Generated suggestion:
- [Generated description based on the changes made]
```
