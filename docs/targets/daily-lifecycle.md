# Daily-lifecycle closure: single account, login, power, recovery, updates

This note records the first version of the "daily use" work item: sign-in and
the single local account, real power-off/restart, boot-health recovery, app
install/upgrade, and the local system-update backend.  It also records what is
still missing so the gaps are not mistaken for implemented features.

**Status (2026-12-31):** host tests PASS; the x86-64 QMP acceptance PASSES
for login -> power off, login -> restart -> second boot, recovery-menu
continue, and the two-boot update-rollback case.  Network settings, the
Settings system-update page and actual replacement of the booted kernel image
are still missing.  The QMP runs were executed by the integration lead on the
x86-64 build produced by this work item; this note was updated afterwards
without starting QEMU again.

## Audit performed before the change

* Settings listed Wi-Fi, Ethernet, Bluetooth, VPN, proxy, DNS, firewall,
  power, battery, sleep, system updates, system backup, system recovery,
  startup apps and background apps as explicitly unimplemented pages.  This
  version does not claim any of them as done; the only new Settings content
  lives on the existing Session password page plus a local update backend.
* The compositor had a working session lock (PBKDF2-HMAC-SHA256, 600000
  iterations, rate limit, persisted session credential, password change) but
  no named account, no login screen identity, no autologin and no power
  actions.
* No ACPI S5/reset or PSCI power path existed.  The kernel already parsed
  ACPI tables and loaded ACPICA, so S5/reset could be added without replacing
  the table code.
* `/data/system` was already the persistent settings directory and the App
  Manager already had a real sideload install/remove/restore path with
  checksummed receipts and a catalog generation.  The missing install piece
  was a safe in-place upgrade.
* There was no boot-success marker or recovery state; the only recovery
  primitive was the session lock's storage-error state.

## Product constraint: one account

The OS has exactly one local user.  There is no user list, no add/remove
account flow, no account switching, no per-user home directories and no
multi-user login screen.  Application isolation stays capability/permission
based.  Login, lock, sign-out and shutdown all return to this same account.

* User ID is the fixed `OS_USER_ACCOUNT_USER_ID` (1000).
* The compositor only ever loads one record from the fixed kernel path.  A
  second record is not representable; the storage layer refuses `CREATE` when
  a record (or its interrupted-replacement backup) already exists, and treats
  a malformed record as a hard storage error rather than guessing.
* `user_account.h` validates the record shape (magic/version/size, fixed UID,
  PBKDF2 iteration count, canonical strings, flag bits, zero reserved bytes)
  and both the kernel backend and the compositor use that same helper.

## What was delivered

### A. Account and login

* `kernel/include/abi/user_account.h`: versioned record with username, display
  name, fixed UID, PBKDF2 iteration count, flags (password set, autologin,
  disabled, locked, must-change), session lock timeout, creation time, salt
  and 32-byte digest.  No plaintext password is stored.  `_Static_assert`
  fixes the layout at 192 bytes.
* `kernel/src/storage/user_account.c`: atomic create/replace with temp file,
  `rename_noreplace`, checksum and a backup slot for interrupted replacement.
  Record files are reserved from every VFS path check
  (`kernel/src/storage/system_paths.h`).
* `OS_LINUX_SYS_USER_ACCOUNT` (0x7fff0009) is gated to the kernel-designated
  Desktop Session compositor.  Operations: load, create, replace.
* The compositor creates one optional-password account on a fresh `/data`
  (no password => the desktop opens directly; a password => the existing
  lock screen becomes the sign-in screen).  A pre-account image's session
  credential is migrated into the account record.
* The sign-in/lock screen shows the account display name.  Password setup and
  change reuse the existing PBKDF2/session-lock state machine and rate limit.
  `OS_USER_ACCOUNT_FLAG_AUTOLOGIN` skips the prompt at boot; disabling or
  locking the account blocks sign-in and says so on screen.  Sign-in still
  works after a password change without rebooting.
* `kernel/user/settings_ui_model.h` + `settings_modern_ui.h` expose the account
  on the existing Session password page: account name/username, autologin
  toggle, sign out, restart and power off.  No "add account" or user list is
  offered.  The Settings app reads only the non-secret projection written by
  the compositor (`OS_USER_ACCOUNT_INFO_PATH`); the salted record stays behind
  the kernel gate.
* `kernel/src/storage/user_account.c` is host-tested (validation, policy,
  create/restore, interrupted replace, corrupted record, missing volume).

### B. Power, restart, sign-out and boot recovery

