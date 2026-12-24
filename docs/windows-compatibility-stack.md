# Windows and Linux compatibility stack

This plan separates Windows application compatibility, graphics translation,
filesystem access, development tools, managed runtimes, and kernel-driver
compatibility. The machine-readable component inventory is
[`config/windows-compatibility-stack.json`](../config/windows-compatibility-stack.json).

## Current repository state

- The OS has a custom, limited AMD64 PE/Win32 path: PE loading, a small set of
  DLL shims, selected file APIs, and hand-written compatibility code. This is
  not Wine and does not imply general Windows application compatibility.
- The Win32 user-mode subset now exposes ANSI command-line and path wrappers
  (`GetCommandLineA`, `GetFileAttributesA`, `CreateFileA`, `DeleteFileA`,
  `MoveFileA`) over the existing UTF-16 kernel shims. Conversion is ASCII-only;
  non-ASCII input fails with `ERROR_NO_UNICODE_TRANSLATION`. The boot-time Win32
  PE smoke checks ANSI file attributes, file open and the ANSI command line
  alongside the UTF-16 path; general ANSI CRT startup, code pages and arbitrary
  `.exe` compatibility remain outside this slice.
- Win32 process parameters now include a minimal environment block with
  `PATH=/ext`, `TEMP=/ext`, `TMP=/ext` and `USERPROFILE=/ext`, and the shim
  implements `GetEnvironmentVariableW`/`GetEnvironmentVariableA`. Environment
  lookup is case-insensitive; the ANSI conversion is ASCII-only. These paths use
  the current OS filesystem namespace rather than Windows drive letters.
- The Win32 subset now exposes the basic CRT-facing startup API:
  `GetStartupInfoW`/`GetStartupInfoA` fill the AMD64 `STARTUPINFO` size,
  standard-handle/show flags, and standard handles; `GetEnvironmentStringsA`
  allocates and converts the double-NUL environment block from kernel32's heap,
  and `FreeEnvironmentStringsA` releases it. The boot-time Win32 PE smoke covers
  these startup APIs; its result mask is now `0x7FFFFFF` after the timing
  additions below. Conversion remains ASCII-only and the structures are fixed
  to the AMD64 layout; this is not a complete CRT, process-creation, or
  arbitrary `.exe` implementation.
- The Win32 user-mode timing subset now exposes `QueryPerformanceFrequency`,
  `QueryPerformanceCounter`, `GetSystemTimeAsFileTime`, and
  `GetSystemTimePreciseAsFileTime`. `GetSystemTimeAsFileTime` uses a dedicated
  Win32 syscall backed by the kernel realtime clock and returns 100 ns units
  from the 1601 epoch; the precise variant follows the same path. QPC reports a
  fixed 1000 Hz frequency and maps the counter to the millisecond tick count, so
  it is monotonic but limited to the 10 ms tick resolution. The boot-time Win32
  PE smoke checks nonzero/increasing QPC and FILETIME values and requires
  FILETIME to be at least 2020; the result mask is now `0x7FFFFFF`. A
  full-configuration x86-64 QEMU boot reaches M10 with no mismatch or panic.
  Evidence: `build/win32-time/qemu-full.log`. This is not a high-resolution
  timer and does not make arbitrary `.exe` applications runnable.

- The Win32 user-mode timing subset also exports `GetSystemTime`, `GetLocalTime`,
  `FileTimeToSystemTime`, `SystemTimeToFileTime`, `FileTimeToLocalFileTime`,
  `LocalFileTimeToFileTime`, and `GetTimeZoneInformation`. These reuse the
  existing `GetSystemTimeAsFileTime` syscall; no new kernel call is added.
  Local time equals UTC, both local file-time conversions are identity, and
  timezone information reports zero bias, zero daylight bias, names `UTC`, and
  `TIME_ZONE_ID_UNKNOWN`. Conversions cover years 1601 through 30827, including
  leap years and day-of-week. The Win32 smoke checks the SYSTEMTIME/FILETIME/
  TIME_ZONE_INFORMATION layouts, current-time and epoch round trips, a leap day,
  local identity, timezone fields, invalid inputs, and null pointers, then
  prints `Win32 time conversion API bridge PASS`. Two full QEMU runs pass all
  existing UCRT/Win32 markers and the new marker with no result mismatch or
  panic. This is a UTC-only conversion shim, not a timezone/DST database, and it
  does not provide `GetDynamicTimeZoneInformation`,
  `SystemTimeToTzSpecificLocalTime`, or other full Win32 time APIs.

- The Win32 user-mode file subset now exports `FindFirstFileW`,
  `FindFirstFileA`, `FindNextFileW`, `FindNextFileA`, and `FindClose`. The
  x86-64 kernel adds syscall 110 for indexed enumeration of an absolute ASCII
  directory path; it returns UTF-8 names, directory/normal/read-only attributes
  (read-only derived from the child `vfs_stat` mode when no write bit is set),
  file size and three FILETIMEs (from `vfs_stat`) while skipping `.` and `..`. kernel32 keeps eight fixed
  search contexts, supports case-insensitive ASCII `*`/`?` matching plus `*.*`,
  and implements the Windows no-match/no-more-files/invalid-handle error paths.
  The Win32 smoke checks the 592/320/296-byte FIND_DATA and record layouts,
  creates a directory, files, and a subdirectory, then verifies wildcard,
  exact-path, ANSI, missing-match, attribute, size, nonzero file time, and
  close-error cases and
  prints `Win32 FindFirstFile/FindNextFile/FindClose bridge PASS`. Two full QEMU
  runs pass all existing UCRT/Win32 markers plus the new marker and M10 without
  a result mismatch or panic. This is bounded: absolute ASCII paths only (up to
  260 wide characters), eight concurrent searches, no relative/drive/UNC/reparse
  handling, no 8.3 alternate names, only READONLY plus directory/normal
  attributes (HIDDEN/SYSTEM/ARCHIVE are not mapped), and timestamps come from
  VFS for lwext4/FAT files (other backends and directories created by mkdir can
  be zero). The
  Win32 smoke stack was enlarged from one 4 KiB page to 16 pages
  (64 KiB) for the deeper test call chain; general Windows process stack sizing
  is unchanged.
- The Win32 file subset exports `FindFirstFileExW/A` (kernel32 exports 141) as
  bounded wrappers over `FindFirstFileW/A`. They accept FindExInfoStandard/Basic,
  FindExSearchNameMatch and a null search filter, and accept the
  CASE_SENSITIVE/LARGE_FETCH/ON_DISK flag bits without changing behavior. Other
  info levels, LimitToDirectories/LimitToDevices search operations, non-null
  filters or unknown flags return `ERROR_INVALID_PARAMETER`. The Win32 smoke's
  `win32_find_ex_test` checks Standard, Basic, ANSI, null filter, accepted flags
  and invalid arguments, printing `Win32 FindFirstFileEx bridge PASS`. Two full
  QEMU boots with the existing kernel, new kernel32 and smoke passed the new
  marker, UCRT-multibyte/Win32 markers, M9/M10 and no result mismatch or panic.
  Limits: only Standard/Basic, NameMatch and a null filter; the three additional
  flags do not alter behavior; Basic does not change field layout or truncate
  alternate names; the existing eight search contexts, ASCII paths and VFS
  timestamps still apply (other backends zero); no new kernel syscall; only
  x86-64 Win32; the existing
  smoke result mask is unchanged.
- The Win32 file subset exports `SetFileAttributesW/A` (kernel32 exports 141)
  through x86-64 Win32 syscall 116 (`SYS_WIN32_SET_FILE_ATTRIBUTES_W`, added to
  the x64 whitelist). The kernel checks Win32 personality, write rights, path
  conversion and the write root, then uses vfs_chmod to map
  FILE_ATTRIBUTE_READONLY by clearing mode bits 0222 and maps other attribute
  values by adding owner-write 0200; HIDDEN/SYSTEM/ARCHIVE/DIRECTORY and other
  attribute bits are not persisted. Missing paths return ERROR_FILE_NOT_FOUND,
  permission/root/chmod failures return ERROR_ACCESS_DENIED, invalid paths
  return ERROR_INVALID_PARAMETER, and success clears last error. The Win32
  smoke's win32_set_attributes_test checks W read-only setting and
  GetFileAttributesW observation, A restore/observation and a missing-path
  error, printing `Win32 SetFileAttributes bridge PASS`. Two full QEMU boots
  with the rebuilt kernel, kernel32 and smoke passed the new marker, existing
  Win32/UCRT markers, M9/M10 and no result mismatch or panic. Evidence:
  build/win32-setattrs-api/run-setattrs-pass1.log and pass2.log,
  serial-setattrs-pass1.log and pass2.log, build-evidence.txt, and
  build/kernel-win32-setattrs.log. Limits: only the read-only attribute is
  mapped to VFS mode; restoring writable only adds owner-write 0200 and does
  not restore group/other write bits or ACLs; other attributes are not
  persisted; directory readonly behavior, real read-only open/write denial and
  FAT paths were not runtime-tested through Win32; no ACL/security
  descriptor/hidden/system/reparse support; only x86-64 Win32; the existing
  smoke result mask is unchanged.
- FAT VFS metadata now exposes real-time timestamps and read-only attributes.
  FatFs was built with FF_USE_CHMOD=1 and FF_FS_NORTC=0 so f_chmod/f_utime
  exist and fatfs_vfs.c provides get_fattime from the kernel RTC (fixed UTC).
  fatfs_stat converts FILINFO fdate/ftime (1980-2107, two-second resolution) to
  Unix seconds for atime/mtime/ctime and maps AM_RDO into the readonly mode
  bits; fatfs_chmod calls f_chmod, fatfs_set_times calls f_utime (mtime only),
  and fatfs_fstat/readdir now fill times (fstat refreshes through a stored
  drive path and falls back to an open-time timestamp); lwext4 readdir and
  module_vfs stat/fstat still initialize timestamp fields to zero; lwext4 fstat
  supplies timestamps through the path/snapshot logic in the following bullet.
  A boot self-test creates
  /fatfs-metadata-test.txt on the root FAT12 volume, first asserts its initial
  mtime is greater than 1700000000, sets mtime=1700000000, reads it back through
  path stat and also reopens the file and asserts vfs_fstat reports the same
  mtime, toggles read-only and restores write mode, removes the file, and prints
  `storage: FatFs VFS timestamp/attribute PASS`. x86-64 boot also registers the
  same drive 0 at the nested mount `/ext/fat`, so the `/ext`-scoped Win32 smoke
  can reach FAT. Its new win32_fat_metadata_test creates
  /ext/fat/win32-fat-metadata.txt, checks nonzero initial GetFileTime, writes
  LastWrite FILETIME 133444736000000000 (Unix 1700000000) and reads it back,
  sets read-only and observes 0x1, calls FindFirstFileW to verify the READONLY
  bit and LastWrite time, restores NORMAL and observes 0x20, calls
  FindFirstFileW again to verify WIN32_FILE_ATTRIBUTE_NORMAL (0x80) with the
  time unchanged, then removes the file, printing
  `Win32 FAT metadata bridge PASS`. Two full QEMU boots passed the FAT markers,
  existing Win32/UCRT markers, M9/M10 with no panic or result mismatch; the
  AArch64 kernel compiled. Evidence:
  build/win32-fat-attrs/run-win32-fat-attrs-pass1.log and pass2.log,
  serial-win32-fat-attrs-pass1.log and pass2.log,
  build/kernel-win32-fat-attrs.log, build/win32-fat-attrs-smoke-build.log,
  build/aarch64-kernel-win32-attrs.log, build/fatfs-fstat/run-fatfs-fstat-pass1.log
  and pass2.log, serial-fatfs-fstat-pass1.log and pass2.log,
  build/kernel-fatfs-fstat.log, build/aarch64-kernel-fatfs-fstat.log,
  build/fatfs-rtc/run-fatfs-rtc-pass1.log and pass2.log,
  build/kernel-fatfs-rtc.log, and the
  build/fatfs-rebuild-{x86,aarch64}.err logs. Limits: get_fattime uses fixed UTC
  and returns 0 if the RTC is unavailable; FAT timestamps have two-second
  resolution, atime/ctime derive from mtime and birthtime is zero;
  f_utime/Win32 SetFileTime write only mtime; FAT fstat falls back to the
  open-time timestamp when the path disappears; Win32 tests cover file read-only
  and write time but not directory
  times or HIDDEN/SYSTEM/ARCHIVE; FindFirst reports normal files as 0x80 while
  GetFileAttributes reports writable files as 0x20 (existing semantic split);
  `/ext/fat` is a boot-time nested mount and does not appear in the lwext4 /ext
  enumeration; FAT FindFirst attributes come from kernel32 enumeration/vfs_stat,
  not directly from DIR entries; AArch64 FAT timestamps were compile-checked
  only and there is no AArch64 Win32 personality.
