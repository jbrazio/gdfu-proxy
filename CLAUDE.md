# CLAUDE.md

## Changelog

Always update `CHANGELOG.md` with the latest changes **before every commit** (including amends). Add them under `## [Unreleased]` in the matching `### Added` / `### Changed` / `### Fixed` / `### Removed` section. The release workflow publishes the changelog section as the GitHub release body, so an empty entry fails the build (`scripts/release-notes.py`). Keep entries short and user-facing.

The changelog is for people flashing and running the proxy, not a git log: only record changes a user would notice (boards, BLE/radio behaviour, OLED, release downloads, fixes). Never add KTLO or CI entries (pipelines, build/release scripts, tooling, refactors, dependency bumps, repo housekeeping). Merge related changes into one entry rather than listing each tweak. If a commit has no user-facing change, don't add an entry.

## Test vectors

`tests/test-vectors.json` and `tests/vectors.py` are copies from gdfu-bootloader, which owns the canonical vectors ([vector rules](https://github.com/jbrazio/gdfu-bootloader/blob/dev/docs/PROTOCOL_DFU_GFSK.md#test-vectors)). gdfu mirrors the same frames in `lib/codec.test.ts`. Tests read wire bytes from this file; do not hard-code frames in tests.

- Keep both files byte-identical to the gdfu-bootloader copies. Make vector changes in gdfu-bootloader first.
- If you change `tests/test-vectors.json` here, open an issue in `jbrazio/gdfu-bootloader` and in `jbrazio/gdfu` that links the PR and asks for the copy to be updated. Do this in the same session as the PR.

## Git

- Treat `master` as protected: never commit, push or merge to it directly.
- Start all new work in a git worktree branched from `dev`.
- Land every commit on `dev` through a PR; never commit directly to `dev`.
- Workflow: worktree branch from `dev` → PR → `dev` → PR → `master`.
- Open a PR to `master` only when the user asks for one.

## graphify

This project has a knowledge graph at graphify-out/ with god nodes, community structure, and cross-file relationships.

Rules:
- When graphify-out/graph.json exists, use the graph before your first grep, search or source-file read for a codebase question, and put this rule in every subagent prompt that explores code. For a precise structural lookup, run a terse `file:line` command — `graphify def NAME`, `graphify callers NAME` / `graphify callees NAME` (add `--depth 3` for callers of callers), `graphify chain FROM TO`, `graphify importers FILE`, `graphify tests NAME`, or `graphify outline FILE`; `callers` already cross-checks with rg, so do not grep again to confirm. Use `graphify query "<question>"` for a broad question about how a feature spans files. Read raw files only for the lines these commands point to. Use `graphify path "<A>" "<B>"` for relationships and `graphify explain "<concept>"` for focused concepts. When the answer is under a Markdown heading, `graphify section "<heading>"` prints that section's text, so the .md need not be opened. These return a scoped subgraph, usually much smaller than GRAPH_REPORT.md or raw grep output.
- If graphify-out/wiki/index.md exists, use it for broad navigation instead of raw source browsing.
- Read graphify-out/GRAPH_REPORT.md only for broad architecture review or when query/path/explain do not surface enough context.
- After modifying code, run `graphify update .` to keep the graph current (AST-only, no API cost).
