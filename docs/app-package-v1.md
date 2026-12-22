# OS application package v1

This document defines the first reviewable format for OS-native application
packages. It is a design contract. The host packer, structural verifier, fixed
recipe builder, and multi-ISA `build-all` command are implemented; the Hello
sample package has been built for x86-64 and AArch64. Host-side Ed25519
signing and signature verification with an explicitly supplied trusted-key
set are implemented. The in-OS `.osapp.zip` installer, compiler sandbox,
OS-managed publisher/revocation trust store, capability broker, and runtime
signature verifier are not implemented yet. A separate Settings-only
developer sideload accepts a precompiled current-ISA OS-native ELF after local
confirmation. It does not authenticate the publisher, compile source, install
`.osapp.zip`, or provide signing/verification services. The machine-readable manifest schema is
[`config/os-app-package-v1.schema.json`](../config/os-app-package-v1.schema.json).

## Goals and boundary

An `.osapp.zip` file is a distribution and installation input. It is not a
process image and cannot grant its own permissions. Installed code still runs
under a specific execution personality and a versioned user ABI:

| Package/runtime value | Meaning |
|---|---|
| `os-native` | OS-defined application ABI. This is the only runtime admitted by package format v1. |
| `linux-elf` | Linux syscall and runtime personality. Importing or launching ELF files is a separate OS feature. |
| `windows-pe` | Windows PE/Win32 personality. Importing or launching PE files is a separate OS feature. |

Linux ELF and Windows PE can be added as later package runtime types. Their
presence in an OS package will not turn a Linux or Windows ABI into the OS
native ABI. Kernel drivers remain a separate package and authorization
boundary; an application package cannot carry a loadable kernel driver.

LLVM is a system-managed toolchain selected by the OS package service. A
package names a supported toolchain and a fixed build recipe; it does not ship
or execute its own compiler or build script. This avoids running package code
with installer authority and lets the OS pin, update, and audit LLVM once.
Applications may include C17 source and read-only resources. The OS invokes
LLVM inside a no-network, unprivileged build domain for each supported target
ISA. The generated image is cached by input hashes, toolchain build ID, target
triple, OS ABI ID, and dependency versions. LLVM supplies code generation;
the OS ABI and capability checks supply application compatibility and
authority.

`actions` and `dataTypes` are descriptive catalog declarations; they do not
grant filesystem access or general IPC authority. The current OS runtime has
one built-in `open`/`text/plain` path for `/ext/README.TXT`: the Desktop Session
service resolves the declared handler, and App Manager gives it a one-page,
read-only MemoryObject capability. A general file picker, arbitrary file
forwarding, default-handler selection, and runtime `.osapp.zip` installation
are not implemented; the separate developer ELF sideload is described below.

## Archive layout

```text
manifest.json
META-INF/signature.json       # required for trusted distribution installs
src/...                       # source files listed in manifest.files
include/...                   # optional headers listed in manifest.files
assets/...                    # icons, screenshots, translations and other data
```

`manifest.json` is canonical UTF-8 JSON: keys are sorted, separators contain no
extra whitespace, duplicate object keys are forbidden, and the file ends in one
LF byte. V1 manifest numbers are bounded integers; floating-point values and
integer tokens longer than 20 decimal digits are rejected. JSON nesting depth
may not exceed 64 container levels. V1 requires the `org.os.app` format
identifier,
version 1, a reverse-DNS application ID, a semantic version, display metadata,
an `os-native` runtime declaration, a fixed LLVM recipe, a list of target ISAs,
capability requests, and a complete file inventory. The JSON Schema defines
field spelling and types; schema validation does not replace archive
validation. Package projects use an authoring `app.json` with the same
metadata but without `files`; the host packer calculates the inventory and
emits the final `manifest.json`. The authoring `app.json` has the same 4 MiB
limit as the packaged manifest, and the packer checks project member types,
links/reparse points (including Windows junctions), and counts before parsing
it.