- Linux lwext4 fstat timestamps are now populated. lwext4_file_t records the
  VFS-relative path and an open-time node snapshot; lwext4_fstat refreshes times
  through lwext4_stat_path while the path is readable and falls back to the
  snapshot when the path fails or its times are all zero. Write/create/truncate/
  append opens capture kernel RTC seconds and fill node times if the immediate
  stat cannot yet observe the inode timestamp changes. linux_aarch64_smoke.S
  calls fstat (80) after fsync and before close, verifies atime/mtime/ctime at
  offsets 72/88/104 of the AArch64 stat structure are nonzero, and prints
  `AArch64 Linux fstat timestamps: PASS`. The test script adds the fstat marker,
  FAIL pattern and fstat_seen summary. The prebuilt x86_64/AArch64 lwext4
  archives were rebuilt because isolated kernels link that archive containing
  lwext4_vfs.o, then the kernels were rebuilt. Two full AArch64 QEMU boots with
  the rebuilt kernel passed fstat/stat/statx, robust-list, prctl, mmap/lwext4,
  execve, PL031 and M11 with all=True/bad=False. Two x86-64 QEMU boots with the
  rebuilt x86-64 kernel and UCRT/Win32 image passed GetFileInformationByHandle,
  GetFileTime, SetFileTime, FAT metadata and UCRT markers with no mismatch or
  panic, confirming the lwext4 fstat change did not regress the desktop/Win32
  image. Evidence: build/aarch64-fstat-final-pass1.log and
  build/aarch64-fstat-final-pass2.log, build/aarch64-fstat-final-serial-pass1.log
  and build/aarch64-fstat-final-serial-pass2.log,
  build/x86-lwext4-fstat/run-x86-lwext4-fstat-pass1.log and pass2.log,
  serial-x86-lwext4-fstat-pass1.log and pass2.log,
  build/aarch64-kernel-lwext4-fstat3.log, build/kernel-lwext4-fstat3.log,
  build/lwext4-rebuild-x86-fstat.log,
  build/lwext4-rebuild-aarch64-fstat.log. Limits: fstat uses path stat first
  and falls back to a potentially stale open-time snapshot after rename/unlink;
  the open-time fill applies only to write/create/truncate/append opens with a
  valid RTC; timestamps remain second-resolution with no subsecond/timezone;
  only a single AArch64 lwext4 file is runtime-tested, x86-64 Linux fstat has no
  direct syscall assertion (x86-64 only has full-boot Win32/UCRT regression),
  and FAT fstat still returns zero times; AArch64 desktop build dependencies
  remain unresolved.
- The Win32 user-mode file subset now exports `GetFileAttributesExW` and
  `GetFileAttributesExA`. `win32_find.h` defines the AMD64 36-byte
  `win32_file_attribute_data_t` layout; the shim reuses `FindFirstFileW` to copy
  attributes, the three FILETIME fields and the 64-bit size, then closes the
  search handle. Only the standard info level is accepted; null arguments or
  unsupported levels return `ERROR_INVALID_PARAMETER`, and missing paths retain
  `ERROR_FILE_NOT_FOUND`. The ANSI wrapper reuses the existing ASCII/CP_ACP
  conversion. The Win32 smoke's find test now also covers the 36-byte layout,
  file and directory attributes/size, nonzero file times, ANSI, missing-path,
  invalid-level and null-argument cases, and prints `Win32 GetFileAttributesEx
  bridge PASS`. Two
  full QEMU boots using the current-kernel/UCRT-wide image, the rebuilt
  kernel32 and smoke pass all existing markers plus the new marker and M10 with
  no result mismatch or panic. Limits: standard info level only; the existing
  eight search contexts, ASCII paths and FindFirstFile timestamp semantics
  apply; timestamps come from the VFS enumeration (other backends zero); no
  ACL/security descriptors or AArch64 Win32.
- The Win32 user-mode file subset also exports the legacy `GetFileSize` and
  `SetFilePointer` wrappers (kernel32 exports 129). `GetFileSize` delegates to
  `GetFileSizeEx`, optionally writes the high DWORD and returns the low DWORD.
  `SetFilePointer` reconstructs the signed 64-bit distance from the low/high
  pair (or sign-extends the low value when the high pointer is null), delegates
  to `SetFilePointerEx`, writes the high result when requested and returns the
  low result; failures return `0xFFFFFFFF` and retain the Ex last error. The
  Win32 smoke's `win32_legacy_file_test` creates and writes a six-byte file,
  checks `GetFileSize` with high and null high pointers, tests BEGIN/END seeks
  and high-pointer writeback, reads expected bytes, and rejects invalid move
  methods and invalid handles; it prints
  `Win32 GetFileSize/SetFilePointer bridge PASS`. Two full QEMU boots using the
  UCRT-multibyte image, rebuilt kernel32 and smoke passed with existing
  UCRT/Win32 markers, M9/M10 and no result mismatch or panic. Limits: only the
  two legacy wrappers; no new kernel syscall; no `GetFileTime`/`SetFileTime`,
  `FlushFileBuffers` or `SetEndOfFile`; files above 4 GB and real high-32-bit
  offsets were not runtime-tested; the existing Win32 smoke result mask is
  unchanged; no AArch64 Win32.
- The Win32 file subset now exports `GetFileInformationByHandle` (kernel32
  exports 141) through x86-64 Win32 syscall 112
  (`SYS_WIN32_GET_FILE_INFORMATION`). The kernel validates the personality,
  read rights, handle and a 52-byte writable output buffer, reads VFS `fstat`
  and fills `win32_file_information_t`: attributes map directories, writable
  files and read-only entries; the 64-bit size and VFS inode are split into
  high/low DWORDs; `nNumberOfLinks` is fixed at 1; volume serial is 0. The kernel
  also runs vfs_stat on the registered handle path and converts VFS Unix-second
  timestamps to FILETIMEs: creation uses birthtime, falling back to ctime when
  birthtime is 0; access uses atime and write uses mtime. The Win32 smoke's
  `win32_file_information_test` checks the 52-byte layout,
  attributes/size/nonzero times/volume serial/link count/nonzero inode index,
  null output pointer and invalid handle, and prints
  `Win32 GetFileInformationByHandle bridge PASS`. Two full QEMU boots used the
  rebuilt kernel with new kernel32 and smoke and passed the new marker, existing
  UCRT-multibyte/Win32 markers, M9/M10 and no result mismatch or panic. Limits:
  volume serial and link count are fixed values; FILETIMEs come only from
  lwext4 timestamps (other backends are zero) and are not updated on every
  write/read; creation falls back to ctime; subsecond/timezone/leap-second
  handling is absent; handle times are read via the path stat and may be lost
  after rename; SetFileTime is described in a later bullet; FAT inodes may be zero; no ACL/security
  descriptors or reparse points; nonzero high file-index bits and files above
  4 GB were not runtime-tested; only x86-64 Win32; the existing Win32 smoke
  result mask is unchanged.
- VFS now carries atime/mtime/ctime/birthtime Unix seconds in
  `vfs_node_info_t`. lwext4 path stat fills them from inode getters; opening a
  write/create/truncate/append handle uses the kernel realtime clock to set
  atime/mtime/ctime, and sets crtime only when the file did not exist before
  the open. Win32 syscall 112 copies these times into FILETIMEs, and kernel32
  adds `GetFileTime` (kernel32 exports 141), filling three optional output
  pointers from `GetFileInformationByHandle` and accepting NULL pointers. The
  Win32 smoke's `win32_get_file_time_test` creates a file, verifies all three
  times are nonzero and match GetFileInformationByHandle, checks all-NULL
  pointers succeed and an invalid handle fails with
  ERROR_INVALID_HANDLE, printing `Win32 GetFileTime bridge PASS`. Two full QEMU
  boots with the rebuilt x86_64 lwext4.a, kernel, kernel32 and smoke passed the
  new marker, existing Win32/UCRT markers, M9/M10 and no mismatch or panic; the
  AArch64 lwext4.a was also rebuilt and the AArch64 kernel compiled. Evidence:
  build/win32-filetime-api/run-filetime-pass1.log and pass2.log,
  serial-filetime-pass1.log and pass2.log, build-evidence.txt,
  build/kernel-win32-filetime.log, build/build-lwext4-x86_64-timestamps.log,
  build/build-lwext4-aarch64-timestamps.log, and
  build/aarch64-kernel-timestamps.log. Limits: lwext4 and FAT provide times
  (FAT uses 2-second resolution and only mtime is writable; other backends
  return zero); timestamps update at write/create/truncate/append open rather
  than every write/close or read; 32-bit Unix seconds without subsecond/timezone/
  leap-second handling; path-stat lookup means rename may lose handle times;
  GetFileInformationByHandleEx Basic ChangeTime and directory mkdir timestamps
  remain zero; SetFileTime is described in a later bullet; no read-side atime updates or timestamp validation;
  AArch64 Win32 is not built.
- Win32 directory and attribute times now propagate from VFS. The
  win32_find_entry_t record grew from 272 to 296 bytes with creation/access/write
  FILETIMEs; kernel syscall 110 fills them from the child vfs_stat (birthtime or
  ctime, atime, mtime), and FindFirstFileW/A and FindNextFileW/A copy them into
  WIN32_FIND_DATA. GetFileAttributesExW/A inherits those times through
  FindFirstFileW, and FileBasicInfo fills CreationTime/LastAccessTime/
  LastWriteTime from GetFileInformationByHandle while leaving ChangeTime zero.
  The Win32 smoke now asserts nonzero alpha.txt times in FindFirst/GetFileAttributesEx,
  updated record size 296, and nonzero Basic times; two full QEMU boots with the
  rebuilt kernel, kernel32 and smoke passed FindFirst/GetFileAttributesEx/
  GetFileInformationByHandleEx/GetFileTime/SetFileAttributes and existing
  Win32/UCRT markers, M9/M10, with no panic or result mismatch. Evidence:
  build/win32-timeprop-api/run-timeprop-pass1.log and pass2.log,
  serial-timeprop-pass1.log and pass2.log, build-evidence.txt, and
  build/kernel-win32-timeprop.log. Limits: lwext4 timestamps only (FAT/other
  backends zero); directory mkdir does not update timestamps; Basic ChangeTime
  remains zero; time lookup still depends on path stat; SetFileTime is described below; AArch64
  Win32 is not built.