* `kernel/src/arch/x86_64/power.c`: real ACPI S5 power-off using the FADT
  PM1 control registers and `_S5` sleep type from ACPICA, plus a QEMU PIIX4/Q35
  PM-port fallback; reset via the FADT reset register/ACPICA with 8042 and
  0xCF9 fallbacks.  Block devices are flushed first.
* `kernel/src/arch/aarch64/power.c`: PSCI SYSTEM_OFF/SYSTEM_RESET (SMC
  conduit) after flushing block devices.  Not hardware-validated; see gaps.
* `OS_LINUX_SYS_SYSTEM_POWER` (0x7fff000b) is compositor-only.
* `OS_DESKTOP_OP_REQUEST_POWER` (Settings-only) implements sign-out, restart
  and power off with a two-press confirmation for restart/power off.  The
  compositor sends the Settings reply first and only then calls the kernel.
* The sign-in screen has its own power menu (Escape opens it; Up/Down +
  Enter; power off/restart need no password).  This works on the login screen,
  after Super+L lock, and on a disabled/locked account.
* Boot health: `kernel/src/storage/system_boot.c` records one boot attempt
  before the desktop starts.  The compositor calls
  `OS_SYSTEM_BOOT_OP_LOAD/STORE` (0x7fff000a) and clears the counter only
  after sign-in (or after the desktop becomes usable without a password).
  After `OS_SYSTEM_BOOT_MAX_ATTEMPTS` (3) unfinished boots,
  `RECOVERY_REQUESTED` opens a recovery menu before any client can receive
  input: Continue to desktop, Start safe mode (persisted, then restart),
  Roll back update, Power off, Restart.
* A corrupted boot-health record is reset with a recovery request; a corrupted
  account record is *not* reset (that would silently destroy the credential).
* **Safe mode is deliberately limited**: it is persisted and logged, but the
  current desktop does not yet have startup apps to suppress; the desktop
  still restores its normal layout.  Do not describe this as a full safe-mode
  desktop.

### C. App install/remove (completed parts)

* The existing sideload path already validated the capsule, recomputed the
  SHA-256, persisted a checksummed receipt and restored/verified installed
  apps at boot.  This version adds **in-place upgrade**:
  * reinstalling the same application ID is allowed (a conflicting built-in
    or unrelated installed ID is still rejected);
  * live instances are terminated before replacement;
  * the new tree is staged, the old tree is renamed to `.previous-<id>`, the
    staged tree becomes live, and the old tree is restored if the swap fails;
  * the in-memory registry entry is updated and the installed-app catalog
    generation is bumped (so the launcher/Settings refresh).
* Settings now offers "Review upgrade"/"Confirm upgrade" and still requires
  the separate confirmation press.  Install failure leaves the previous
  version installed.
* Uninstall continues to stop instances, atomically rename the app directory
  away, remove it and refresh the catalog.

### D. Local system-update backend

* `kernel/include/abi/system_update.h`: local package format (header with
  magic, version, build number, release/source, payload SHA-256, local-trust
  class and zero signing-key field).  There is **no publisher signature** and
  no network source in this version; the trust model is "locally trusted",
  as allowed by the first-version scope.
* `kernel/user/system_update.c` (host-tested): validate, stage, apply,
  rollback, confirm and active-manifest.  Slots are directories under
  `/data/system/updates/{staged,active,previous}`.  Staging writes and fsyncs
  both files under a new directory and publishes it with rename.  Apply keeps
  the old active slot as `previous` and restores it if promotion fails.
* Boot verification uses `system_boot.h`: an applied update becomes
  `VERIFYING` on the next boot; a confirmed sign-in commits it, while repeated
  unfinished boots mark it `ROLLED_BACK` and raise recovery.
* **Not done**: the actual boot image (Limine/ESP kernel and modules) is not
  replaced by this backend.  It proves the package, slot and verification
  state machine, not a new kernel being executed.  This is the main update
  limitation; it is not hidden behind UI wording.
* There is no Settings page for updates in this version.  The backend and boot
  state protocol exist and are testable through host tests and the QMP boot
  state preseed.

### E. Persistence

* Account: `/data/system/.os-account-v1` (+ `-tmp`/`-backup` transaction
  files), checksummed, atomically replaced.
* Boot health/update verification: `/data/system/.os-boot-state-v1`, same
  transaction pattern.
* Update slots: `/data/system/updates/...`.
* Existing desktop/app settings continue to use their existing files; they
  were not rewritten.

## Verification: host and build

Host (no QEMU):

```
powershell -NoProfile -File scripts/test-daily-lifecycle-host.ps1
powershell -NoProfile -File scripts/test-settings-modern-ui-host.ps1
```