The file inventory covers every regular archive member except
`manifest.json` and `META-INF/signature.json`. Entries are sorted by their
UTF-8 path bytes and carry exact uncompressed size and SHA-256. The verifier
rejects missing, extra, repeated, or hash-mismatched members. Build source and
resource paths must refer to inventory entries. Dependencies name application
IDs and version ranges; arbitrary URLs and installer-time network fetches are
not permitted.

## ZIP and path rules

V1 archives are single-disk ZIP files using only `store` or `deflate`. They
must not use encryption, ZIP64, symlink entries, device entries, or explicit
directory entries, and must not set unsupported ZIP general-purpose flags.
The verifier permits only the UTF-8-name and data-descriptor flags, plus the
deflate compression-level hints when using `deflate`. The installer rejects
an archive over 64 MiB compressed,
256 MiB expanded, 4,096 members, a 200:1 per-member expansion ratio, or 240
UTF-8 bytes for any path. `manifest.json` is limited to 4 MiB. Each member's
CRC, declared size, and SHA-256 must match its contents before extraction or
compilation. The verifier streams each member with an output limit equal to its
declared size, checks the actual total expanded bytes, and rejects malformed
deflate streams instead of trusting central-directory sizes alone.

Member paths use `/`, are relative, use Unicode NFC, and contain no empty,
`.` or `..` component, drive prefix, backslash, NUL, or leading slash. Paths
that collide after Unicode case folding, end in a dot/space, contain Windows
reserved device names, or use control and reserved punctuation are rejected so
the same package has one meaning on case-sensitive and case-insensitive
filesystems. The host verifier requires an empty staging root with no symlink
or reparse point (including a Windows junction), and checks each parent
component as it creates payload files. Extraction happens in a private sibling
directory; the verified tree is moved into the requested root only after every
member passes its size, CRC, and hash checks, so a failed archive leaves the
requested root empty. The in-OS installer must keep that staging directory
private, use beneath-root file creation, and
never trust a path merely because the ZIP library accepted it. Installation
becomes visible only after validation, build, capability-policy evaluation,
and atomic staging commit all succeed.

## LLVM build contract

V1 permits only the `c17-executable-v1` recipe. It compiles the manifest's
explicit `sources` with the matching OS sysroot and ABI headers, then links the
OS-owned startup object (`_os_app_start`) and architecture linker template. The
loader supplies a 16-byte-aligned ELF initial stack containing `argc`, the
`argv` pointer vector, its null terminator, `envp`, and the auxiliary vector.
The startup object calls `int main(int argc, char **argv)` and terminates the
complete process thread group when `main` returns, so sibling threads cannot
outlive the application entry point. Its signed 32-bit return value is retained
by the scheduler until App Manager collects it. Scheduler slots are reserved
only for manager-tracked groups, so unrelated process exits cannot evict these
statuses; a terminated group is reported as exited while cross-CPU cleanup
finishes. App Manager exposes a bounded completion query for the most recent
64 completed instances. The preview startup objects
and ABI header live in `kernel/user/os_app_start_*.S` and
`kernel/include/abi/os_app.h`. The built-in Hello example is compiled for both
ISAs, booted as an ELF module, and launched through the native thread ABI. The
The image build scripts package its source as a `.osapp.zip` and use the host
tool's fixed `build` command to generate the target boot ELF. The running
system still boots the ELF directly; the package is not installed by the OS.
The OS has no runtime `.osapp.zip` installer/compiler service. This remains an experimental
ABI, not a stable runtime. The package cannot
supply compiler flags, linker scripts, plugins, environment variables, shell
commands, or post-install hooks. Include directories must be explicit and stay
inside the package. Native output is generated separately for each declared
target (`x86_64` or `aarch64`) and tagged with the declared OS ABI ID.
If a target is not declared or the system toolchain/ABI does not match, install
does not produce a runnable image for that target.