- Win32 `SetFileTime` and VFS time writes: kernel32 exports SetFileTime
  (kernel32 exports 141) through x86-64 Win32 syscall 117
  (SYS_WIN32_SET_FILE_TIME, added to the x64 whitelist). The VFS backend gains
  set_times and a vfs_set_times helper; lwext4 writes atime/mtime/ctime with the
  ext4 setters and ignores ext4_crtime_set failure (ext2-style inodes lack
  crtime). The kernel validates personality, write rights, write root, handle
  and registered path, copies optional creation/access/write FILETIME user
  pointers, converts them to Unix seconds and merges them into the current VFS
  times. Creation writes both birthtime and ctime; ext4 reads birthtime while
  ext2-style inodes fall back to ctime so the requested creation time is still
  readable. Setting only access/write preserves ctime. FILETIME values before
  the Unix epoch return ERROR_INVALID_PARAMETER; FILETIME 0 maps to VFS time 0.
  The Win32 smoke's win32_set_file_time_test sets creation/access/write to
  baseline minus 3/2/1 seconds, verifies exact GetFileTime readback, verifies a
  partial write-only set preserves creation/access, and checks invalid-handle
  ERROR_INVALID_HANDLE, printing `Win32 SetFileTime bridge PASS`. Two full QEMU
  boots with the rebuilt x86_64 lwext4 archive, kernel, kernel32 and smoke
  passed the new marker, existing GetFileTime/time-propagation/Win32/UCRT
  markers, M9/M10 and no panic or result mismatch; the AArch64 lwext4 archive
  was rebuilt and the AArch64 kernel compiled. Evidence:
  build/win32-settime-api/run-settime-pass1.log and pass2.log,
  serial-settime-pass1.log and pass2.log, build-evidence.txt,
  build/kernel-win32-settime.log, build/build-lwext4-x86_64-settime.log,
  build/build-lwext4-aarch64-settime.log, and build/aarch64-kernel-settime.log.
  Limits: lwext4 and FAT support set_times (FAT writes mtime only); other
  backends fail; ext2 creation uses a ctime
  alias and crtime write failure is ignored; normal write-open ctime updates can
  shift creation that relies on the ctime fallback; SetFileTime does not
  independently advance ctime (only writes it with creation); only process
  write scope/root are checked, not handle-specific write access; no
  subsecond/timezone/ACL; only x86-64 Win32, AArch64 Win32 unbuilt.
- The Win32 file subset now exports `FlushFileBuffers` and `SetEndOfFile`
  (kernel32 exports 132) through x86-64 Win32 syscalls 113/114. FlushFileBuffers
  validates global write and handle write access, then calls `vfs_sync(file, 0)`
  under the VFS lock. SetEndOfFile validates write access, reads the current
  `vfs_tell` position and truncates to it with `vfs_truncate`. Invalid handles
  return `ERROR_INVALID_HANDLE`, read-only handles return `ERROR_ACCESS_DENIED`,
  backend failures return error 30, and success clears last error. The Win32
  smoke's `win32_flush_end_of_file_test` creates a five-byte file, verifies a
  flush, truncates it to two bytes and checks size 2, then checks read-only and
  invalid-handle failures; it prints `Win32 FlushFileBuffers/SetEndOfFile bridge
  PASS`. Two full QEMU boots with the rebuilt kernel, kernel32 and smoke passed
  the new marker, UCRT-multibyte/Win32 markers, M9/M10 and no result mismatch or
  panic. Limits: flush maps only to the VFS backend sync (not real-media
  durability or directory/volume handles); SetEndOfFile truncates only at the
  current pointer; no GetFileTime/SetFileTime, file locking or overlapped I/O;
  only x86-64 Win32; the existing smoke result mask is unchanged.
- The Win32 file subset exports `GetFinalPathNameByHandleW/A` (kernel32 exports
  134) through x86-64 Win32 syscall 115 (`SYS_WIN32_GET_FILE_PATH`). The kernel
  copies the canonical path registered for the handle into a bounded 512-byte
  local buffer under the VFS lock and returns its length; it writes a
  NUL-terminated path only when the caller's capacity is sufficient. The W
  wrapper converts the ASCII path to UTF-16, the A wrapper copies bytes, and
  both return the required length including NUL when the buffer is null or too
  small, or the path length excluding NUL on success. Flags are currently
  ignored; invalid handles and overlong paths use kernel last-error codes. The
  Win32 smoke's `win32_final_path_test` checks W/A output, too-small and null
  buffer length queries, and invalid-handle failure, printing
  `Win32 GetFinalPathNameByHandle bridge PASS`. Two full QEMU boots with the
  rebuilt kernel, kernel32 and smoke passed the new marker, UCRT-multibyte/Win32
  markers, M9/M10 and no result mismatch or panic. Limits: returns OS-native
  `/ext/...` paths, not `\\?\C:\...`; FILE_NAME_NORMALIZED/OPENED and
  VOLUME_NAME_* flags are unimplemented; Win32 paths are currently ASCII
  absolute paths only; no non-ASCII/UTF-16 or long-path coverage; no
  volume/network path normalization; only x86-64 Win32; the existing smoke
  result mask is unchanged.
- The Win32 file subset exports `GetFileInformationByHandleEx` (kernel32
  exports 141), reusing `GetFileInformationByHandle` (syscall 112) and
  `GetFinalPathNameByHandleW` (syscall 115) without a new kernel syscall. It
  supports FileBasicInfo (40 bytes), FileStandardInfo (24 bytes),
  FileAttributeTagInfo (8 bytes), FileNameInfo (variable) and FileIdInfo
  (24 bytes). Basic returns attributes with CreationTime/LastAccessTime/
  LastWriteTime from GetFileInformationByHandle and ChangeTime zero; Standard sets
  AllocationSize/EndOfFile to the file size, NumberOfLinks 1, DeletePending 0
  and Directory from the attribute; AttributeTagInfo returns the attributes
  and a fixed ReparseTag 0; Id has volume serial 0 and stores the inode in the
  first 8 file-ID bytes. FileNameInfo returns a 4-byte FileNameLength followed
  by the UTF-16 OS-native path without NUL; a buffer with at least 4 bytes but
  too small for the path receives the required length and the call fails with
  `ERROR_MORE_DATA` (234); null buffers or sizes below 4 fail with
  `ERROR_BAD_LENGTH` (24). Fixed classes return `ERROR_BAD_LENGTH` for null or
  undersized buffers, unsupported classes return `ERROR_INVALID_PARAMETER`,
  and invalid handles inherit the underlying error. The Win32 smoke's
  `win32_file_information_ex_test` checks the five layouts/fields, FileNameInfo
  content/length and more-data paths, tiny/null buffers, an unsupported class
  and invalid handles, printing `Win32 GetFileInformationByHandleEx bridge PASS`
  and `Win32 GetFileInformationByHandleEx FileNameInfo/AttributeTag PASS`. Two
  full QEMU boots with a kernel providing syscalls 112/115, new kernel32 and
  smoke passed both markers, the UCRT-multibyte/Win32 markers, M9/M10, and no
  result mismatch or panic. Limits: FileNameInfo returns `/ext/...` native
  paths without `\\?\C:\...` or volume-name normalization and excludes NUL from
  FileNameLength; no FileStreamInfo, FileCompressionInfo or FileRenameInfo;
  ReparseTag is fixed to 0; times, volume serial and ChangeTime are fixed;
  AllocationSize is not cluster-rounded; FileId carries only the low 64 bits of
  an inode; directory handles, long/non-ASCII paths, files over 4 GB and real
  high-64-bit IDs were not runtime-tested; only x86-64 Win32; no new kernel
  syscall and the smoke result mask is unchanged.
