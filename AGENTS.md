# Working on this repository

Instructions for any agent working in this repository. They describe how work
is expected to flow from a GitHub issue to a merged pull request. Keep this
file current when the workflow changes.

## From issue to pull request

1. Read the issue and all of its comments before writing code. Restate the
   scope in the plan: what changes, what deliberately does not, and which
   rulebook articles (if any) are involved.
2. Create one branch per issue, named `issue-<number>-<short-slug>`, for
   example `issue-22-auto-scoring`. Use a git worktree when working on more
   than one issue at a time.
3. Prefer the smallest change that satisfies the issue. When the rulebook is
   silent on a behaviour, follow the existing pattern: a switchable
   configuration flag, off by default, documented as a project decision.
4. Extend or add tests that verify the new behaviour, and keep existing tests
   passing. A fix without a test that fails without it is not done.

## Verification before every push

Run all of these from the repository root and fix failures before pushing:

```
pio test -e native -d software/firmware          # native core tests
python3 software/tools/logcheck.py --selftest    # trace conformance harness
npm test                                         # Playwright browser tests
pio run -e esp32dev -d software/firmware         # firmware builds
pio run -e waveshare_s3_hub75 -d software/firmware
```

Additional rules:

- When `software/firmware/src/core/**`, `src/browser/**`, or
  `software/web/demo/**` change, rebuild the WASM demo with
  `sh software/tools/build_wasm.sh` (Emscripten required) and sync the Pages
  copy with `sh software/tools/sync_pages.sh` so `docs/` never goes stale.
- Browser tests need Playwright chromium: `npx playwright install chromium`
  after a fresh `npm install`.
- Read the test summary before trusting it: the suites cover different files
  (`timer`, `demo`, `bench`), so "N passed" only counts what ran. Confirm the
  suites touching your change actually ran, and that no stale server from an
  earlier session was reused (Playwright reuses one on port 4173 when not on
  CI; kill it or run `npx playwright test --no-web-server` style checks
  against a fresh server).
- Flashing to real hardware stays with the user. Validate everything else
  through the native tests, the browser demo, and trace captures.

## Trace and observability

- Serial trace output is the evidence trail for field behaviour. When a new
  behaviour needs to be validated from a capture (signals, timing, counting),
  make the trace verbose enough rather than testing around it. Keep additions
  to existing record kinds additive; see `docs/trace-format.md`.
- New sound or signal behaviour must stay verifiable by `logcheck.py`. Check
  `software/tools/logcheck.py` expectations before changing trace contents.

## Commits and pull requests

- Commit messages: subject says what changed, body says why. When the work
  addresses an issue, include the GitHub link keyword and number in the body
  (`Fixes #22`) and repeat it in the pull request body. See
  `.cursor/skills/github-issues/SKILL.md`.
- Never include references to automated tools, assistants, or model providers
  in any committed content, commit message, or pull request text. See
  `.cursor/rules/project-hygiene.mdc`.
- Pull request body: summary of the change, design decisions and why,
  verification evidence (which suites ran and their pass counts), the
  `Fixes #N` line, and any follow-up work that is deliberately left out.
- If pull request creation is not available to the agent (missing
  authentication), push the branch anyway, give the user the compare URL in
  the form `https://github.com/runesoeknudsen/ArcheryShotClock/compare/main...<branch>?expand=1`,
  and say plainly that the pull request itself still needs to be opened. Never
  claim a pull request exists when it does not.

## Project map

- `software/firmware/src/core/` — rulebook logic, testable natively, no
  Arduino dependencies.
- `software/firmware/src/` — device-facing layers (display, sound output,
  web UI, HAL).
- `software/web/` — the director page and the WASM browser demo.
- `software/tests/browser/` — Playwright tests.
- `docs/` — synced copy of the demo plus rulebook mapping, timing programs,
  trace format, and the development plan.
- `.cursor/` — editor rules and skills; keep them consistent with this file.