The source package is the portable input. A compiled image is target-specific;
it is not copied to another ISA. An OS ABI change that breaks compatibility
requires a new ABI ID and a rebuild. Cache records include the compiler's
immutable build ID so a same-named but different LLVM binary cannot reuse an
old output.

The x86-64 and AArch64 image scripts now call
[`build-osapp-set.py`](../scripts/build-osapp-set.py). It always builds the
Hello example and discovers additional source projects in
`applications/<project>/app.json`. For the selected ISA, it packages and builds
each compatible project, generates one catalog, records the resulting ELF and
boot-module names, adds each ELF as a hashed Limine module, and provisions a
copy under `/system/apps/<id-suffix>.elf` in the demo ext2 image. These apps
are boot-catalog entries compiled into that image; this is not runtime
installation. The current demo ext2 builder has an 8 MiB image and a 274,432
byte per-file limit, so larger application images fail image assembly.

## Capability requests and trust

`requestedCapabilities` is an explanation of what the application wants, not
an authority grant. Each request names a capability, a bounded scope, and a
user-facing reason. The installer records the request. At launch, the
Permission Broker evaluates it against system policy and user choice, then
issues only the capability objects actually approved. The application ID,
package signature, requested scope, and granted scope are auditable. A package
cannot request raw kernel memory, arbitrary physical I/O, unrestricted DMA,
or a kernel driver through this application manifest.

V1 recognizes only this capability vocabulary; the packer and archive verifier
reject unknown names and scope combinations. `dataType`, when present, is a
lower-case MIME type and is only valid for filesystem requests. These values
describe requests; the package request itself never grants access. The
Permission Broker wires `network.connect`, `network.listen`,
`printer.submit`, and `notifications.send` requests with `system-policy` scope
for Linux ELF entries in the boot catalog. Notification send grants provide a
write-only Desktop Session endpoint and a one-page Memory Broker; the
compositor verifies the immutable App Manager identity, accepts bounded title
and body text, and retains at most eight in-memory history records. These
runtime-specific requests are not available in the
OS-native `.osapp` v1 format; its schema rejects `printer.submit` until the
OS-native ABI exposes a print API. Only the trusted Settings app can change a
grant. App Manager independently checks the catalog declaration before
applying a right at launch; revocation terminates existing instances of that
application. Network rights are applied to Linux socket syscalls. A print
grant supplies a write-only printer-service endpoint and a 4 MiB Memory Broker
quota. USB print-job request handling is implemented in the Ring 3 host
service, though no bundled app exercises it. Grants currently live
in the compositor's two-slot v6 settings journal, keyed by stable app entry
ID, and survive a compositor restart. Records are checksummed and revalidated
against the current catalog; unknown apps, undeclared rights, and malformed
records fail closed. `/ext` is RAM-backed, so grants reset on a full OS reboot.
Other capabilities remain descriptive and are not yet wired to runtime grants.
The built-in Clipboard Example requests `notifications.send` as a sample
application; the boot catalog still has no bundled network or print client.
`.osapp.zip` runtime installation is still unavailable. The distinct local
developer ELF sideload described below cannot request capabilities.

When generating the immutable boot catalog, the build also checks the
target-specific Desktop Session snapshot budget: at most 64 application
records, ABI-bounded UTF-8 strings, and no more than 4 KiB total including
metadata and strings. A manifest can satisfy the general archive schema but
still be rejected for boot-catalog generation if its target's catalog would
exceed this runtime transport limit.

| Capability | Allowed scope | `dataType` |
|---|---|---|
| `filesystem.read`, `filesystem.write` | `user-selected`, `user-owned` | Optional MIME type |
| `clipboard.read`, `clipboard.write` | `user-selected` | Not allowed |
| `notifications.send`, `network.connect`, `network.listen`, `global-shortcuts.register`, `accessibility.observe` | `system-policy` | Not allowed |
| `window.create` | `self` | Not allowed |

