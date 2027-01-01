# Winapps app-direct extraction and staging preparation

Status: **host extraction only; no QEMU started, no data volume mounted.** The
running VS Code GUI QEMU owns `/root/windows-blender-data-gpt.img`; staging
scripts are prepared but not run.

## Extracted app trees (host `/root/winapps-apps`)

| App | Source | Tree size | Main executable SHA-256 | Notes |
|---|---|---:|---|---|
| 7-Zip 26.07 portable | official `7z2607-x64.exe` SFX | 5,912,592 B | `7z.exe` `bb01856d...6d99f`; `7zG.exe` `a38609eb...4f6d1` | 107 files; no installer; `7z.exe i` |
| Kimi Code 1.9.0 | NSIS `app-64.7z` | 517,167,879 B | `Kimi Code.exe` `fa8f5486...da2d4` | Electron; app-direct; no installer registry |
| DeepSeek Harness 0.4.0-rc.2 | NSIS `app-64.7z` | 1,180,987,334 B | `DeepSeek Harness.exe` `fb6a8253...f10b0c` | Electron 44.11.5; includes LibreOffice/CUA |
| osu!lazer 2026.1231.0 | Velopack `install.exe` `lib/app` | 310,511,643 B | `lib/app/osu!.exe` `3e27c4f2...b59904` | .NET self-contained; SDL/BASS; may need Velopack/app data |
| Zoom 7.3.0 | `ZoomFull.cab` | 601,418,683 B | `Zoom.exe` `afe9614f...af90dd` | extracted app only; installer services/WebView2/firewall/tasks/registry are missing |
| VS Code 1.151.1 | official Windows x64 portable ZIP, **not** Inno UserSetup | 1,013,099,983 B | `Code.exe` `687df4b5...b6806f` | Inno 6.4 cannot be unpacked by innoextract 1.9; official `update.code.visualstudio.com` ZIP used |

VSCode ZIP SHA-256: `4e6ab3d7468ea9c0aeb743c81a38af44031605be9e410f62d6f830ed5e46d75a`.

Not extracted / app-direct unavailable:

- R0 3.1.39 (Inno 6.3; innoextract 1.9 unsupported)
- Cheat Engine 7.7 (newer Inno; innoextract 1.9 unsupported; kernel-driver
  components remain unsupported)
- Chrome (online updater; use official offline installer)
- ChatGPT/Spotify (Store Installer; no app tree; legal official alternatives
  only)

## Profiles (host-only; not in volume yet)

`winapps-7zip-portable-run` -> `/data/winapps/apps/7zip/7z.exe i`
`winapps-7zip-portable-list` -> `7z.exe l Z:\data\winapps\installers\7z2607-x64.exe`
`winapps-kimi-app-run` -> `/data/winapps/apps/kimi/Kimi Code.exe --version`
`winapps-deepseek-app-run` -> `/data/winapps/apps/deepseek/DeepSeek Harness.exe --version`
`winapps-vscode-app-run` -> `/data/winapps/apps/vscode/Code.exe --version`
`winapps-osu-app-run` -> `/data/winapps/apps/osu/lib/app/osu!.exe --version`
`winapps-zoom-app-run` -> `/data/winapps/apps/zoom/Zoom.exe` (no args; may stay GUI)

All use `WINAPP_ACTION=run`, `PRESTART=none`, no installer. Expected marker:
`WINAPP_RUN PASS` (exit 0); app may stay GUI/open and hit runner timeout, which
is not an install claim. The 7-Zip portable path is explicitly **portable app
compatibility, not original-installer success**.

## Staging script

`scripts/stage-windows-winapps-apps.sh` copies `/root/winapps-apps/{7zip,kimi,
deepseek,osu,vscode,zoom}` to `/data/winapps/apps`, backs up an existing tree,
writes `MANIFEST-APPS.txt`, and refuses a QEMU/loop-owned image. It checks free
space (tree total ~3.63 GiB + 256 MiB headroom). It was not run while QEMU owns
the image.

Commands after QEMU stops:

```bash
scripts/stage-windows-winapps-apps.sh --stage
scripts/stage-windows-winapps-apps.sh --check
scripts/add-windows-blender-diag.sh --image /root/windows-blender-data-gpt.img \
  --diag-launcher build/x86-wine-gl-diag-launcher-v2/wine-gl-launcher-diag.elf \
  --profiles-dir config --active-profile prewarmed-no-winedevice-wgl-blender-background

scripts/select-windows-blender-diag-profile.sh --image /root/windows-blender-data-gpt.img \
  --profile winapps-7zip-portable-run
scripts/run-windows-winapps-qemu.sh --esp build/windows-winapps-diag-esp-v2 \
  --image /root/windows-blender-data-gpt.img --timeout 3600 --display gtk --smp 8 --mem 4096
```

Expected serial:

```text
linux-wine-blender: winapp action=run label=7-Zip portable info exe=/data/winapps/apps/7zip/7z.exe args=i
...
linux-wine-blender: WINAPP_RUN PASS
```

For Electron apps, use their `-app-run` profile; `--version` may or may not
exit in Electron. For osu, Velopack context/app data is not reproduced by the
extracted tree. For Zoom, the extracted app lacks installer-created services
and registration; a runtime test must distinguish "exe starts" from "Zoom
works". VSCode ZIP is an official portable fallback, not the Inno installer.

## Known limits

- No app tree for R0/Cheat Engine/Chrome/Spotify/ChatGPT.
- MSI run `20270101T010450Z` reached `msiexec`/MSI, spawned explorer, and ended
  at the raw-input PC without a marker; treat MSI as not usable for now.
- 7-Zip SFX ShellLink COM retry remains unresolved; portable 7z.exe bypasses
  the installer entirely.
- No QEMU start, no data-volume mount, no input/desktop/VS Code Linux changes,
  no git commit.
