# inbox/ — status from branch sessions

Each branch session (one in its own worktree) writes its status here, in `<branch-name>.md`. It does not edit
`summary.md`, `tasks.md` or `milestones.md`, because those copies would sit on the branch while the trunk went
stale, which is what happened from 11-16 to 12-08 ([[REPORT_project_status_and_workflow_20261208.md]] P1). One
file per branch, so merges never conflict.

A file holds a few lines:
- **State:** what is true now, with each number's basis (design, grid, clock, build; measured or estimated).
- **Next:** the next action.
- **Waiting on Mark:** decisions only he can make.
- **Card queue:** card runs needed, each with its exact command and xclbin path (the card is booked by Mark).
- **Evidence:** the report link.

The host session (the one that starts and merges the others) folds the file into `tasks.md`, `summary.md` and
`milestones.md` when it merges the branch, and at least weekly, then deletes the file. Meow.

## Card Window and Card Queue (official terms, 2026-12-09)
- **Card Queue** — every card job waiting to run: the union of the **Card queue** sections in this folder's
  files plus the Card queue line in `tasks.md`. Each job names its exact command, xclbin path and design.
  Any verb works on it: sessions *fill* the Card Queue as they find card work, and we *drain* it in a Card Window.
- **Card Window** — a block of time Mark has booked on `ssh vck`. Only Mark opens one; no session runs on the
  card outside it.
- **Draining the Card Queue** in a Card Window: run the ready jobs, the cheapest and most informative first. Skip
  any job whose build is not done, and don't start a new job once the window has closed. Then, for each job,
  write its result (with xclbin, design and command) or why it was skipped into the file it came from, and commit.
  Card commands may need Mark's approval in the session that runs them: approval is per session, and one session
  cannot approve for another. Meow.
