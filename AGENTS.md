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
   Run the relevant tests/checks extensively before handing over. State plainly what was
   tested and what could not be tested.
5. **No releases, OTA updates, or firmware signing without explicit owner approval.**
   Do not trigger release/qualification workflows, publish tags or releases, roll out OTA
   updates, or sign firmware unless the owner has explicitly approved that specific action.
6. **No destructive Git commands without checking back.**
   Do not run `reset --hard`, `clean -fd`, force-pushes, branch/tag deletion, history rewrites,
   or similar destructive commands without explicit approval.
7. **Do not overwrite existing project rules.**
   `agents/AGENTS.md`, `CONTRIBUTING.md`, `RECOVERY.txt` and the docs stay authoritative;
   extend them carefully instead of replacing or weakening them.
