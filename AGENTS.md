# Petit Orgue project workflow

The user has authorized automatic Git commits and pushes for Petit Orgue task changes after a successful build.

- Before starting any work, inspect the working tree and current branch, fetch the latest changes from GitHub, and integrate the current branch's upstream. Collaborators may have pushed changes since the last task. Preserve local edits and commits; never discard work to synchronize. If fetching or integration fails, resolve the issue before changing files, or explain the blocker to the user.
- After completing a task that produces a successful build, commit the relevant source, documentation, and project configuration changes with a descriptive message and push to the current branch's upstream. The default branch is `main` tracking `origin/main` at `https://github.com/perkelekbder/PetitOrgue.git`.
- Do not ask for commit or push confirmation again unless the user changes this preference or an action requires additional authorization. Do not push unfinished work or changes with unresolved build failures.
- Include only changes belonging to the requested task. Preserve unrelated user and collaborator edits.
- Use normal pushes. Do not force-push or rewrite published history. If a push is rejected, fetch and integrate the remote changes without discarding work, rebuild the integrated result, and push after it succeeds.
- Keep the repository limited to Audio Unit production sources, build files, project documentation, and required license notices. Do not add development reports, sample organs, test fixtures, internal utilities, logs, or generated build products. Respect `.gitignore`.
- Keep the development strategy in the surrounding local workspace only. Do not add it to this repository or release archives again.
- Report the build, commit, and push outcome at the end of the task. If publishing is blocked, preserve the work and explain what remains.
