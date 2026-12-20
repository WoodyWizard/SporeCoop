---
id: BUG-1935
title: Co-op chief size bonuses remain in solo saves and shared Tribe worlds
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-19
source: Solo reload of a multiplayer save after the guest scale mismatch in tribe_epic (BUG-0067)
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 79d26310
tests: tribe_chief_save, tribe_editor_world
switch: tribe.chief_save
signature:
docs:
related: BUG-0067, BUG-0081, BUG-1933
---

## Report
The two marked chiefs retain the 30 percent co-op size bonus after a player saves a session, returns to the galaxy menu and reloads alone. A shared save can also put the bonus onto a member who is never picked as a chief in the guest's game.

## Root cause
The game writes the current spatial size. Leaving the session restores sizes in memory but cannot change a file written earlier. The galaxy menu writes another save, which hid the issue when the session was ended before entering the menu.

## Fix
Use the original tracked base size during serialization. Restore the pre-save appearance only for a still-tracked citizen of the same type and serial. Forget any temporary entries on teardown. The regression compares the actual loaded spatial sizes against the known co-op multipliers. It does not sample a new random desired size for ordinary adults.

## Verification
- FAIL in out/lab/20261219-131501. Entering the menu while still hosting preserved 1.89 and 2.84 instead of about 1.45 and 2.19. The control in out/lab/20261219-131258 had ended the session before the final menu save.
- PASS in out/lab/20261219-131616. Both active bonuses survived a save in play. The solo reload restored 1.44, 1.66 and 2.19. The separate editor transition and world share also passed.

## History
- 2026-12-19: opened, corrected in 79d26310 and verified.
- 2026-12-19: released in 0.8.9.
