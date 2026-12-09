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
