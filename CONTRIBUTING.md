# Contributing to CrowCNC

Start from current main. External contributors should fork the repository and push to their fork. Maintainers can push a branch directly to CrowCNC.

```sh
git fetch origin
git switch -c fix/short-description origin/main
python tools/test_host.py
```

Use a fresh branch for each change. Add focused tests where behavior changes. Follow [Testing](TESTING.md) for offline checks and [Installation](INSTALL.md) for a separate firmware build when relevant. Document what remains untested. Never include device settings, private logs, credentials, local paths, compiled firmware or real job files.

Review the diff, stage only intended files and commit. Then push the branch.

```sh
git diff --cached --check
git push -u origin HEAD
```

Open a pull request targeting `anienhuis/CrowCNC:main`. Explain why the change is needed and how you verified it. GitHub runs the eight offline C++ suites on a hosted runner. These checks do not build device firmware or exercise hardware. For mechanical changes, check the CAD and print exports separately.

Resolve review conversations and check the final diff and test results before merging. Maintainers can squash and merge their own pull requests. Independent approval is optional. Merging does not authorize deployment or machine operation.

This is a self-service project. There is no guaranteed review or support schedule.
