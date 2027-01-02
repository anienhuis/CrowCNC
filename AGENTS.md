# Working on a CrowCNC fork

- Read README.md, TESTING.md and the relevant guide before editing. Check the current branch, commit, local changes and intended fork. Preserve unrelated work and the notices in CREDITS.md.
- The firmware target is `crowpanel-grbl-bench` under `ports/fluidtouch`. It drives real J11 hardware. See INSTALL.md for the isolated Windows build. Building is separate from installing.
- Default to offline tests and synthetic data. Do not contact a controller, flash, change device settings, run a job, home, jog, probe or frame as part of a development task. Require a separate, explicit request for any hardware operation.
- Do not read or publish secrets, device backups, firmware binaries, personal job files or network settings. Use placeholders. Check staged content before sharing.
- Run the applicable checks in TESTING.md. For changes affecting motion, add isolated regression cases for invalid inputs, stale reports and failure recovery. Report what passed, what failed and what still needs physical verification.
- Update the relevant guide when behavior changes. Ask before committing or pushing unless already requested. Keep a concise, sanitized handoff for the next session when requested.

- For upstream CrowCNC changes, follow [CONTRIBUTING.md](CONTRIBUTING.md). Use a topic branch and pull request for main. Treat permission to open a PR separately from permission to merge it.