- The Win32 user-mode path layer now supports a process-local current directory
  and relative paths. It exports `GetCurrentDirectoryW/A` and
  `SetCurrentDirectoryW/A`, and resolves inputs before each W file syscall
  (`GetFileAttributes`, `CreateFile`, `DeleteFile`, `MoveFile`,
  `CreateDirectory`, `RemoveDirectory`, and `FindFirstFile`). The default
  directory is `/ext`; `.` and `..` are collapsed lexically, separators are
  normalized to `/`, and paths are limited to 260 wide characters.
  Double-separator-shaped device/UNC paths are handed to the kernel's existing
  bounded handling (including `\\.\NUL`), while drive-colon paths are rejected.
  The Win32 smoke checks the initial directory, buffer-size queries,
  failure-preserves-cwd behavior, relative create/attribute/find/move/delete/
  remove operations, `..`, and ANSI variants, then prints `Win32
  current-directory and relative path bridge PASS`; two full QEMU runs pass.
  Limits: the current directory is static per-process DLL state, there are no
  Win32 threads or per-thread directories, it is not inherited from the kernel
  or a parent process, and drive/UNC/`\\?\`/symlink/reparse resolution is not
  implemented.
- The Win32 user-mode subset now also exports `GetSystemInfo` and
  `GetNativeSystemInfo`. The 48-byte AMD64 `SYSTEM_INFO` layout is defined in
  `kernel/include/abi/win32_system.h`. kernel32 obtains the online CPU count
  through the native `SYS_CPU_INFO` syscall (now admitted by the x86-64 Win32
  syscall whitelist), reads CPUID leaf 1 for processor family/model/stepping,
  and reports AMD64 architecture 9, 4096-byte pages, minimum application address
  `0x10000`, maximum application address `0x7FFFFFFEFFFF`, an active-processor
  mask derived from the CPU count, processor type 8664, and allocation
  granularity `0x10000`. `GetNativeSystemInfo` shares the implementation. The
  Win32 smoke checks the structure layout, architecture/reserved bits, page
  size, address range, CPU-count/mask consistency, processor type, granularity,
  processor level, and Native parity, then prints `Win32 system-information API
  bridge PASS`; two complete QEMU runs pass all existing markers plus the new
  marker and M10. This is x86-64-only; there is no WoW64 or AArch64 Win32
  personality, the mask covers at most 64 processors with no processor-group
  API, no logical-processor/cache/NUMA/memory-status APIs are provided, and the
  address range and granularity are fixed x64 constants. A failed CPU-info
  syscall reports zero processors rather than inventing a topology.
- The Win32 user-mode path subset now also exports `GetFullPathNameW`,
  `GetFullPathNameA`, `GetTempPathW`, and `GetTempPathA`. `GetFullPathName`
  reuses the current-directory/relative-path resolver, performs lexical
  normalization, reports the required length on insufficient buffers, and sets
  `lpFilePart`; ANSI variants reuse the wide implementation. `GetTempPath`
  reads `TMP`, `TEMP`, then `USERPROFILE`, guarantees a trailing `/`, and falls
  back to `/ext/`. The Win32 smoke checks relative and absolute path resolution,
  dot segments, file-part pointers, buffer-size queries, ANSI variants, and temp
  path behavior, then prints `Win32 full-path and temp-path API bridge PASS`;
  two full QEMU runs pass all existing markers plus the new marker and M10.
  This uses OS-native `/` separators (including a trailing `/` from
  `GetTempPath`) rather than Windows backslashes; drive/UNC/`\\?\` normalization,
  symlink/network resolution, `GetTempFileName`, long/short path names, and
  volume-specific temp directories are not implemented. Paths remain limited to
  260 wide characters and ANSI inputs remain ASCII-only.
- The Win32 file API subset also exports `GetDiskFreeSpaceExW/A` (exports 125).
  x86-64 Win32 syscall 111 resolves the path, requires it to exist, verifies it
  is under the read root, and converts `vfs_statfs` block counts and block size
  into total/free/available byte counts with saturating multiplication. The
  shim supports relative paths through the common resolver and permits null
  output pointers; ANSI variants reuse the wide implementation. The smoke checks
  nonzero totals, byte-count relationships, relative-path consistency, the ANSI
  variant, null output pointers, and nonexistent-path failure, then prints
  `Win32 disk-space API bridge PASS`; two complete QEMU runs pass all existing
  markers plus the new marker and M10. Only the Ex API is implemented: legacy
  `GetDiskFreeSpace`, volume labels/serial numbers, quotas, cluster-size detail,
  per-user availability, and network/remote filesystem validation remain
  absent; available and free currently use the same VFS free-block count.
- The Win32 user-mode subset now exports 25 additional kernel32 primitives:
  32/64-bit `InterlockedIncrement`/`InterlockedDecrement`/`InterlockedExchange`/
  `InterlockedExchangeAdd`/`InterlockedCompareExchange`, the pointer variants
  `InterlockedExchangePointer`/`InterlockedCompareExchangePointer`,
  `lstrlenA/W`, `lstrcpyA/W`, `lstrcatA/W`, `lstrcmpA/W`, `lstrcmpiA/W`,
  `GetTickCount`, `AreFileApisANSI`, and `IsDebuggerPresent`. The interlocked
  helpers use guest CPU atomic instructions; the string helpers use
  NUL-terminated ANSI/UTF-16 scans with ASCII-only case folding. They are
  implemented in the guest `kernel32.dll` without new kernel syscalls. The boot
  Win32 smoke exercises them without changing the existing `0x7FFFFFF` result
  mask and prints `Win32 atomic and string API bridge PASS`. A full x86-64 QEMU
  boot with the rebuilt DLL and smoke executable reaches M10 with all prior Win32
  PASS lines, no result mismatch, and no panic. Evidence:
  `build/win32-api-qemu/serial-win32-api.log` and
  `build/win32-api-qemu/run-win32-api.log`. This remains a bounded kernel32
  subset, not a full CRT, a general code-page layer, or arbitrary `.exe`
  compatibility.
- The Win32 user-mode subset now implements `MultiByteToWideChar` and
  `WideCharToMultiByte` for `CP_UTF8` and a 7-bit ASCII `CP_ACP` subset. The
  implementation handles null-terminated and explicit-length inputs, length
  queries, buffer-size failures, UTF-8 2/3/4-byte sequences, surrogate pairs,
  invalid-input flags, and ANSI default-character reporting. It does not
  implement best-fit mapping, precomposition/decomposition, or other code pages.
  The boot Win32 smoke checks these conversions and prints `Win32 UTF-8/ANSI
  conversion API bridge PASS`; a full x86-64 QEMU boot with the rebuilt DLL and
  smoke executable reaches M10 with all prior markers and no result mismatch or
  panic. Evidence: `build/win32-api-qemu/serial-win32-api.log` and
  `build/win32-api-qemu/run-win32-api.log`. This is a bounded conversion subset,
  not general code-page or arbitrary `.exe` support.
- The Win32 user-mode subset now implements eight critical-section APIs:
  `InitializeCriticalSection`, `InitializeCriticalSectionAndSpinCount`,
  `InitializeCriticalSectionEx`, `SetCriticalSectionSpinCount`,
  `EnterCriticalSection`, `TryEnterCriticalSection`, `LeaveCriticalSection`, and
  `DeleteCriticalSection`. They use a 40-byte x64 opaque object, guest atomics,
  recursion tracking, and thread IDs; spin counts are stored but not used for
  scheduling, and contention waits via `Sleep(0)` instead of Windows kernel
  critical-section internals. The smoke checks initialization return values,
  spin-count get/set returns, recursive TryEnter while held, reacquisition after
  release, and delete/reinitialize paths, then prints `Win32 critical-section API
  bridge PASS`. Multi-thread contention is untested because Win32 thread creation
  is not implemented. The full x86-64 QEMU boot reaches M10 with all prior
  markers and no result mismatch or panic. Evidence:
  `build/win32-api-qemu/serial-win32-api.log` and
  `build/win32-api-qemu/run-win32-api.log`. This is not complete Win32
  synchronization or threading support.
- The Win32 user-mode subset adds `TlsAlloc`, `TlsFree`, `TlsGetValue`,
  `TlsSetValue`, and `SetUnhandledExceptionFilter`. TLS is a process-wide 64-slot
  table with NULL initial values; invalid or freed slots fail with
  `ERROR_INVALID_PARAMETER`, exhaustion returns `TLS_OUT_OF_INDEXES` with
  `ERROR_NO_MORE_ITEMS`, and successful `TlsGetValue` clears last error to
  `ERROR_SUCCESS`. The exception-filter API only stores and returns the previous
  pointer; no Win32 exception dispatch exists. The smoke tests slot allocation,
  set/get/clear/free, invalid-slot errors, full slot exhaustion, successful
  `TlsGetValue` last-error clearing, and filter pointer save/restore, then prints
  `Win32 TLS and exception-filter API bridge PASS`.
  Per-thread TLS isolation, thread attach/detach TLS callbacks, and real SEH
  filtering remain unsupported because Win32 thread creation and exception
  dispatch are not implemented; separate PE process-attach TLS callbacks are
  handled in the UCRT boot path described below. The full x86-64 QEMU boot reaches M10 with all prior markers and no
  result mismatch or panic. Evidence:
  `build/win32-api-qemu/serial-win32-api.log` and
  `build/win32-api-qemu/run-win32-api.log`. This is a bounded single-thread
  process-level TLS/exception-filter shim, not a complete CRT or SEH layer.
- The Win32 user-mode subset now implements `VirtualProtect` and `VirtualQuery`
  on real x86-64 page tables through kernel Win32 syscalls 106 and 107.
  `VirtualQuery` returns the full 48-byte AMD64 `MEMORY_BASIC_INFORMATION`.
  `VirtualProtect` rounds the address and length to pages and supports
  `PAGE_NOACCESS`, `PAGE_READONLY`, `PAGE_READWRITE`, `PAGE_EXECUTE_READ`, and
  `PAGE_EXECUTE_READWRITE`. Execute-only, write-copy, and guard/cache modifiers
  are rejected with `ERROR_INVALID_PARAMETER`; unmapped ranges fail with
  `ERROR_NOACCESS`. `PAGE_EXECUTE_READWRITE` is permitted for Windows
  compatibility as a bounded exception to the default W^X image policy; normal
  PE section loading still rejects W+X sections. Queries report
  `MEM_COMMIT`/`MEM_FREE` and use `MEM_PRIVATE` for mapped regions;
  AllocationBase and AllocationProtect are approximated by the current
  page-table region, free ranges are page-table bounded rather than 64 KiB
  aligned, and `VirtualQuery` requires a full 48-byte buffer. The smoke checks
  RW/RX/free queries, protection round trips, old-protect values, unaligned
  rounding, and invalid arguments, then prints `Win32 VirtualProtect/VirtualQuery
  API bridge PASS`. The full x86-64 QEMU boot with the rebuilt isolated kernel
  reaches M10 with all prior markers and no result mismatch or panic. Evidence:
  `build/win32-api-qemu/serial-win32-api.log` and
  `build/win32-api-qemu/run-win32-api.log`. The implementation is x86-64 Win32
  only and does not add `MEM_IMAGE`/`MEM_MAPPED` classification.
- The Win32 user-mode subset adds `VirtualAlloc` and `VirtualFree` through
  x86-64 Win32 syscalls 108 and 109. `VirtualAlloc` supports only a combined
  `MEM_RESERVE|MEM_COMMIT` allocation of at most 128 MiB, chooses a free
  64 KiB-aligned range from 4 GiB upward, honors a free non-null address hint,
  and uses zero-filled contiguous owned pages with the same protection set as
  `VirtualProtect`. kernel32 tracks at most 128 active allocations per process
  and records their page-rounded sizes; `VirtualFree` supports only a full
  `MEM_RELEASE` with a zero size, and rejects reserve-only, commit-only,
  decommit, partial release, `MEM_TOP_DOWN`, and oversized requests. The smoke
  checks zero fill, alignment, VirtualQuery/VirtualProtect interop, hint reuse
  and conflict, invalid arguments/protections/sizes/free types, and PAGE_NOACCESS
  allocation and release, then prints `Win32 VirtualAlloc/VirtualFree API bridge
  PASS`. Two consecutive x86-64 QEMU boots with rebuilt isolated kernels reach
  M10 with all prior markers and no result mismatch or panic. Evidence:
  `build/win32-api-qemu/serial-win32-api.log`, `build/win32-api-qemu/run-win32-api.log`,
  and `build/win32-api-qemu/run-win32-api-valloc-second.log`. This remains a
  bounded x86-64 Win32 allocation subset, not complete Windows virtual-memory
  management or CRT support.
- The Win32 user-mode subset now includes a bounded UCRT layer. `ucrtbase.dll`
  exports 185 functions: the 38 functions imported by the work-order hello, plus
  `fflush`, `setvbuf`, `_initterm_e`, `_configthreadlocale`, the common
  memory/string/puts routines `memmove`, `memset`, `memcmp`, `memchr`, `strcmp`,
  `strcpy`, `strncpy`, `strcat`, `strncat`, `strchr`, `strrchr`, `strstr`,
  `strnlen`, and `puts`, the in-memory formatter `__stdio_common_vsprintf`, the
  wide-buffer formatters `__stdio_common_vswprintf`, `swprintf`, `vswprintf`,
  `_snwprintf`, `_vsnwprintf`, the wide-stream functions `__stdio_common_vfwprintf`,
  `wprintf`, `vwprintf`, `fwprintf`, `vfwprintf`, the public narrow formatters
  `printf`, `vprintf`, `fprintf`, `vfprintf`, `sprintf`, `vsprintf`, `snprintf`,
  `vsnprintf`, the output helpers `fputwc`, `fputws`, `putchar`, `putwc`,
  `putwchar`, the input helpers `fgetwc`, `fgetws`, `getc`, `getchar`, `getwc`,
  `getwchar`, the string/tool helpers `strspn`, `strcspn`, `strpbrk`, `strtok`,
  `strerror`, `perror`, `fgetpos`, `fsetpos`, `remove`, `rename`, `getenv`,
  `setlocale`, `_time64`, `time`, `clock`, `_difftime64`, `_gmtime64`,
  `_localtime64`, `_mktime64`, `difftime`, `gmtime`, `localtime`, `mktime`,
  `asctime`, `_ctime64`, `ctime`, `strftime`, `realloc`, `rand`, `srand`,
  `_strdup`, `strdup`, and the file-stream functions `fopen`, `fclose`, `fputs`, `fgets`, `fread`, `fgetc`,
  `fputc`, `feof`, `ferror`, `fseek`, `ftell`, `rewind`, `clearerr`, `qsort`,
  `bsearch`, `atoi`, `atol`, `atoll`, `strtol`, `strtoul`, `strtoll`, `strtoull`,
  `strtod`, `strtof`, `atof`, `_errno`, `_get_errno`, and `_set_errno`, plus the
  wide-character routines `_wcsicmp`, `_wcsnicmp`, `wcscat`, `wcschr`, `wcscmp`,
  `wcscpy`, `wcscspn`, `wcslen`, `wcsncat`, `wcsncmp`, `wcsncpy`, `wcsnlen`,
  `wcsrchr`, `wcsspn`, `wcsstr`, `wmemchr`, `wmemcmp`, `wmemcpy`, `wmemmove`, and
  `wmemset`, the wide numeric conversions `wcstod`, `wcstof`, `wcstol`,
  `wcstoll`, `wcstoul`, `wcstoull`, the minimal locale helpers
  `___lc_codepage_func` and `___mb_cur_max_func`, and the wide helpers
  `_wtof`, `_wtoi`, `_wtoi64`, `_wtol`, `_wcsdup`, `wcsdup`, `_wcslwr`,
  `_wcsupr`, `mbtowc`, `mbstowcs`, `wctomb`, and `wcstombs`. Eleven
  `api-ms-win-crt-*` DLLs redirect their exports to `ucrtbase.dll`; memory/string routines are
  forwarded by both private and string API-set DLLs to accommodate import-lib
  mapping differences, and the runtime API-set forwards the errno accessors. The new
  host scripts `scripts/build-windows-ucrtbase-dlls.ps1` and
  `scripts/build-windows-ucrt-hello.ps1` build the DLLs and a real UCRT CUI hello
  from `tests/windows_ucrt_hello.c` with the MSYS2 clang64 toolchain; the hello
  is built with `-fno-builtin` so its calls resolve to the guest UCRT. The guest
  PE loader's boot-module whitelist now recognizes `ucrtbase.dll` and the
  API-set DLLs, and `windows_pe_ucrt_selftest` loads and runs a hello when the
  image provides `windows:ucrt-hello`; the test hello imports twelve API-set
  DLLs plus `KERNEL32.dll`, so 15 modules are mapped. The expanded test checks
  `puts`, `fwrite`, calloc zeroing, the memory/string routines,
  `snprintf`/`sprintf` formatting (including truncation, return values, and
  floating-point f/F/e/E/g/G cases),
  a `_Thread_local` variable (initial 40, updated to 42) through noinline reads
  and writes, a custom process-attach TLS callback that must set a flag
  before `main`, and file-stream I/O under `/ext` (write, append, reopen, read,
  and seek/position/error-flag handling using
  fopen/fclose/fputs/fgets/fread/fgetc/fputc/fprintf/fwrite/fseek/ftell/rewind/
  clearerr and feof/ferror); the program prints `ucrt features: puts`,
  `ucrt features: fwrite`, `ucrt features: wide strings`, `ucrt features: snprintf`, `ucrt features: wide format`, `ucrt features: wide stream`, `ucrt features: output helpers`, `ucrt features: wide input`, `ucrt features: utility`, `ucrt features: tls`,
  `ucrt features: tls callback`, `ucrt features: file io`,
  `ucrt features: file seek`, `ucrt features: qsort`, `ucrt features: float`,
  `ucrt features: convert`, `ucrt features: errno`, `ucrt features: strtod`,
  and `ucrt features: PASS` (only when every check passes). The test also sorts
  integers and 16-byte records with qsort and searches them with bsearch, checks
  integer conversion (atoi/atol/atoll/strtol/strtoul/strtoll/strtoull) including
  base detection, endptr, and overflow saturation, validates the errno
  accessors, fopen missing-file/invalid-mode errors, and strto* overflow/
  invalid-base errno, and round-trips decimal strtod/strtof/atof values and
  inf/nan, overflow, and underflow cases through snprintf. For this test the UCRT startup path parses each
  mapped module's PE TLS directory, allocates zero-initialized TLS blocks and a
  64-entry TLS pointer array, copies the raw TLS data, writes each module's
  `AddressOfIndex`, sets the TEB `thread_local_storage` pointer, and collects
  the module `AddressOfCallbacks` entries. The startup thunk invokes those
  callbacks with process-attach arguments after DLL entry points and before the
  executable entry. File streams use kernel32
  CreateFileA/ReadFile/CloseHandle/SetFilePointerEx; the UCRT self-test process
  is granted read/write scope on `/ext`. fopen supports r/w/a with +/-/b/t mode
  modifiers, w truncates, and a/a+ seek to end. QEMU logs
  `Windows UCRT hello loaded 15 modules`,
  `Windows UCRT hello TLS modules 1`, `Windows UCRT hello TLS callbacks 3`,
  `hello from ucrt: argc=1 argv0=hello.exe`, and
  `Windows UCRT hello process completed`; all existing Win32/PE/msvcrt markers
  and M10 still pass with no mismatch or panic. Evidence:
  `build/win32-api-qemu/serial-win32-api.log`,
  `build/win32-api-qemu/run-win32-api-ucrt-strtod.log`,
  `build/win32-api-qemu/run-win32-api-ucrt-strtod-second.log`,
  `build/ucrtbase-build-round43.log`, and
  `build/ucrtbase-hello-build-round43.log`. The later wide-character addition
  exported 20 wide string/memory functions (105 exports at that checkpoint). Two full-image
  QEMU boots with locally staged UCRT modules and the current kernel produced
  `ucrt features: wide strings`, `ucrt features: PASS`, and `Windows UCRT hello
  process completed`; the 15 directly imported wide string functions were
  executed, while the clang64 headers lowered the wmem calls so those five
  exports are covered by the build script's export/forwarding checks. Evidence:
  `build/win32-ucrt-wide/run-ucrt-wide-pass1.log`,
  `build/win32-ucrt-wide/run-ucrt-wide-pass2.log`,
  `build/win32-ucrt-wide/serial-ucrt-wide-pass1.log`,
  `build/win32-ucrt-wide/serial-ucrt-wide-pass2.log`, and build logs
  `build/ucrtbase-wide-build-round65.log` and
  `build/ucrtbase-wide-hello-build-round65.log`. The wide-numeric addition exports
  the six conversions plus `___lc_codepage_func` and `___mb_cur_max_func` (113
  exports at that checkpoint); convert and locale API-set forwarders were extended
  accordingly. The real UCRT hello's conversion paths import the wide numeric
  symbols and the two locale helpers; the shim maps wide text to a same-position
  ASCII buffer, delegates to the existing narrow parsers, and maps `endptr`
  back, preserving narrow whitespace/sign/base/overflow/errno behavior. The
  program prints `ucrt features: wide numeric` after verifying 32/64-bit signed
  and unsigned, base-0 octal/hex, double/float, endptr, and non-ASCII-stop
  cases. Two full-image QEMU boots produced `ucrt features: wide strings`,
  `ucrt features: wide numeric`, `ucrt features: PASS`, and `Windows UCRT hello
  process completed` with M10 and no failure marker. Evidence:
  `build/win32-ucrt-wide-numbers/run-ucrt-numbers-pass1.log`,
  `build/win32-ucrt-wide-numbers/run-ucrt-numbers-pass2.log`,
  `build/win32-ucrt-wide-numbers/serial-ucrt-numbers-pass1.log`,
  `build/win32-ucrt-wide-numbers/serial-ucrt-numbers-pass2.log`,
  `build/windows-ucrtbase-numbers-build.log`, and
  `build/win32-ucrt-wide-numbers-hello-build.log`. Limits: ASCII-only
  conversion, no locale-specific digits or grouping; allocation via malloc;
  no `wcstold`, wide argv/environment or full locale (wide stream output is
  described below); the two
  locale helpers return only constants 0 and 1. The later wide-helper addition
  exports `_wtoi`, `_wtoi64`, `_wtol`, `_wtof`, `_wcsdup`, `wcsdup`, `_wcslwr`
  and `_wcsupr` (121 exports at that checkpoint). A subsequent multibyte
  addition exports `mbtowc`, `mbstowcs`, `wctomb` and `wcstombs` (125
  exports total), forwarded by the convert API-set; the real hello imports all
  four and prints `ucrt features: multibyte` after covering ASCII, NUL,
  length-query, limit and EILSEQ/errno paths. Convert and string API-set forwarders and
  the hello import mapping cover the new symbols; the real UCRT hello validates
  them and prints `ucrt features: wide helpers`, with two full-image QEMU boots
  passing (`build/win32-ucrt-wide-helpers/run-ucrt-helpers-pass1.log`,
  `pass2.log`, and corresponding serial-pass1/2 logs). `_wto*` uses the
  existing parsers and is base-10 only; `_wcslwr`/`_wcsupr` are ASCII-only;
  `_wcsdup`/`wcsdup` use the UCRT malloc. The
  implementation is single-threaded
  and bounded: narrow printf and the in-memory `__stdio_common_vsprintf` share a
  bounded formatter. Float f/F/e/E/g/G formatting is implemented for double with
  width, precision, and flags, but %a/%A and %Lf/long double are not;
  float precision is capped at 128 and %f values outside |x| < 2^64 print
  <float>. The real hello reaches the low-level formatter entries through
  clang64 headers; public narrow stdio wrappers and wide stream output are
  described below. Wide argv/environment and locale/timezone are
  placeholders, and SEH, dynamic DLL loading, and real thread support remain
  absent. File streams are unbuffered; error paths set the process-global errno,
  while separate text/binary behavior is absent. fseek/ftell/rewind/clearerr are implemented over
  SetFilePointerEx, but fgetpos/fsetpos are absent, ftell is limited to the
  Windows 32-bit long range, and full update-stream semantics are not
  implemented. Paths use the current OS VFS namespace rather than Windows
  drive letters. The qsort implementation is an in-place iterative heapsort and
  is not stable; bsearch assumes a sorted array; qsort_s and bsearch_s are not
  implemented, and comparators cannot rely on SEH or exception unwinding.
  Integer conversion functions saturate and set errno to ERANGE on overflow and
  EINVAL on invalid base, and atoi narrows strtol's result to int.
  strtod/strtof/atof are implemented with bounded decimal parsing (19 significant
  digits and a power table), including inf/infinity/nan and endptr, but without
  hexadecimal floats, locale decimal points, or guaranteed correct rounding;
  wide conversions are not implemented. errno is process-global rather
  than per-thread, is set only on selected failure paths, uses a limited
  Win32-error mapping that defaults to EIO, and has no _doserrno counterpart.
  Static TLS data/index and process-attach TLS callbacks are prepared
  only by the UCRT self-test startup path (per-module raw+zero data is capped
  at 64 KiB, total TLS pages at 256, TLS indices at 64, and the callback list
  at 32 entries whose callbacks must lie inside the module image); other
  Windows launch paths do not pass callbacks. The callback list is flat and
  invoked after DLL entry points and before the executable entry, so exact
  per-DLL ordering, thread attach/detach reasons, LoadConfig/CFG, per-thread
  TLS isolation, and dynamic TLS are not implemented. The tested
  binary was built with clang64, not the work-order's original MinGW GCC hello,
  and these modules are staged only in a dedicated test image, not yet the default
  full build.
- The UCRT now exports the buffer-based wide formatters `swprintf`,
  `vswprintf`, `_snwprintf`, `_vsnwprintf` and `__stdio_common_vswprintf`
  (130 exports at that round; the wide-stream, public-stdio and output-helper
  output-helper, wide-input and string-tool additions below bring the total to
  185); the
  stdio API-set forwards all five. `ucrt_writer_t` gains
  a 16-bit wide-buffer mode and `ucrt_writer_write_wide`, while a separate
  `ucrt_wide_format` parses wide format strings and reuses the existing
  integer/float/string helpers. In the wide functions, `%s` and `%c` read wide
  arguments and `%S`/`%C` read narrow arguments per MSVC UCRT semantics; `%ls`
  and `%hs` are wide and narrow respectively. Width, precision, flags, integer,
  pointer, floating-point, string/character conversions and `%n` are supported
  (the latter implemented but untested); `%a`/`%A` remain placeholders. The
  writer reserves a NUL slot; on truncation it writes count-1 wide units and
  returns the required wide-character count, a behavior currently shared by
  `swprintf` and `_snwprintf`. The real hello's `ucrt_wide_format_check` covers
  `%s/%S/%c/%C`, integer/hex, width, `vswprintf`, `_snwprintf` and `_vsnwprintf`,
  imports `__stdio_common_vswprintf` from the stdio API-set, and prints
  `ucrt features: wide format`. Two full QEMU runs passed the new marker, all
  prior UCRT markers, M9/M10 and no failure marker or panic. Evidence:
  `build/ucrt-wide-format/run-ucrt-wide-format-pass1.log` and pass2.log,
  serial-ucrt-wide-format-pass1.log and pass2.log, build-evidence.txt,
  `build/ucrt-wide-format-build.log`, and
  `build/ucrt-wide-format-hello-build.log`. Limits: for this buffer formatter,
  wide stream output was added separately below; no `_swprintf` alias; narrow string
  arguments are widened byte-by-byte without MBCS/UTF-8 conversion; no locale,
  wide `%Lf` or correct rounding; `%a`/`%A` are placeholders; truncation semantics
  may differ from MSVC; low-level options/locale are ignored; the UCRT remains a
  dedicated test-image staging layer; AArch64 Win32/UCRT is not built.
- The UCRT wide-stream path now implements `__stdio_common_vfwprintf` and
  exports the public wrappers `wprintf`, `vwprintf`, `fwprintf` and
  `vfwprintf` (134 exports at that round; the public-stdio and output-helper
  output-helper, wide-input and string-tool additions below bring the total to
  185); the
  stdio API-set forwards all four public
  wrappers and already forwarded the low-level entry. `ucrt_writer_t` adds a
  wide stream mode (`wide_mode=2`) with `ucrt_writer_init_wide_stream`: narrow
  helper bytes go directly to the existing stream writer, while wide code
  units are written as ASCII when below 0x80 and as `?` otherwise, reusing the
  existing chunked `WriteFile` and error handling. `ucrt_wide_format` drives
  this mode. The real hello's `ucrt_wide_stream_check` calls `wprintf`,
  `fwprintf`, `vwprintf` and `vfwprintf`, prints
  `wide stream wprintf=42 ok`, `wide stream fwprintf=7`,
  `wide stream vwprintf=11` and `wide stream vfwprintf=13`, then prints
  `ucrt features: wide stream`. The hello imports
  `__stdio_common_vfwprintf` from the stdio API-set; the four public wrappers
  are covered by exports/API-set validation. Two full QEMU runs passed the new
  marker, the wide-format and prior UCRT markers, M9/M10, and no failure marker
  or panic. Evidence: `build/ucrt-wide-stream/run-ucrt-wide-stream-pass1.log`
  and pass2.log, serial-ucrt-wide-stream-pass1.log and pass2.log,
  build-evidence.txt, `build/ucrt-wide-stream-build.log`, and
  `build/ucrt-wide-stream-hello-build.log`. Limits: wide stream output is
  ASCII-only; non-ASCII wide units become `?` with no MBCS/UTF-8 conversion; no
  `fputws`/`putwchar`, wide input/`wscanf`, or wide argv/environment; public
  narrow stdio wrappers are described below and the real hello only imports
  low-level formatting entries; no `_swprintf` alias; wide-format truncation,
  `%a`/`%A`, locale and correct-rounding limits remain; UCRT remains dedicated
  test-image staging; AArch64 Win32/UCRT is not built.
- The UCRT now exports public narrow formatting wrappers `printf`, `vprintf`,
  `fprintf`, `vfprintf`, `sprintf`, `vsprintf`, `snprintf` and `vsnprintf`
  (142 exports at that round; the output-helper addition below brings the
  total to 185 after the output-helper, wide-input and string-tool additions
  below); the
  stdio API-set forwards all eight. Each wrapper
  delegates to the existing `__stdio_common_vfprintf` or
  `__stdio_common_vsprintf`: `printf`/`vprintf` use the stdout stream from
  `__acrt_iob_func(1)`, `fprintf`/`vfprintf` use the caller stream,
  `sprintf`/`vsprintf` use a `SIZE_MAX` capacity and the snprintf pair passes
  the caller capacity. A host link-only probe explicitly dllimports all eight
  and links against the generated stdio API-set import library; its import
  table lists all eight under `api-ms-win-crt-stdio-l1-1-0.dll`. The real hello
  still imports the low-level formatter entries through clang64 headers. Two
  full QEMU regression runs passed the wide-format/wide-stream and prior UCRT
  markers, M9/M10, and no failure marker or panic. Evidence:
  `build/ucrt-public-stdio/run-ucrt-public-stdio-pass1.log` and pass2.log,
  serial-ucrt-public-stdio-pass1.log and pass2.log, build-evidence.txt,
  `build/ucrt-public-stdio/public_stdio_import_probe.exe`,
  `build/ucrt-public-stdio-build.log`, and
  `build/ucrt-public-stdio-hello-build.log`. Limits: the QEMU path does not
  directly execute these eight public wrappers; the link probe validates
  import resolution and the build validates exports/forwarders; `sprintf` and
  `vsprintf` use `SIZE_MAX` without overflow checking; no `_snprintf`/
  `_vsnprintf`, `scanf` family or other public stdio names;
  existing formatting and locale limits remain; UCRT remains dedicated
  test-image staging; AArch64 Win32/UCRT is not built.
- The UCRT now exports the output helpers `fputwc`, `fputws`, `putchar`,
  `putwc` and `putwchar` (147 exports at that round; the wide-input addition
  below brings the total to 185); the stdio API-set forwards all five. `putchar` calls the existing `fputc` on stdout. `fputwc`, `putwc` and
  `putwchar` use the wide stream writer for one code unit, mapping non-ASCII
  units to `?`; `fputws` iterates a NUL-terminated wide string and writes it
  through the same wide stream. Errors return `WEOF` (`0xFFFF`). The real
  hello's `ucrt_output_helper_check` outputs `A`, `wide fputws line`, `Z`, `Y`
  and `X`, then prints `ucrt features: output helpers`; the hello imports
  `fputc`, `fputwc`, `fputws` and `putchar`, while `putwc`/`putwchar` do not
  form separate imports under the current clang64 headers and are covered by
  exports/API-set validation. Two full QEMU runs passed the new marker, the
  wide-stream and prior UCRT markers, M9/M10, and no failure marker or panic.
  Evidence: `build/ucrt-output-helpers/run-ucrt-output-helpers-pass1.log` and
  pass2.log, serial-ucrt-output-helpers-pass1.log and pass2.log,
  build-evidence.txt, `build/ucrt-output-helpers-build.log`, and
  `build/ucrt-output-helpers-hello-build.log`. Limits: wide-character output is
  ASCII-only and maps other units to `?`; wide input is described below;
  stream orientation/encoding state or locale is absent; `fputwc`/`putwc`/
  `putwchar` report only `WEOF` on error; `putwc`/`putwchar` lack separate
  runtime imports; no `_putws` alias; UCRT remains test-image staging; AArch64
  Win32/UCRT is not built.
- The UCRT now exports the input helpers `fgetwc`, `fgetws`, `getwc`,
  `getwchar`, `getc` and `getchar` (153 exports at that round; the string/tool
  addition below brings the total to 185); the stdio API-set
  forwards all six. `fgetwc` calls the existing `fgetc`, returns `WEOF` at EOF,
  and sets EILSEQ and returns `WEOF` for bytes above 0x7F. `fgetws` reads
  through `fgetwc` until newline or count-1 wide units and appends a NUL;
  `getwc`/`getwchar` reuse the wide read and `getc`/`getchar` reuse `fgetc` for
  stdin/files. The real hello's `ucrt_wide_input_check` writes
  `/ext/ucrt-wide-input.txt`, verifies two `fgetws` lines plus EOF, rewinds and
  checks `fgetwc`/`getwc`/`getc`/`fgetc`, then prints
  `ucrt features: wide input`; the hello imports `fgetc`, `fgetwc`, `fgetws`
  and `getc`, and the remaining names are covered by exports/API-set
  validation. Two full QEMU runs passed the new marker and prior UCRT/M9/M10
  markers with no failure marker or panic. Evidence:
  `build/ucrt-wide-input/run-ucrt-wide-input-pass1.log` and pass2.log,
  serial-ucrt-wide-input-pass1.log and pass2.log, build-evidence.txt,
  `build/ucrt-wide-input-build.log`, and `build/ucrt-wide-input-hello-build.log`.
  Limits: ASCII C-locale read only; bytes above 0x7F return WEOF/EILSEQ; fgetws
  widens narrow bytes one-for-one; getchar/getwchar depend on stdin and were not
  runtime-tested; no `ungetwc`/`ungetc`, `wscanf`/`fwscanf`, stream
  orientation/encoding state or locale; UCRT remains test-image staging; AArch64
  Win32/UCRT is not built.
- The UCRT now exports string/tool helpers `strspn`, `strcspn`, `strpbrk`,
  `strtok`, `strerror`, `perror`, `fgetpos` and `fsetpos` (185 exports total).
  The string/private API sets forward strspn/strcspn/strpbrk/strtok/strerror;
  stdio forwards perror/fgetpos/fsetpos; the runtime API-set additionally
  forwards perror/strerror to match the current clang64 header's import
  mapping. strtok uses a static cursor and is not reentrant. strerror maps the
  current UCRT errno set to fixed English strings and returns "Unknown error"
  otherwise; perror writes the prefix, message and newline to stderr; fgetpos
  and fsetpos reuse ftell/fseek and inherit the 32-bit long position range.
  The real hello's ucrt_utility_check verifies the string helpers, strerror,
  perror output, fgetpos/fsetpos round-trip and remove/rename file operations,
  then prints `ucrt features: utility`. Two full QEMU runs passed the new marker
  and prior UCRT/M9/M10 markers, with no failure marker or panic. Evidence:
  build/ucrt-filesystem/run-ucrt-filesystem-pass1.log and pass2.log,
  serial-ucrt-filesystem-pass1.log and pass2.log, build-evidence.txt,
  `build/ucrt-filesystem-build.log`, and
  `build/ucrt-filesystem-hello-build.log`. Limits: strtok is
  non-reentrant/non-thread-safe; strerror covers only the current errno set and
  its wording may differ from Microsoft UCRT; perror writes only stderr;
  fgetpos/fsetpos are limited to the 32-bit long range; no
  `_strerror`/`strerror_s` variants; UCRT remains test-image staging; AArch64
  Win32/UCRT is not built.
- The UCRT now builds `api-ms-win-crt-filesystem-l1-1-0` as a twelfth API-set
  forwarding `remove` and `rename` (185 exports total). `remove` tries
  DeleteFileA and then RemoveDirectoryA; `rename` calls MoveFileA; failures map
  GetLastError through the existing errno bridge. The kernel boot whitelist
  recognizes the new API-set module; the current hello imports twelve API
  sets and maps 15 modules including hello/ucrtbase/kernel32. The utility test
  creates a file, renames it, verifies the old path is gone and the new path
  opens, removes the new path and verifies it disappears, printing
  `ucrt features: utility`; two full QEMU boots passed the UCRT markers and
  M9/M10 with no panic or result mismatch. Evidence:
  build/ucrt-filesystem/run-ucrt-filesystem-pass1.log and pass2.log,
  serial-ucrt-filesystem-pass1.log and pass2.log, build-evidence.txt, and
  build/kernel-ucrt-filesystem.log. Limits: remove/rename use ANSI Win32 file
  APIs and the OS VFS namespace; rename does not provide POSIX overwrite
  semantics (MoveFileA fails when the target exists); directory removal covers
  only empty directories; non-ASCII/long paths and permission-error errno were
  not tested; no `_wremove`/`_unlink`/`_rmdir` aliases; UCRT remains
  test-image staging and AArch64 Win32/UCRT is not built.
- The UCRT now exports environment, locale and time helpers `getenv`,
  `setlocale`, `_time64`, `time` and `clock` (185 exports total). The
  environment API-set forwards getenv, locale forwards setlocale, and time
  forwards time/clock/_time64. getenv scans the environment snapshot captured
  at UCRT startup and returns a value pointer or NULL; setlocale accepts
  categories 0-5 and only C/empty locales, returning "C" and NULL for unknown
  locales; _time64/time convert GetSystemTimeAsFileTime to Unix seconds and
  support an optional output pointer; clock truncates GetTickCount64 to long.
  The real hello's ucrt_runtime_check verifies TEMP=/ext, a missing variable,
  locale set/query/rejection, time > 1700000000 and clock >= 0, printing
  `ucrt features: env time locale`; the hello now imports twelve API sets and
  maps 15 modules. Two full QEMU boots passed loaded-15-modules, the new marker,
  prior UCRT markers and M9/M10 with no panic or result mismatch. Evidence:
  build/ucrt-runtime/run-ucrt-runtime-pass1.log and pass2.log,
  serial-ucrt-runtime-pass1.log and pass2.log, build-evidence.txt,
  build/ucrt-runtime-build.log, and build/ucrt-runtime-hello-build.log. Limits:
  UTC/C locale only; getenv reads the startup snapshot and has no
  setenv/putenv/_wgetenv; setlocale has no full/thread locale or POSIX alias;
  no strftime/ctime/asctime/gmtime_s/localtime_s; clock is truncated to 32-bit
  millisecond ticks; UCRT remains test-image staging and AArch64 Win32/UCRT is
  not built.
- The UCRT now exports calendar-time helpers `_gmtime64`, `_localtime64`,
  `_mktime64`, `_difftime64` and the public aliases gmtime, localtime, mktime
  and difftime (185 exports total), all forwarded by the time API-set. The
  implementation converts between Unix seconds and the 9-int MSVC struct tm
  through kernel32 FileTimeToSystemTime/SystemTimeToFileTime; localtime is fixed
  UTC (gmtime); mktime validates field ranges and refills wday/yday/isdst;
  difftime returns a double difference. The hello runtime check verifies epoch
  1700000000 -> 2023-11-14 22:13:20, wday=2/yday=317, mktime round-trip,
  localtime and difftime=10. Two full QEMU boots passed loaded 15 modules, the
  existing UCRT markers, M9/M10 and no panic or result mismatch. Evidence:
  build/ucrt-time/run-ucrt-time-pass1.log and pass2.log,
  serial-ucrt-time-pass1.log and pass2.log, build-evidence.txt,
  build/ucrt-time-build.log, and build/ucrt-time-hello-build.log. Limits: fixed
  UTC with no timezone/DST/leap seconds; gmtime/localtime share a static tm and
  are not thread-safe; mktime accepts only valid ranges and does not normalize
  arbitrary fields; time formatting is described in the next bullet; UCRT
  remains test-image staging and AArch64 Win32/UCRT is not built.
- The UCRT now exports `strftime`, `asctime`, `_ctime64` and `ctime` (185
  exports total), forwarded by the time API-set. strftime implements
  Y/y/m/d/e/H/I/M/S/p/a/A/b/B/j/w/u/z/Z/n/t/c/D/x/F/R/T/X plus %% with fixed
  C/UTC names; unknown specifiers are emitted literally and overflow returns 0.
  asctime/ctime produce `Www Mmm dd hh:mm:ss yyyy\n` in shared static buffers.
  The hello runtime check validates the full format at epoch 1700000000, %c,
  small-buffer failure, asctime and ctime; two full QEMU boots passed loaded 15
  modules, existing UCRT markers, M9/M10 and no panic or result mismatch.
  Evidence: build/ucrt-timefmt/run-ucrt-timefmt-pass1.log and pass2.log,
  serial-ucrt-timefmt-pass1.log and pass2.log, build-evidence.txt,
  build/ucrt-timefmt-build.log, build/ucrt-timefmt-hello-build.log. Limits:
  fixed C/UTC English names, no locale/timezone/DST/leap seconds; no flags,
  width/precision, %s, %U/%V/%W or ISO-week formatting; shared static buffers
  and tm are not thread-safe; no _ctime64_s/asctime_s/strftime_l; UCRT remains
  test-image staging and AArch64 Win32/UCRT is not built.
- The UCRT now exports `realloc` (heap API-set), `rand`/`srand` (utility) and
  `_strdup`/`strdup` (string/private), bringing the total to 185 exports.
  realloc allocates a new block with HeapSize/HeapAlloc/HeapFree and copies
  min(old,new) bytes; realloc(NULL,n) calls malloc and realloc(ptr,0) frees and
  returns NULL. rand is a process-global MSVC-style LCG (default seed 1, srand
  reset, range 0-32767), and _strdup/strdup copy the byte string with malloc.
  The hello utility check validates realloc grow/shrink/zero/NULL, rand range
  and srand repeatability, and strdup/_strdup content; it imports realloc,
  rand, srand and _strdup. Two full QEMU boots passed loaded 15 modules,
  existing utility/PASS UCRT markers, M9/M10 and no panic or result mismatch.
  Evidence: build/ucrt-utility2/run-ucrt-utility2-pass1.log and pass2.log,
  serial-ucrt-utility2-pass1.log and pass2.log, build-evidence.txt,
  build/ucrt-utility2-build.log, build/ucrt-utility2-hello-build.log. Limits:
  realloc always reallocates/copies and does not guarantee in-place growth;
  realloc(ptr,0) errno details differ from MSVC; rand is non-thread-safe and
  non-cryptographic; no _recalloc; _strdup performs raw byte copying without
  encoding conversion; UCRT remains test-image staging and AArch64 Win32/UCRT
  is not built.
- The Win32 file subset now includes `CreateDirectoryW/A` and
  `RemoveDirectoryW/A`, backed by new native Win32 directory syscalls. The
  boot-time PE Win32 smoke process has read/write scope on `/ext`; it verifies
  ANSI and UTF-16 directory creation, directory attributes, removal and the
  deleted-path attribute failure while writes outside `/ext` remain denied.
  Security attributes are ignored, and this remains a bounded file-API slice,
  not general Windows filesystem or CRT compatibility.
- Wine and Proton sources are not vendored or built. The Linux ELF ABI is still
  a limited slice, so it does not yet provide the process, signal, threading,
  filesystem, and POSIX services needed by a broad Wine port.
- DXVK, WineD3D, VKD3D, and VKD3D-Proton are not integrated. Mesa software
  rendering does not provide the Vulkan device/WSI contract needed by DXVK or
  VKD3D-Proton; the real Intel/AMD/NVIDIA GPU paths are not complete.
- FAudio, Wine Mono, and Microsoft's .NET runtime are not packaged. Wine Mono
  serves .NET Framework-era apps through Wine's managed-runtime hooks; modern
  .NET is a separate runtime profile.
- NTFS-3G is not vendored. The repository has no general FUSE kernel ABI or
  FUSE broker to run it safely as a userspace filesystem service.
- `msitools` is not vendored. Its inspection/extraction tools do not themselves
  implement Windows Installer execution; an MSI install still needs a working
  Wine `msiexec` path.
- MinGW-w64 is available as a host development tool and is used by the existing
  driver-source compile flow, but it is not an OS runtime package or a
  reproducible toolchain bundle yet.
- `third_party/windows-driver-reimpl/src/wdf01000/wdf01000.c` contains a partial
  clean-room WDF implementation. It is not a complete KMDF runtime, and there
  is no end-to-end acceptance with a real WDF `.sys` driver.

## Runtime layers

```text
Windows PE application
  -> Wine Win32/NT user-mode compatibility
       -> WineD3D -> OpenGL path (fallback)
       -> DXVK -> Vulkan (D3D 9/10/11)
       -> VKD3D / VKD3D-Proton -> Vulkan (D3D 12)
       -> FAudio, Wine Mono, and selected modern .NET profiles

