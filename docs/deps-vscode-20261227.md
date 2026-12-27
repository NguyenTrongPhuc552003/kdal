# The VS Code extension's npm tools updated (2026-12-27)

**[F]** observed, **[I]** inference.

**Why [F].** With Dependabot alerts turned on (owner, 2026-12-27, A4-X2),
KDAL had 62 open alerts, all in `editor/vscode/kdal-lang/package-lock.json`,
all of scope "development" and all transitive: they come from the tools that
compile and package the extension (`@vscode/vsce` and what it pulls in:
`undici`, `fast-uri`, `markdown-it`, `cross-spawn`, `domutils`, `minimatch`,
...). The extension has no runtime dependency and is packaged with
`vsce package --no-dependencies`, so none of them is in the `.vsix` [F]. They
run on the release runner, in the job that holds `contents: write` [I: the
exposure, not an exploit].

**Change.**

- `npm update` within the ranges, then `@vscode/vsce` `^3.0.0` to `^4.1.1`
  (3.x pins a `cheerio` with vulnerable `domutils` and `css-what`), and an
  `overrides` entry `minimatch: ^11.0.8` (vsce 4.1.1 asks for `^10.2.6`, inside
  the affected range).
- vsce 4 needs Node 22 or later: the release job's Node goes from 20 (ended
  April 2026) to 24.
- `ci.yml` gains a read-only job that packages the extension as the release
  does, so a lockfile change is built on the pull request; `ci ok` needs it.

| Row | Check | Result |
|---|---|---|
| D1 | `npm audit` after the change | **0 vulnerabilities** (before: 62 alerts on GitHub; `npm audit` after `npm update` alone: 12) [F, local] |
| D2 | `npm run compile`, `vsce package --no-dependencies` with Node 22 | **holds**: 19 files, 44.9 KB, the same file list as before [F, local] |
| D3 | the new CI job with Node 24 on this pull request | **holds**: ci run 52115613892, the extension packaged [F] |
| D4 | GitHub's alert count after the merge | **0 open** (from 62) [F] |