Adding a capability or scope requires a reviewed format/schema change. In
particular, the manifest cannot invent a name such as `raw-kernel-memory` or
`unrestricted-dma` and have it silently treated as an understood request.

`META-INF/signature.json` has `format: "org.os.app.signature"`,
`formatVersion: 1`, `algorithm: "ed25519"`, a key ID, and a base64 signature.
It is canonical UTF-8 JSON with exactly those five fields. The key ID is 1..128
ASCII letters, digits, period, underscore, colon, or hyphen. The signature is
the canonical standard-base64 encoding of exactly 64 Ed25519 signature bytes.
The key ID identifies the Ed25519 publisher key selected by the verifier.
The signed message is:

```text
"OSAPP1\0" || SHA256(exact manifest.json bytes) ||
for each inventory record in UTF-8 path-byte order:
    uint16_be(path byte length) || path bytes || uint64_be(size) || SHA256(file bytes)
```

The key ID resolves only through an OS-managed trust store; a package cannot
add a key to that store. OS-bundled applications use the OS image signing
chain. Host verification accepts only public keys explicitly supplied by the
operator; that local host key set is not an OS trust store. A valid host
signature does not install a package or grant capabilities. Until the OS
signature and revocation services exist, unsigned or untrusted packages are
developer inputs only and receive no privileged grants. The manifest's
publisher name is display metadata, never a trust decision.

## Host packaging commands

`scripts/osapp_package.py pack <project-directory> --output <file.osapp.zip>`
reads `app.json` plus files under `src/`, `include/`, and `assets/`, computes
the inventory, and writes an unsigned package with normalized ZIP metadata.
`scripts/osapp_package.py verify <file.osapp.zip>` checks archive limits,
canonical manifest encoding, source paths, inventory completeness, CRCs, sizes,
and SHA-256 values. Unsigned archives are reported as developer inputs. A
signed archive requires a matching explicit host trust key, for example
`--trusted-key org.example=publisher-ed25519.pub.pem`; without the matching
key, verification fails closed. Signing and signed verification use the Python
`cryptography` package and Ed25519 PEM keys. For example:

```sh
python scripts/osapp_package.py sign APP.osapp.zip \
  --private-key publisher-ed25519.pem --key-id org.example \
  --output APP.signed.osapp.zip

python scripts/osapp_package.py verify APP.signed.osapp.zip \
  --trusted-key org.example=publisher-ed25519.pub.pem
```

The signing command accepts an Ed25519 PEM private key, prompts for a
passphrase when the key is encrypted, rejects an already signed input, and
reopens the generated archive to verify its signature before publishing it.
`build` and `build-all` accept the same repeatable `--trusted-key` option when
their input package is signed. The host key set is a caller-provided validation
input; it does not simulate the missing OS-managed publisher trust store.
To build, run:

```sh
python scripts/osapp_package.py build PACKAGE --target-isa x86_64 \
  --clang CLANG --linker LD_LLD --output APP.elf \
  --trusted-key org.example=publisher-ed25519.pub.pem

python scripts/osapp_package.py build-all PACKAGE \
  --clang CLANG --linker LD_LLD --output-dir APP-builds \
  --trusted-key org.example=publisher-ed25519.pub.pem
```

`build` revalidates and stages verified members in a temporary directory, then
uses the selected ISA's OS-owned startup object and linker script with fixed
C17 flags. Compilation receives a staged copy of the public `kernel/include/abi`
SDK plus the package's explicitly listed include directories; private kernel
headers are not on the application include path. `build-all` snapshots the
input ZIP once, builds every target listed in `build.targetISAs` as
`<isa>.elf` in a sibling staging directory and publishes the complete output
directory only after every target succeeds; the destination must not already
exist. The matrix includes `build-record.json`, which binds the exact source
ZIP hash and application ABI/version to each target triple and ELF size/hash;
it also records hashes for the `clang`/`ld.lld` executables and OS-owned ABI,
startup, and linker inputs. It records whether the source package signature
was verified or absent. This record is unsigned provenance metadata, not a
package signature, permission grant, or reproducible-build attestation. The
manifest cannot provide commands or build flags. These host commands compile
developer input; they do not install applications, run the output, isolate
LLVM, or grant capabilities. A signed package is built only after its
signature verifies against a caller-supplied trusted key.