The first script runs three host tests: single-account schema/policy/store,
boot-health + update verification state machine, and update package
validation/staging/apply/rollback (`system_update.c` + SHA-256).

Builds:

```
powershell -NoProfile -File scripts/build-x86_64-kernel-isolated.ps1 \
  -OutputDirectory build/isolated-daily-lifecycle
powershell -NoProfile -File scripts/build-wayland-framebuffer-demo.ps1 \
  -Architecture x86_64 -OutputDirectory build/daily-lifecycle-desktop
```

The AArch64 kernel source list was updated with the new storage/power files.
The three new AArch64 source files and `syscall/syscall.c` compile
individually with the AArch64 kernel flags.  The full AArch64 build currently
stops before the kernel link in the pre-existing
`kernel/user/driver_compat_linux_shims.c` static assertion
(`DRIVER_COMPAT_LINUX_DMA_ALLOCATION_MAX == CAP_HANDLE_LIMIT`, 128 vs 2048),
which is outside this work item and was not changed here.

The x86-64 QMP results are in the next section; the x86-64 build used for
those runs was the kernel and desktop build from this work item.

## QMP acceptance on x86-64 (executed 2026-12-31)

`scripts/test-daily-lifecycle-qemu.ps1` prepares a fresh `/data` image with a
preseeded checksummed account/boot-health record (test password `locktest9`)
and drives the Wayland QEMU harness.  The four daily-lifecycle cases were run
by the integration lead against the x86-64 build of this change set and all
passed.  Commands (the wrapper defaults to `-BaseEsp esp`):

```
powershell -NoProfile -File scripts/test-daily-lifecycle-qemu.ps1 -Case login-power
powershell -NoProfile -File scripts/test-daily-lifecycle-qemu.ps1 -Case restart
powershell -NoProfile -File scripts/test-daily-lifecycle-qemu.ps1 -Case recovery
powershell -NoProfile -File scripts/test-daily-lifecycle-qemu.ps1 -Case update-rollback
# Install/launch/remove still delegates to the existing three-boot test:
powershell -NoProfile -File scripts/test-daily-lifecycle-qemu.ps1 -Case app-install
# Prepare only (fresh /data + ESP staging, no QEMU process):
powershell -NoProfile -File scripts/test-daily-lifecycle-qemu.ps1 -Case login-power -StageOnly
```

Use `-KernelImage`, `-CompositorImage` and `-WelcomeImage` to reuse an existing
build; otherwise the wrapper builds the kernel and desktop into the run
directory.

### Runs and logs

Run IDs are UTC.  Each case has a serial log under `build/` and a run
directory under `build/daily-lifecycle-qemu/` (fresh `seed.img` and
`data-gpt.img`, except that update-rollback reuses its image for both phases).
The staged ESP is `build/wayland-file-manager-daily-<run>-<Test>-esp`.

| Case | Run ID | Serial log(s) | Staged ESP(s) |
| --- | --- | --- | --- |
| login-power | `20261231-233431-072` | `build/qemu-x86-wayland-file-manager-daily-20261231-233431-072-DailyLifecycleLoginPowerTest.log` | `...-DailyLifecycleLoginPowerTest-esp` |
| restart | `20261231-233901-657` | `build/qemu-x86-wayland-file-manager-daily-20261231-233901-657-DailyLifecycleRestartTest.log` | `...-DailyLifecycleRestartTest-esp` |
| recovery | `20261231-233942-963` | `build/qemu-x86-wayland-file-manager-daily-20261231-233942-963-DailyLifecycleRecoveryTest.log` | `...-DailyLifecycleRecoveryTest-esp` |
| update-rollback | `20261231-235038-621` | `...-20261231-235038-621-DailyLifecycleUpdateFailTest.log` and `...-20261231-235038-621-DailyLifecycleRecoverySignInTest.log` | `...-DailyLifecycleUpdateFailTest-esp`, `...-DailyLifecycleRecoverySignInTest-esp` |

The harness pass lines reported for the runs were:

* `Login, lock and sign-in power-menu power off PASS`
* `Lock, restart, second boot sign-in and power off PASS`
* `Recovery menu continue to desktop PASS`
* `Update verification boot ended without sign-in PASS` (first update phase)

### Serial evidence

login-power (`...233431-072-DailyLifecycleLoginPowerTest.log`):

```
system-boot: attempt=1 success=0 recovery=0 update=0
Wayland session restored locked
System boot: desktop ready, attempts=1 cleared, update=0 verified
Wayland session unlocked
Wayland session power menu opened
Wayland session power menu: power off selected
power: power off requested (ACPI S5)
```

