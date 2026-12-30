# Sean-dock upstream updates

This repository keeps the customized desktop source in `main` and each official
release source in an `upstream/source-X.Y.Z` branch. The current base is the
official Lume 1.2.0 release source. The app still checks the upstream update
server, but its update button does not run the upstream installer over the
customized program.

When a newer upstream release appears:

1. Commit local edits on `main`.
2. Run `python Update-SeanDock.py` from this folder. If GitHub needs the local
   proxy on this computer, add `--proxy http://127.0.0.1:7897`. The script downloads the
   official release source ZIP, imports it to a new upstream branch, and merges
   that branch into a separate integration worktree.
3. If Git reports conflicts, resolve them in the printed worktree. Review
   behavior changes in Dock, launchpad, notifications, wallpapers, gestures,
   and the native settings pages. Commit the resolution there.
4. Run the printed `Build-SeanDock.ps1` command in that worktree. It builds and
   stages a new runtime. Run the relevant tests and test the staged app before
   installing or moving `main` to the integration branch.
5. Build the installer with `Build-SeanDock.ps1 -Installer -Version X.Y.Z` and
   install the reviewed custom build. Update the desktop shortcut and startup
   entry to the installed build.
   On this computer, `Build-SeanDock.ps1 -Install -Version X.Y.Z` builds, installs,
   and restarts the existing Sean-demo directory in one command.
6. After the installed build passes local checks, publish the installer with
   `python Publish-SeanDock.py --version X.Y.Z`. For a later correction to the
   same upstream version, add `--revision 2` (and increase it for each release).

If the automatic release lookup cannot find a source asset, download the
official source ZIP and run:

```
python Update-SeanDock.py --source-zip PATH --version X.Y.Z
```

The script leaves the installed program alone. It stops on merge conflicts so
that source changes can be checked before a new custom build is installed.
Keep the upstream copyright notices and AGPL-3.0 license in distributed builds.
