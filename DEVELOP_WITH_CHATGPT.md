# Make your own CrowCNC with ChatGPT and Codex

You can use ChatGPT to plan and review a change, then use Codex in your local checkout to edit files and run tests. Start with a small change you can see without connecting a CNC. The worked example below changes the browser’s **Check file** label.

## 1. Give yourself a working copy

1. Sign in to GitHub. Open [CrowCNC](https://github.com/anienhuis/CrowCNC) and choose **Fork → Create fork** under your own account. A fork of this public project is public. Keep personal data out of it. For local-only work, clone the original repository and skip all push steps.
2. Install Git and 64-bit Python 3.11 as described in [Installation](INSTALL.md). Disconnect the display and CNC for development.
3. In PowerShell replace `YOUR-ACCOUNT` with your GitHub username. Use a new, short directory. Run each command separately and stop on errors.

```powershell
git clone https://github.com/YOUR-ACCOUNT/CrowCNC.git C:\CrowDev
Set-Location C:\CrowDev
git remote -v
git switch -c my/check-label
git status -sb
git log -1 --oneline
```

Confirm that `origin` points to **your fork**. Cloning the default branch gives you current documentation. To base a new branch on a particular release, use `git switch -c my/check-label v0.1.0-preview.1` in place of the switch above. The tagged checkout in the installation guide starts in detached HEAD mode, so create a branch before editing.

## 2. Give the assistant the right context

**Using ChatGPT for planning.** Create a [ChatGPT project](https://help.openai.com/en/articles/10169521-projects-in-chatgpt) dedicated to your fork. Add the project instructions below. If your account offers [GitHub access](https://help.openai.com/en/articles/11145903-connecting-github-to-chatgpt), connect only the repositories you intend to share. Otherwise attach the relevant source files, README, TESTING and your current diff after checking their contents. Include the branch and commit. A public URL by itself does not establish that the assistant has read your working copy.

**Using Codex for local edits.** Follow the [Codex quickstart](https://developers.openai.com/codex/quickstart), sign in yourself and open `C:\CrowDev` as the local project. You can also use the Codex extension in VS Code with that folder open. Start a local task. Ask it to run `git status -sb` and `git log -1 --oneline` and compare with your terminal. If it reports a different path or commit, resolve that before editing. A cloud checkout cannot automatically see uncommitted VM changes or your USB display.

Use this text as project instructions. For Codex, the repository includes [AGENTS.md](AGENTS.md), which you can tailor in your fork. [How Codex reads repository instructions](https://developers.openai.com/codex/guides/agents-md)

> I am developing my own fork of CrowCNC. Read README.md, TESTING.md and the relevant guide first. Identify the branch and current commit. Explain your proposed changes and safety impact. Keep changes small and preserve upstream credits. Work offline with mock inputs. Never contact the controller, access credentials, flash firmware, send G-code or move hardware. Ask before installing dependencies, committing or pushing. Report the files changed, commands run, actual results and untested behavior.

Never upload your entire working directory, build products, backup images, private network details, temporary setup password or customer jobs. Inspect screenshots and logs too. Use official sign-in windows for authentication. You never need to paste access tokens into chat.

## 3. Build a baseline before asking for a change

Run this from your fork. This compiles locally. Downloads require internet.

```powershell
Set-Location C:\CrowDev
py -3.11 -m venv .pio\fluidtouch-core\penv
$py = '.\.pio\fluidtouch-core\penv\Scripts\python.exe'
& $py -m pip install pioarduino==6.2.0 wheel uv esptool==5.1.0
& $py tools\build_fluidtouch.py
```

Wait for **SUCCESS**. If using a new terminal later, set the working directory and `$py` again. The separate [host tests](TESTING.md) require g++ or Zig. Choose the command matching the compiler you have installed.

```powershell
py -3.11 tools\test_host.py
```

With Zig use `py -3.11 tools\test_host.py zig c++` instead. Expect nine passing C++ suites. Run the browser checks in [Testing](TESTING.md) with Node.js as well. If you have no compiler, ask for setup help and label host tests as unrun until completed.

## 4. Try a low-risk first change

Paste this into a local Codex task, or ask ChatGPT for a patch and apply it in your editor.

> In the Files tab of the web dashboard, change the visible English button label “Check file” to “Check G-code”. First locate the button and show me where its click handler is attached. Keep the element ID, endpoints, preflight behavior, firmware safety checks and touchscreen unchanged. Update the matching guide wording. Show a local browser preview using synthetic files with every request intercepted. Do not access the panel. Run the host tests and local firmware build if the tools are already installed. Show the diff and stop before committing.

The dashboard HTML lives in `ports/fluidtouch/src/network/lan_jobs.cpp`. The server inserts the file rows between HTML fragments. For a local preview, use dummy rows and mock the JSON responses. Check the button text, layout and handler yourself. The host suites do not test browser rendering.

| Area to change | Starting point under `ports/fluidtouch/` |
|---|---|
| First-boot setup | `src/network/community_wifi.cpp` |
| Dashboard and file operations | `src/network/lan_jobs.cpp` |
| Touchscreen | `src/ui/tabs/` |
| Preview and frame bounds | `src/network/gcode_bounds.cpp` and `include/network/gcode_preview.h` |
| Sender and controller link | `include/network/grbl_job.h` and `src/network/fluidnc_client.cpp` |
| Offline checks | `sim/test/` and the root `tools/test_host.py` |

Treat changes to motion, limits, probing, reconnects and queued commands as a separate safety review. Require isolated simulator tests for failure paths. A successful build cannot prove safe machine behavior.

## 5. Review, save and continue later

```powershell
git status --short
git diff --stat
git diff
git diff --check
```

If only the intended text changed, stage the specific files and review the exact content again.

```powershell
git add -- ports/fluidtouch/src/network/lan_jobs.cpp USE.md
git diff --cached
git commit -m "Clarify the browser preflight button"
```

For a public fork, check `git remote -v` again before optionally running `git push -u origin my/check-label`. You can merge that branch into your own fork. There is no need to submit changes upstream. To undo a committed change on a clean branch, review the commit first and use `git revert COMMIT_ID` with its actual ID. Firmware already on a display requires separate recovery.

Before switching chats, ask for a short `HANDOFF.md` in your fork with the goal, branch, last tested revision, commands, test results, unresolved issues and next step. Leave out credentials and machine addresses. In the next session ask the assistant to compare that handoff with Git before editing. A new chat may have none of the earlier conversation.

Keep deployment separate. Review [the backup and installation steps](INSTALL.md) and [bench checklist](TESTING.md) before deciding whether to install anything.
