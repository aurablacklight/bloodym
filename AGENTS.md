# Bloodym Repo Guidelines

## Issue-First Workflow (Required for `main`)
- Every bug fix or feature change targeting `main` MUST have a GitHub issue filed in `aurablacklight/bloodym` first so merges to `main` preserve why each change was made.
- Reference the issue in the PR body with a closing keyword (for example `Closes #123` or `Fixes #123`) or link it in the PR sidebar.
- The `issue-link` check on `pull_request` is required by the `Protect main` ruleset alongside `quality` and `windows`.

## Code & Quality Constraints
- Keep `packages/` and C/ObjC sources strictly comment-free (`scripts/no_comments.py`).
- Keep every touched function within cyclomatic complexity <= 6, length <= 40 lines, and nesting depth <= 3 (`scripts/complexity.py`).
- Never log cookies, `SAPISID`, `Authorization` headers, or stream query tokens to `bloodym.log` or error messages.
- Verify changes with `blood check`, `blood lint`, unit tests, and on Windows `scripts/build-windows.ps1` plus silent `--replay fixtures` and `--shot out/shots`.
