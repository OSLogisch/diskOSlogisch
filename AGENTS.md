# AGENTS.md - diskOSlogisch working rules

Permanent rules for every agent/contributor working in this repository. They apply to all
sessions and supplement the existing project rules; they do not replace them.

**Read [agents/AGENTS.md](agents/AGENTS.md) first** - it is the authoritative project brief
(hardware facts, repo layout, device-safety rules, "verify, do not guess").
[CONTRIBUTING.md](CONTRIBUTING.md) and [RECOVERY.txt](RECOVERY.txt) remain authoritative too.

## Permanent rules (owner directives)

1. **Push only to `origin`, never to `upstream`.**
   `origin` is the fork `OSLogisch/diskOSlogisch`. `upstream` (`b0hemia/diskOS`) is for reading
   reference only and must never receive pushes (`git config remote.pushDefault origin`).
2. **Check the current state before starting work.**
   Before any change, inspect the current branch, working tree, and development state
   (e.g. `git status`, `git branch -vv`, recent `git log`), and align with the actual task.
3. **Preserve existing functionality and hardware compatibility.**
   Do not break working features or supported devices/firmware; keep the fail-closed contracts
   and documented hardware constraints intact.
4. **Test changes thoroughly and avoid regressions.**
   Use the appropriate existing CI and targeted checks as described below. State plainly
   what passed, what is pending and what could not be tested. Required release gates remain mandatory.
5. **No releases, OTA updates, or firmware signing without explicit owner approval.**
   Do not trigger release/qualification workflows, publish tags or releases, roll out OTA
   updates, or sign firmware unless the owner has explicitly approved that specific action.
6. **No destructive Git commands without checking back.**
   Do not run `reset --hard`, `clean -fd`, force-pushes, branch/tag deletion, history rewrites,
   or similar destructive commands without explicit approval.
7. **Do not overwrite existing project rules.**
   `agents/AGENTS.md`, `CONTRIBUTING.md`, `RECOVERY.txt` and the docs stay authoritative;
   extend them carefully instead of replacing or weakening them.

## Efficient development: GitHub first

- **Automate before doing the work yourself.** Prefer existing GitHub tools (connector/API,
  `gh`, GitHub Actions, scripts and reusable workflows) whenever they perform the task
  reliably and efficiently. Reuse existing automation rather than reimplementing it.
- **Spend AI context on engineering.** Implement complete, coherent changes in large
  useful steps. Make routine technical decisions independently, fix related problems,
  and ask only when necessary (including the owner approval and conflict rules above).
  Avoid repetitive planning, rereading unchanged files and dumping entire CI logs.
- **Use CI for routine verification.** Delegate regression suites, cross-compilation,
  builds, static checks, packaging and other automated validation to existing workflows.
  Prefer targeted local checks only when they give faster actionable feedback, cover a
  gap in CI, or are needed to prevent a known regression. Add missing regression tests
  to the existing suite when useful; do not duplicate equivalent checks.
- **Finish development without waiting unnecessarily.** Once the implementation is
  complete and the necessary targeted checks are done, commit and push in accordance
  with the Git rules. Let normal CI run; if needed, start the appropriate existing
  workflow once. Do not poll, watch or repeatedly query CI merely to wait for results.
  Unless the owner explicitly requests completed verification or a release, conclude
  the task without waiting for CI, or continue other requested productive work.
- **Report accurately and briefly.** State what changed, the commit, what was actually
  checked and any pending CI or hardware validation. Never claim that pending tests
  passed. Investigate failed CI when the outcome is needed for the current task or
  requested in a subsequent task; retrieve relevant failed-job output rather than
  rerunning or reading everything by default.
- **Efficiency does not override safety.** Preserve all existing release, signing,
  hardware, regression and owner approval requirements. Ordinary development may
  finish with CI pending; a release may not publish until its required gates pass.
  Do not launch release or signing workflows without explicit authorization.

## Parallel development with Codex and OpenCode

Permanent rules for every session in which Codex, OpenCode, or another coding assistant works
in this repository. The rules above remain in force unchanged - in particular push only to
`origin` (never `upstream`) and no destructive Git commands without explicit approval.

- **Fetch before every new work order.** At the start of each new task, run `git fetch origin`
  automatically before inspecting or changing anything.
- **Check branch, local changes, and remote state.** After fetching, inspect the current branch,
  the working tree (including untracked files), and the relation to the remote branch
  (e.g. `git status`, `git branch -vv`, `git log --oneline HEAD..origin/main`).
- **Fast-forward automatically when safe.** If the working tree is clean and the local branch is
  only behind its remote (no divergence, no conflicts), sync automatically with a fast-forward
  only (`git merge --ff-only origin/<branch>` or `git pull --ff-only`).
- **Never overwrite or delete other assistants' work.** Changes from Codex, OpenCode, or other
  contributors must be preserved; inspect existing changes and build on them instead of
  reverting, discarding, or replacing them.
- **Stop and ask on conflicts or divergence.** If there are conflicts, uncommitted changes that
  block a fast-forward, or local and remote branches have diverged, do not merge, rebase, reset,
  or force anything - check back with the owner first.
- **Re-check the remote immediately before every push.** Run `git fetch origin` again, confirm
  the push will be a fast-forward, and only then push to `origin` (per rule 1).

## Owner authorization for WLAN test updates

An explicit owner request to make a finished WLAN update authorizes a
software-qualified, clearly labelled WLAN test release even when physical
Disc acceptance remains outstanding. This is not permission for unattended
releases without an owner request. Use version-specific, exact-source release
orchestration, keep every automated qualification, compatibility, key,
signature, artifact and publication check, and retain the protected signing
environment and any required owner review. Never record physical acceptance
that has not actually occurred. Ordinary production releases retain their
physical qualification policy. Report missing hardware validation clearly.