restart (`...233901-657-DailyLifecycleRestartTest.log`); the same VM resets
and boots a second time, returns to the same account's login screen, then
powers off through that screen's power menu:

```
Wayland session power menu: restart selected
power: restart requested (ACPI reset)
system-boot: attempt=1 success=1 recovery=0 update=0
Wayland session restored locked
Wayland session power menu opened
Wayland session power menu: power off selected
power: power off requested (ACPI S5)
```

recovery (`...233942-963-DailyLifecycleRecoveryTest.log`):

```
system-boot: attempt=3 success=0 recovery=1 update=0
System recovery: recovery requested after an unfinished boot or update
System recovery: continue selected
System boot: desktop ready, attempts=3 cleared, update=0 verified
```

update-rollback (`...235038-621`), two boots of the same `/data` image:

```
# first boot, DailyLifecycleUpdateFailTest: update VERIFYING, no sign-in, power off
system-boot: attempt=1 success=0 recovery=0 update=2
Wayland session restored locked
Wayland session power menu: power off selected
power: power off requested (ACPI S5)

# second boot, DailyLifecycleRecoverySignInTest: update ROLLED_BACK + recovery
system-boot: attempt=2 success=0 recovery=1 update=4
Wayland session restored locked
System recovery: update rolled back after failed verification
System recovery: continue selected
System boot: desktop ready, attempts=2 cleared, update=4 verified
Wayland session unlocked
```

`update=2` is `VERIFYING`; `update=4` is `ROLLED_BACK`.  The first boot
deliberately does not sign in, so the applied update never reaches the
`COMMITTED` state; the second boot raises recovery and rolls it back.

### Harness details added during acceptance

* The final power/restart key of each daily-lifecycle case is injected with
  `Send-QmpKeyTap ... -PressOnly`: after the guest powers off or resets, a
  follow-up key-up would be sent to a dead or rebooting VM.  Earlier daily
  attempts without this are the preceding `build/qemu-x86-...-daily-*` logs.
* The restart case is the only daily case that does not add `-no-reboot` to
  the QEMU arguments; that lets the ACPI reset actually reboot the machine.
  The other runs keep `-no-reboot`, so a reset would terminate QEMU instead.
* `run-wayland-qemu.ps1` has daily-specific pass/fail handling
  (`$dailyLifecyclePassed`), so a missing marker fails the run with
  `Daily lifecycle acceptance failed` instead of falling through to generic
  File Manager acceptance.

The update-rollback run uses one fresh data image for both phases; the other
cases each start from their own fresh image.  The QMP runs above are the
x86-64 evidence; AArch64 runtime and real-hardware power paths remain
unverified.

## Not completed / limitations

* **Network settings (Ethernet/Wi-Fi/DNS/proxy/firewall) are not implemented.**
  The Settings categories remain honest `UNAVAILABLE` entries.  No fake
  no-device state was added for Wi-Fi and no Ethernet state/config UI or
  syscall was added.  This is the largest remaining item in the daily-use
  closure.
* **System update has no Settings UI and does not replace the booted kernel.**
  Only the local package/slot/verification backend is present.
* **Real sign-out is currently a locked session**, not process teardown:
  applications keep running and are reachable after re-authentication.  The
  single-account sign-out screen and lock path are real; terminating all app
  instances on sign-out is future work.
* The **session lock timeout** is stored in the account record but the
  compositor does not yet enforce it on idle; the lock is still explicit
  (Super+L / sign out).
* The account display name and username are shown in Settings, but this
  version has no rename control for them; the backend and login screen already
  use the display name.
* The **Start menu power entry was not added** because the Start menu/desktop
  icon area belongs to another work item in this change set; power is exposed
  on the sign-in screen and in Settings.
* The application **upgrade path has no QMP case yet**; the existing
  three-boot `app-install` case covers install, launch and removal only.
* **Safe mode** records the flag and logs it, but there are no startup apps to
  suppress yet and the desktop layout is not reduced.
* **AArch64 power** uses an SMC PSCI call without parsing the firmware device
  tree; no hardware validation was done.  Real-hardware ACPI/EC reset and
  suspend paths are unverified.
* **Multi-user is intentionally absent** by product decision.
* The x86-64 QMP cases were executed by the integration lead (see the
  executed section and its run IDs/logs); this documentation update itself did
  not start QEMU.  AArch64 runtime and real-hardware power/Wi-Fi remain
  unverified.  The network and Settings update-page items require
  implementation before they can be validated at all.
