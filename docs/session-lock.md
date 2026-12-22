# Session lock

The standalone desktop handles **Super+L**. The compositor draws the lock
screen and suppresses client keyboard, pointer and touch input, desktop session
requests and screenshots while locked. Escape cancels initial password setup.
Once configured, the password is required to unlock. Failed attempts have an
increasing delay of up to 30 seconds. Input follows the current keyboard layout
and currently accepts 8–64 printable ASCII characters.

When the dedicated `/data` volume is mounted, the first password setup stores a
random salt and a PBKDF2-HMAC-SHA256 verifier through a kernel-only filesystem
path. Only the boot-created compositor receives the credential syscall grant.
The verifier is loaded at the next boot, and the desktop starts locked. An
invalid or unreadable record on a mounted volume locks the session and requires
offline recovery. The password itself is cleared after submission.

Without a mounted `/data`, the lock is explicitly marked as temporary during
setup and lasts until the compositor restarts. A missing or unmountable volume
cannot establish whether a persistent password previously existed.

Settings → Session Password opens a compositor-owned screen for changing an
existing password. The current password is verified with the same retry delay
as unlocking. The new password must be entered twice. Escape cancels the change.
The settings application never receives the passwords or their verifiers.

For a persistent change, the kernel writes and syncs a temporary record, moves
the previous record to a backup, and installs the new record. If installation
fails, it attempts to restore the previous record. On startup, a backup is read
when the primary record is absent. An invalid primary fails closed. The VFS
currently lacks a directory-sync guarantee, so recovery across arbitrary power
loss is not proven. A failed save leaves the compositor using the old verifier.

This is a development session lock. Account authentication, recovery tools,
encryption, and protection against offline disk modification remain unimplemented.

## Verification

Run `scripts/test-session-lock-host.ps1` for the PBKDF2 vector, setup, failure,
retry, password change and credential transaction recovery tests. Run
`scripts/test-session-password-qemu.ps1` for a two-boot password change test.
The x86-64 QEMU runner supports `-FileManagerOnly
-SessionLockTest` and an optional `-DataDisk` pointing to a dedicated GPT/ext4
test image. Boot the same image again with `-SessionLockResumeTest` to verify
startup locking, rejection, retry delay and successful unlock. Use a disposable
disk for these acceptance tests. The AArch64 runner supports `-DataDisk` and
`-SessionLockBootTest` for verifying the restored lock and four-CPU startup.