Windows game package
  -> Proton profile (a curated Wine-based stack with pinned components)

NTFS volume
  -> volume capability -> FUSE broker -> NTFS-3G userspace service

Unmodified Windows .sys
  -> per-driver compatibility guest -> DBT + software sandbox
       -> versioned NT/WDF APIs and narrowly brokered device capabilities
```

Proton, Wine, and their helper libraries should be packaged as coherent,
versioned profiles. Proton already selects coordinated Wine and graphics/audio
components; do not install a second uncoordinated DXVK or WineD3D over that
profile. For an individual app, select WineD3D when using OpenGL, DXVK for
D3D9/10/11 through Vulkan, or VKD3D-Proton for D3D12 through Vulkan. The
upstream Proton repository and its submodules define the selected versions;
record immutable commits and source checksums before creating OS packages.

NTFS-3G belongs to the Linux compatibility/filesystem path, not the Windows
application runtime. It must receive access to one explicitly assigned block
device and mount namespace through the FUSE broker. It must not be given raw
host device access.

MinGW-w64 and `msitools` are tooling/import paths, not substitutes for the
runtime. `msitools` can inspect or unpack installer packages; Wine's Installer
service is required to execute install actions. WDF is a driver ABI/runtime
component and remains isolated from both the regular Linux process ABI and the
host kernel.

## Implementation order

1. Finish Linux userspace prerequisites for Wine: process creation, signals,
   futex behavior, broad `mmap`, Unix sockets, `/proc`-style information,
   shared memory, and loader/runtime filesystem layout.
2. Establish a pinned Wine source profile and build it against the OS Linux
   personality. Start with console/CRT and one simple GUI application; add the
   registry, services, installer, audio, and broader Win32 coverage by measured
   application needs.
3. Complete the native graphics contract: Vulkan loader, WSI, memory/sync
   interfaces, and real GPU drivers. Then build coordinated WineD3D, DXVK, and
   VKD3D profiles. Software-renderer success is not GPU acceleration evidence.
4. Integrate FAudio and Wine Mono as Wine-linked packages. Define separate
   modern .NET runtime profiles and validate framework-dependent versus
   self-contained apps.
5. Implement the kernel FUSE ABI and a capability-gated FUSE broker, then build
   NTFS-3G as a userspace service. Add recovery rules, clean-unmount handling,
   metadata mapping, and read-only fallback for unsafe/dirty volumes.
6. Bundle MinGW-w64 as a reproducible host toolchain. Add `msitools` for MSI
   inspection/extraction, then implement/validate Wine Installer separately.
7. Continue WDF work per framework version in the isolated `.sys` guest. A
   source compile or an API name list is not driver compatibility; acceptance
   requires a real unmodified driver, brokered device I/O, and negative tests
   showing that guest code cannot bypass MMIO, IRQ, DMA, or memory bounds.

The inventory deliberately has no guessed source pins. Each component must get
an immutable upstream commit/tag and checksum before its build recipe is marked
ready. The upstream project pages identify Wine/Proton and their graphics
dependencies, NTFS-3G, msitools, FAudio, Wine Mono, MinGW-w64, and .NET Runtime:
[Wine](https://source.winehq.org/),
[Proton](https://github.com/ValveSoftware/Proton),
[DXVK](https://github.com/ValveSoftware/dxvk),
[NTFS-3G](https://github.com/tuxera/ntfs-3g),
[msitools](https://gitlab.gnome.org/GNOME/msitools),
[FAudio](https://github.com/FNA-XNA/FAudio),
[Wine Mono](https://gitlab.winehq.org/mono/wine-mono),
[MinGW-w64 source](https://www.mingw-w64.org/source/), and
[.NET Runtime](https://github.com/dotnet/runtime).

## Null.sys DBT and Ring 3 runner checkpoint

The local Windows `Null.sys` image now has all 27 imports registered in the
`NT_IO_DEVICE_10_0_26100_9974` profile. The loader resolves `SeExports` as a
synthetic read-only guest data symbol, and the host test loads the image,
seeds its security cookie, runs `DriverEntry`, and observes NTSTATUS success
with the module ACTIVE. The test also verifies the IAT data slot, the SID
table, captured CREATE/CLOSE/READ/WRITE/QUERY_INFORMATION/DriverUnload
callbacks, and that the post-entry device finalization clears
`DO_DEVICE_INITIALIZING`; it then dispatches CREATE and CLOSE requests through
the bounded synchronous IRP service, both completing with NT_SUCCESS, and runs
CREATE→WRITE→READ→QUERY_INFORMATION→CLOSE: WRITE of an 8-byte SystemBuffer
succeeds with Information=8; READ completes with `STATUS_END_OF_FILE`
(`0xC0000011`) and Information=0; class-5 query of 24 bytes succeeds with
Information=24 and reports zero allocation/EOF, one link, and no
delete-pending/directory flags. Invalid READ/WRITE/query buffer, length, and
control-code combinations are rejected; READ/WRITE are SystemBuffer-only at
offset zero and do not model MDL/direct or UserBuffer-only I/O. An x86-64 Ring 3
client manifest (id 65002, with an `endpoint_manifest` grant to Null runner
65001 slot 1 and a grantable memory broker) then connected to the runner
endpoint in a QEMU/OVMF OS test image: the driver manager accepted both
manifests, the client queried one device and completed OPEN (0/0), WRITE (0/0,
Information=8), READ (`STATUS_END_OF_FILE`/`0xC0000011`, Information=0),
QUERY_INFORMATION (0/0, Information=24), and CLOSE (0/0), ending with
`windows driver endpoint IO test: PASS`; the system reached M9/M10. The test
used an existing full test image, a temporarily staged runner, and a client
that is not yet integrated into the default startup/build profile; conflicting
built-in `ahci-dma-test`/`cherryusb-host` manifests were removed. A full source
rebuild was not completed because a Mesa prerequisite is missing locally. The
QEMU path verifies SystemBuffer READ/WRITE at offset zero and class-5
QUERY_INFORMATION only; other read/write semantics, other query classes,
device-control callbacks and unload remain unverified. AArch64-host Null.sys
startup and endpoint I/O are now verified separately.
Evidence: `build/windows-driver-compat-host-round22.log` and
`build/windows-null-qemu/serial-null-io.log`.

AArch64-host execution was verified with an `EM_AARCH64` Null runner whose DBT
guest is the AMD64 `Null.sys` image, plus an AArch64 build of the endpoint I/O
client. The AArch64 driver manager accepted manifests 65001 (Null) and 65002
(win-null-io) and started both driver threads. The Null runner logged the
cookie setup result, `DriverEntry completed; guest isolated`, and `endpoint
request service active`; the client reported device count 1/type 21, OPEN 0/0,
WRITE 0/0 with Information 8, READ `STATUS_END_OF_FILE`/`0xC0000011` with
Information 0, QUERY_INFORMATION class 5 0/0 with Information 24, CLOSE 0/0,
and `windows driver endpoint IO test: PASS`. The same boots passed the PL031
three-cycle driver stop/restart check, M11, and the AArch64 Linux syscall
smokes. The AArch64 software-manifest generator now permits `endpoint_manifest`
for software-only manifests, matching the AArch64 driver manager's existing
manifest endpoint-link support. Evidence:
`build/aarch64-windows-null/serial-io-script-pass1.log`,
`build/aarch64-windows-null/serial-io-script-pass2.log`,
`build/aarch64-windows-null/io-script-run1.log`, and
`build/aarch64-windows-null/io-script-run2.log`. The runner, client and their
manifests are locally staged and staged automatically by
`scripts/test-aarch64-windows-null-qemu.ps1`; two full script runs passed.
AArch64 endpoint I/O remains limited to Null SystemBuffer offset 0 and
QUERY_INFORMATION class 5; PnP, Storport and hardware drivers remain
unverified, and AArch64 `.sys` coverage beyond Null endpoint I/O and the
volume.sys startup check remains unverified.

AArch64-host volume.sys startup was verified separately with a freshly packaged
`EM_AARCH64` volume runner (manifest id 65100). The AArch64 driver manager
accepted `driver:windows-volume`, and the runner logged cookie setup result 1,
`DriverEntry completed; guest isolated`, and `endpoint request service active`;
the same boots passed the PL031 three-cycle test, M11 and AArch64 Linux markers.
`scripts/test-aarch64-windows-volume-qemu.ps1` stages the runner package and
recomputes the Limine hashes; two tracked-script runs passed. Evidence:
`build/aarch64-windows-volume/script-run1.log`, `script-run2.log`,
`serial-script-pass1.log`, `serial-script-pass2.log`, and
`build/windows-volume-runner-current-aarch64/package.log`. Limits: only
startup, DriverEntry and endpoint-active; AArch64 volume PnP START/REMOVE,
non-PnP I/O, endpoint client, orderly stop/restart, Storport and hardware
remain unverified.

## volume.sys software-PnP checkpoint

The local Windows `volume.sys` image imports seven kernel functions; all are now
registered after adding a bounded `IoForwardIrpSynchronously` shim. The host test
loads the image, runs `DriverEntry` to ACTIVE (common callbacks, AddDevice, and
DriverUnload captured), calls AddDevice, and dispatches a software-only
`IRP_MN_START_DEVICE`; the driver forwards it synchronously to the synthetic PDO
and the FDO initialization flag is cleared. The shim reuses the bounded
single-PDO completion model and returns FALSE for other IRPs. To support a
manifest without PCI/MMIO/DMA resources, the runner now creates a synthetic PDO
with empty resource lists; host-side tagged heap allocations for the bus/PDO use
quiescent (HALTED) variants. In the x86-64 QEMU/OVMF image, the driver manager
accepted `manifest:driver:windows-volume` (id 65100), the runner logged
`DriverEntry completed; guest isolated` and `endpoint request service active`,
and the system reached M9/M10. The x86-64 QEMU path now also verifies
manager-requested orderly stop through the Ring 3 driver-control service: a
test client (`kernel/user/windows_driver_stop_test.c`, boot tag
`user:windows-driver-stop-test`) waits for the driver to be RUNNING, sends
`OS_DRIVER_MANAGER_OP_STOP`, the manager requests orderly stop, and the runner
completes restricted PnP REMOVE and `DriverUnload` and exits 0. The same client
then retries `OS_DRIVER_MANAGER_OP_START` until the old runner group is fully
quiesced; the manager reopens the endpoint, logs
`started manifest 65100 (volume)`, and the client observes PRESENT|RUNNING again
while a second `DriverEntry completed; guest isolated` and
`endpoint request service active` pair appears. The test client now repeats this
stop/start lifecycle for three full cycles; the x86-64 QEMU run reaches four
DriverEntry/endpoint-active pairs (initial boot plus three restarts), three
manager-requested orderly stops, three runner exits, and a final client PASS.
volume.sys non-PnP I/O remains
unsupported because its common dispatch forwards to a lower PDO that the bounded
shim does not model; other software PnP drivers,
hardware-driver QEMU regressions, and AArch64-host execution remain unverified.
Evidence:
`build/windows-driver-compat-host-round23.log`,
`build/windows-volume-import-audit.txt`,
`build/windows-volume-qemu/serial-volume.log`,
`build/windows-volume-qemu/serial-volume-stop.log`,
`build/windows-volume-qemu/serial-volume-stop-second.log`,
`build/windows-volume-qemu/serial-volume-restart.log`,
`build/windows-volume-qemu/serial-volume-restart-second.log`,
`build/windows-volume-qemu/run-volume-stop.log`,
`build/windows-volume-qemu/run-volume-stop-second.log`,
`build/windows-volume-qemu/run-volume-restart.log`,
`build/windows-volume-qemu/run-volume-restart-second.log`,
`build/windows-volume-multicycle/serial-volume-multicycle-pass1.log`,
`build/windows-volume-multicycle/serial-volume-multicycle-pass2.log`,
`build/windows-volume-multicycle/run-volume-multicycle-pass1.log`,
`build/windows-volume-multicycle/run-volume-multicycle-pass2.log`,
`build/kernel-round44-driver-stop.log`, and
`build/windows-driver-stop-test-build-multicycle.log`.

## StorAHCI QEMU checkpoint

The original Windows StorAHCI driver initialized against QEMU's AHCI device.
The block endpoint completed READ(16), WRITE(16), and a readback of LBA 4095
on a private 2 MiB image. The persisted 512 bytes matched the test pattern.
This verifies that specific driver, controller and ABI profile; other `.sys`
drivers and physical hardware still need independent validation.

Use `scripts/run-windows-storahci-qemu.ps1 -WriteReadback` for the read/write
profile. The packaging option `--trace-storahci` enables detailed guest traces;
they are disabled by default to keep serial output out of the I/O path.