`prepare-sideload PACKAGE.osapp.zip --target-isa x86_64 --clang CLANG
--linker LD_LLD --trusted-key KEY_ID=PUBLIC_KEY_PEM --output APP.osbin` is a
host-side bridge for preparing a signed package for the existing local Settings
sideload. It requires the package signature to verify against an explicit
trusted Ed25519 key, compiles only the selected declared ISA using the fixed
recipe, and writes the same bounded `.osbin` capsule as `sideload-elf`. The
capsule format does not preserve the source package signature or publisher key
identity. The OS therefore still treats it as publisher-unverified local
developer input, requires the user confirmation flow, and grants no optional
package capabilities. This command does not add runtime ZIP installation or
OS-side publisher verification.

`scripts/osapp_package.py sideload-elf APP.elf --id org.example.app
--display-name "Example App" --isa x86_64 --output APP.osbin` wraps an already
compiled ELF in the local Settings capsule. It checks the ELF64 machine type
and preview ABI startup marker, but it does not compile, sign, authenticate a
publisher, or install the image. A developer must copy the resulting file to
`/data/system/sideload.osbin` on a provisioned `/data` volume; Settings reads
only that fixed staging path and requires a review click/Enter followed by a
separate confirmation. The kernel recomputes the ELF SHA-256, validates the
ELF loader for the running ISA, atomically renames the staged directory into
`/data/system/apps/<id>/`, persists a receipt, and dynamically registers it.
The receipt checksum detects accidental corruption; it is unkeyed and is not
publisher authentication or protection against offline edits to the data
volume. The capsule is limited to 16 MiB total, including its fixed header.
Settings can enumerate, launch, and uninstall these entries. Persisted entries
also appear in the read-only Desktop Session catalog and system launchers; launching
them grants no optional capabilities. An x86-64 QEMU three-boot test verifies
installation, launch, restoration, removal, and persistent removal. AArch64
runtime acceptance remains outstanding.
This is a developer sideload, not a general app store. It does not enable `.osapp.zip` installs,
source compilation at runtime, signing issuance, trusted publisher installs,
or multiple ISA execution in one system.

An authoring `app.json` uses the fields shown by the schema except `files`.
The required `build.sources` list names C17 `.c` source members below `src/`;
`build.targetISAs`
selects the machine-specific build outputs. `requestedCapabilities` remains a
request list in both the source manifest and emitted package. A minimal source
project is in [`examples/osapp-hello`](../examples/osapp-hello); it describes
an ABI-preview C entry point. Boot-time ELF launch and host-side `.osapp.zip`
compilation are connected. Projects placed directly under `applications/` are
included in the immutable boot catalog when their target ISA matches. The
separate local ELF sideload has dynamic registration and launch without
app-specific capability grants; `.osapp.zip` installation/compiler integration, publisher trust,
capability approval for installed apps, and package updates are not
implemented.

## Explicit non-goals for v1

V1 does not define a stable OS-native ABI, an `.osapp.zip` installer UI, a permission
prompt flow, a shared-library ABI, package update/rollback, dependency
resolution, a publisher trust store, revocation, or a reproducible-build
attestation service. The format and schema are ready for implementation work;
they are not evidence that those runtime services exist. Host signature
verification is not an OS publisher trust store or installation gate. PE and ELF importing
remain separately versioned runtime personalities, and `.sys` / `.ko`
drivers remain outside this application package.
