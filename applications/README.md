# OS-native application projects

Place each OS-native application source project in its own direct child
directory, for example `applications/my-app/`. Each project must contain an
`app.json` and package members under `src/`, `include/`, or `assets/` according
to [the OS application package v1 specification](../docs/app-package-v1.md).

The x86-64 and AArch64 image build scripts package and compile projects whose
manifest declares the target ISA. They add the resulting ELF to that image's
immutable boot catalog, so the Dock and App Manager can discover and launch it.
This is build-time image inclusion; the OS does not yet install `.osapp.zip`
files at runtime.
