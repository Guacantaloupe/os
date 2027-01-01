param(
    [ValidateRange(512, 4096)][int]$MemoryMiB = 1024,
    [ValidateRange(1, 1200)][int]$WaitSeconds = 240,
    [ValidateRange(0, 120)][int]$PostPassSeconds = 0,
    [string]$BaseEsp = 'esp',
    [string]$KernelImage,
    [string]$CompositorImage,
    [string]$WelcomeImage,
    [string]$InputMethodImage,
    [string]$LinuxSmokeImage,
    [string]$MlibcAppImage,
    [string]$GlibcRuntimeDirectory,
    [string]$WineGuiRuntimeDirectory,
    [string]$DataDisk,
    [ValidatePattern('^[A-Za-z0-9_-]{1,64}$')][string]$StageLabel,
    [switch]$RequireMesa,
    [switch]$RequireDpdkEal,
    [switch]$RequireCherryUsbPosix,
    [switch]$DockOnly,
    [switch]$FileManagerOnly,
    [switch]$FileManagerShortcutTest,
    [switch]$ShowDesktopTest,
    [switch]$TitlebarDoubleClickTest,
    [switch]$WindowsKeyTest,
    [switch]$SettingsShortcutTest,
    [switch]$SettingsModernTest,
    [switch]$InputLanguageTest,
    [switch]$InputMethodCompleteTest,
    [switch]$InputMethodCompleteResumeTest,
    [switch]$SettingsCompactUi,
    [switch]$FileManagerModernTest,
    [switch]$FileManagerCompactUi,
    [switch]$NotificationShortcutTest,
    [switch]$DesktopSession,
    [switch]$SessionLockTest,
    [switch]$SessionLockResumeTest,
    [switch]$SessionPasswordTest,
    [switch]$SessionPasswordResumeTest,
    # Daily lifecycle acceptance. Data disks are prepared by
    # scripts/test-daily-lifecycle-qemu.ps1 (preseeded account/boot state).
    [switch]$DailyLifecycleLoginPowerTest,
    [switch]$DailyLifecycleRecoveryTest,
    [switch]$DailyLifecycleRecoverySignInTest,
    [switch]$DailyLifecycleRestartTest,
    [switch]$DailyLifecycleUpdateFailTest,
    [switch]$ShortcutEditorTest,
    [switch]$ShortcutEditorResumeTest,
    [switch]$LauncherSearchTest,
    [switch]$LauncherGridTest,
    [switch]$LauncherStartMenuTest,
    [switch]$LauncherStartMenuResumeTest,
    [switch]$WindowsStartMenuTest,
    [switch]$StartMenuLegacy,
    [switch]$DesktopContextTest,
    [switch]$FileManagerIconViewTest,
    [switch]$FileMultiSelectTest,
    [switch]$FileManagerSearchTest,
    [switch]$DesktopShellBootTest,
    [switch]$DesktopIconsTest,
    [switch]$DesktopIconsResumeTest,
    [switch]$DesktopIconsRemovedTest,
    [switch]$DesktopFilesTest,
    [switch]$DesktopFilesResumeTest,
    [switch]$DesktopFilesRemovedTest,
    [switch]$DesktopIconFreeTest,
    [switch]$DesktopIconFreeResumeTest,
    [switch]$DesktopFileDndTest,
    [switch]$DesktopFileDndResumeTest,
    [switch]$InstalledCatalogTest,
    [switch]$InstalledCatalogRemoveTest,
    [switch]$InstalledCatalogEmptyTest,
    [switch]$DockPinsTest,
    [switch]$DockPinsResumeTest,
    [switch]$DockPinsEmptyTest,
    [switch]$DockGroupTest,
    [switch]$NativeWindowControlsTest,
    [switch]$WindowSnapTest,
    [switch]$SnapPickerTest,
    [switch]$SplitResizeTest,
    [switch]$WindowSnapSettingsTest,
    [switch]$WindowSnapSettingsResumeTest,
    [switch]$AccentTest,
    [switch]$AccentResumeTest,
    [switch]$DefaultHandlersTest,
    [switch]$DefaultHandlersResumeTest,
    [switch]$FileHistoryTest,
    [switch]$FileTransferTest,
    [switch]$FileClipboardTest,
    [switch]$BmpPreviewTest,
    [switch]$ImageViewerTest,
    [switch]$ZipExtractTest,
    [switch]$DockAutoHideTest,
    [switch]$DockAutoHideResumeTest,
    [switch]$DockAutoHideOffResumeTest,
    [switch]$NotificationPostTest,
    [switch]$NotificationClearTest,
    [switch]$NotificationDismissTest,
    [switch]$NotificationEmptyTest,
    [switch]$AltF4Only,
    [switch]$AltTabOnly,
    [switch]$AltF10Only,
    [switch]$AppLaunchOnly,
    [switch]$TextInputOnly,
    [switch]$PointerSpeedOnly,
    [switch]$WaylandOnly,
    [switch]$WelcomeResizeOnly,
    [switch]$WindowMenuOnly,
    [switch]$KeyboardMoveOnly,
    [switch]$CherryUsbOnly,
    [switch]$CherryUsbHid,
    [switch]$MesaOnly,
    [switch]$SdlOnly,
    [switch]$VirtioGpu,
    [switch]$VirtioGpu3D,
    [switch]$VirtioGpuDrmSmoke,
    [switch]$SkipGpu3DClient,
    [switch]$MesaVirglSmoke,
    [switch]$SimulateGpuHotplug,
    [switch]$VirtioSound,
    [switch]$VirtioInput,
    [ValidateSet('none', 'dsound', 'sdl', 'alsa', 'pa', 'pipewire', 'coreaudio')]
    [string]$AudioBackend = 'none',
    [switch]$VirtioVgaFramebuffer,
    [switch]$ShowDisplay,
    [switch]$StageOnly,
    [switch]$DebugFaultCpu
)
$ErrorActionPreference = 'Stop'
if ($VirtioGpuDrmSmoke -and (-not $VirtioGpu -or -not $VirtioGpu3D)) {
    throw '-VirtioGpuDrmSmoke requires -VirtioGpu and -VirtioGpu3D.'
}
if ($SkipGpu3DClient -and -not $VirtioGpu3D) {
    throw '-SkipGpu3DClient requires -VirtioGpu3D.'
}
if ($MesaVirglSmoke -and
    (-not $MesaOnly -or -not $VirtioGpu -or -not $VirtioGpu3D)) {
    throw '-MesaVirglSmoke requires -MesaOnly, -VirtioGpu and -VirtioGpu3D.'
}
if ($VirtioGpu3D -and -not $PSBoundParameters.ContainsKey('WaitSeconds')) {
    # The 3D client now verifies 40 concurrent resource backings, which takes
    # several minutes after the mandatory GPU driver selftests under TCG.
    $WaitSeconds = 900
}
if ($DesktopSession) {
    $desktopParameters = @('DesktopSession', 'MemoryMiB', 'WaitSeconds', 'PostPassSeconds',
        'BaseEsp', 'KernelImage', 'CompositorImage', 'WelcomeImage', 'InputMethodImage',
        'DataDisk', 'StageLabel', 'ShowDisplay')
    foreach ($parameter in $PSBoundParameters.Keys) {
        if ($parameter -notin $desktopParameters) {
            throw "-DesktopSession cannot be combined with -$parameter."
        }
    }
}
if ($CherryUsbHid -and -not $CherryUsbOnly) {
    throw '-CherryUsbHid requires -CherryUsbOnly.'
}
if ($CherryUsbHid -and ($ShowDisplay -or $VirtioVgaFramebuffer -or $VirtioGpu)) {
    throw '-CherryUsbHid uses its own VGA console for QMP input.'
}
if ($FileManagerShortcutTest -and (-not $FileManagerOnly -or -not $DataDisk)) {
    throw '-FileManagerShortcutTest requires -FileManagerOnly and -DataDisk.'
}
if ($ShowDesktopTest -and (-not $FileManagerOnly -or -not $DataDisk)) {
    throw '-ShowDesktopTest requires -FileManagerOnly and -DataDisk.'
}
if ($TitlebarDoubleClickTest -and (-not $FileManagerOnly -or -not $DataDisk)) {
    throw '-TitlebarDoubleClickTest requires -FileManagerOnly and -DataDisk.'
}
if ($WindowsKeyTest -and (-not $FileManagerOnly -or -not $DataDisk)) {
    throw '-WindowsKeyTest requires -FileManagerOnly and -DataDisk.'
}
if ($SettingsShortcutTest -and (-not $FileManagerOnly -or -not $DataDisk)) {
    throw '-SettingsShortcutTest requires -FileManagerOnly and -DataDisk.'
}
if ($SettingsModernTest -and (-not $FileManagerOnly -or
    -not $DesktopShellBootTest -or -not $DataDisk -or
    $DesktopFilesTest -or $DesktopFilesResumeTest -or $DesktopFilesRemovedTest -or
    $DesktopIconsTest -or $DesktopIconsResumeTest -or $DesktopIconsRemovedTest)) {
    throw '-SettingsModernTest requires -FileManagerOnly, -DesktopShellBootTest, -DataDisk and no desktop file/icon phase.'
}
if ($SettingsModernTest -and $SettingsCompactUi) {
    throw '-SettingsModernTest cannot be combined with -SettingsCompactUi.'
}
if ($InputLanguageTest -and (-not $FileManagerOnly -or
    -not $DesktopShellBootTest -or -not $DataDisk -or
    $SettingsModernTest -or $SettingsCompactUi -or
    $DesktopFilesTest -or $DesktopFilesResumeTest -or $DesktopFilesRemovedTest -or
    $DesktopIconsTest -or $DesktopIconsResumeTest -or $DesktopIconsRemovedTest)) {
    throw '-InputLanguageTest requires -FileManagerOnly, -DesktopShellBootTest and -DataDisk, with no other Settings/desktop-file/icon phase.'
}
if ($InputMethodCompleteTest -and $InputMethodCompleteResumeTest) {
    throw 'Input method complete and resume phases are separate QEMU runs.'
}
if (($InputMethodCompleteTest -or $InputMethodCompleteResumeTest) -and
    (-not $FileManagerOnly -or -not $DesktopShellBootTest -or -not $DataDisk -or
    $SettingsModernTest -or $SettingsCompactUi -or $InputLanguageTest -or
    $DesktopFilesTest -or $DesktopFilesResumeTest -or $DesktopFilesRemovedTest -or
    $DesktopIconsTest -or $DesktopIconsResumeTest -or $DesktopIconsRemovedTest)) {
    throw '-InputMethodCompleteTest/-InputMethodCompleteResumeTest require -FileManagerOnly, -DesktopShellBootTest and -DataDisk, with no other Settings/desktop-file/icon phase.'
}
$legacyFileManagerTestModes = @(
    $FileManagerShortcutTest, $ShowDesktopTest, $TitlebarDoubleClickTest,
    $WindowsKeyTest, $SettingsShortcutTest, $NotificationShortcutTest,
    $DesktopContextTest, $FileManagerIconViewTest, $FileMultiSelectTest,
    $FileManagerSearchTest, $FileHistoryTest, $FileTransferTest,
    $FileClipboardTest, $BmpPreviewTest, $ImageViewerTest, $ZipExtractTest,
    $DesktopFilesTest, $DesktopFilesResumeTest, $DesktopFilesRemovedTest,
    $DesktopIconsTest, $DesktopIconsResumeTest, $DesktopIconsRemovedTest,
    $SessionLockTest, $SessionLockResumeTest, $SessionPasswordTest,
    $SessionPasswordResumeTest, $ShortcutEditorTest, $ShortcutEditorResumeTest,
    $LauncherSearchTest, $LauncherGridTest, $LauncherStartMenuTest,
    $LauncherStartMenuResumeTest, $InstalledCatalogTest,
    $InstalledCatalogRemoveTest, $InstalledCatalogEmptyTest, $DockPinsTest,
    $DockPinsResumeTest, $DockPinsEmptyTest, $DockGroupTest,
    $NativeWindowControlsTest, $WindowSnapTest, $SnapPickerTest,
    $SplitResizeTest, $WindowSnapSettingsTest, $WindowSnapSettingsResumeTest,
    $AccentTest, $AccentResumeTest, $DefaultHandlersTest,
    $DefaultHandlersResumeTest, $DockAutoHideTest, $DockAutoHideResumeTest,
    $DockAutoHideOffResumeTest, $NotificationPostTest, $NotificationClearTest,
    $NotificationDismissTest, $NotificationEmptyTest
).Where({ $_ }).Count -gt 0
if ($FileManagerModernTest -and ((-not $FileManagerOnly) -or
    (-not $DesktopShellBootTest) -or (-not $DataDisk) -or
    $SettingsModernTest -or $FileManagerCompactUi -or
    $legacyFileManagerTestModes)) {
    throw '-FileManagerModernTest requires -FileManagerOnly, -DesktopShellBootTest and -DataDisk with no legacy file-manager or desktop-file/icon test mode.'
}
if ($NotificationShortcutTest -and (-not $FileManagerOnly -or -not $DataDisk)) {
    throw '-NotificationShortcutTest requires -FileManagerOnly and -DataDisk.'
}
if ($FileClipboardTest -and (-not $FileManagerOnly -or -not $DataDisk -or
    $FileTransferTest -or $FileHistoryTest -or $BmpPreviewTest -or $WindowSnapTest -or
    $NativeWindowControlsTest -or $SessionLockTest -or $SessionLockResumeTest)) {
    throw '-FileClipboardTest requires -FileManagerOnly, -DataDisk and an exclusive test mode.'
}
if ($FileTransferTest -and (-not $FileManagerOnly -or -not $DataDisk -or
    $FileHistoryTest -or $BmpPreviewTest -or $WindowSnapTest -or
    $NativeWindowControlsTest -or $SessionLockTest -or $SessionLockResumeTest)) {
    throw '-FileTransferTest requires -FileManagerOnly, -DataDisk and an exclusive test mode.'
}
if ($WindowSnapTest -and (-not $FileManagerOnly -or -not $DataDisk -or
    $NativeWindowControlsTest -or $FileHistoryTest -or $BmpPreviewTest -or
    $SessionLockTest -or $SessionLockResumeTest)) {
    throw '-WindowSnapTest requires -FileManagerOnly, -DataDisk and an exclusive test mode.'
}
if ($SnapPickerTest -and (-not $FileManagerOnly -or -not $DataDisk -or
    $WindowSnapTest -or $NativeWindowControlsTest -or $DockGroupTest)) {
    throw '-SnapPickerTest requires -FileManagerOnly, -DataDisk and an exclusive test mode.'
}
if ($SplitResizeTest -and (-not $FileManagerOnly -or -not $DataDisk -or
    $SnapPickerTest -or $WindowSnapTest -or $NativeWindowControlsTest -or $DockGroupTest)) {
    throw '-SplitResizeTest requires -FileManagerOnly, -DataDisk and an exclusive test mode.'
}
$windowSnapSettingsTests = @([bool]$WindowSnapSettingsTest,
    [bool]$WindowSnapSettingsResumeTest).Where({ $_ }).Count
if ($windowSnapSettingsTests -gt 0 -and
    (-not $FileManagerOnly -or -not $DataDisk -or $windowSnapSettingsTests -ne 1 -or
     $WindowSnapTest -or $NativeWindowControlsTest -or $DockGroupTest -or
     $ShortcutEditorTest -or $ShortcutEditorResumeTest -or $SessionLockTest -or
     $SessionLockResumeTest -or $LauncherSearchTest)) {
    throw 'Window snap settings tests require -FileManagerOnly, -DataDisk and an exclusive test mode.'
}
$accentTests = @([bool]$AccentTest, [bool]$AccentResumeTest).Where({ $_ }).Count
if ($LauncherGridTest -and (-not $FileManagerOnly -or -not $DataDisk -or
    $LauncherSearchTest -or $AccentTest -or $AccentResumeTest)) {
    throw 'Launcher grid test requires -FileManagerOnly, -DataDisk and an exclusive test mode.'
}
$launcherStartMenuTests = @([bool]$LauncherStartMenuTest,
    [bool]$LauncherStartMenuResumeTest).Where({ $_ }).Count
if ($launcherStartMenuTests -gt 0 -and
    (-not $FileManagerOnly -or -not $DataDisk -or $launcherStartMenuTests -ne 1 -or
     $LauncherSearchTest -or $LauncherGridTest -or $ShortcutEditorTest -or
     $ShortcutEditorResumeTest -or $SessionLockTest -or $SessionLockResumeTest)) {
    throw 'Launcher Start menu tests require -FileManagerOnly, -DataDisk, and one test mode.'
}
if ($WindowsStartMenuTest -and
    (-not $FileManagerOnly -or -not $DataDisk -or -not $DesktopShellBootTest -or
     $SettingsModernTest -or $FileManagerModernTest -or $SettingsCompactUi -or
     $FileManagerCompactUi -or $StartMenuLegacy -or $LauncherSearchTest -or
     $LauncherGridTest -or $LauncherStartMenuTest -or
     $LauncherStartMenuResumeTest -or $DockPinsTest -or $DockPinsResumeTest -or
     $DockPinsEmptyTest)) {
    throw '-WindowsStartMenuTest requires -FileManagerOnly, -DataDisk and -DesktopShellBootTest, and cannot combine with legacy launcher or compact UI modes.'
}
if ($StartMenuLegacy -and $WindowsStartMenuTest) {
    throw '-StartMenuLegacy forces the compatibility renderer and cannot combine with -WindowsStartMenuTest.'
}
if ($accentTests -and (-not $FileManagerOnly -or -not $DataDisk -or $accentTests -ne 1 -or
    $windowSnapSettingsTests -or $WindowSnapTest -or $NativeWindowControlsTest -or
    $ShortcutEditorTest -or $ShortcutEditorResumeTest -or $SessionLockTest -or
    $SessionLockResumeTest -or $SessionPasswordTest -or $SessionPasswordResumeTest)) {
    throw 'Accent tests require -FileManagerOnly, -DataDisk and an exclusive test mode.'
}
$defaultHandlerTests = @([bool]$DefaultHandlersTest,
    [bool]$DefaultHandlersResumeTest).Where({ $_ }).Count
if ($defaultHandlerTests -gt 0 -and
    (-not $FileManagerOnly -or -not $DataDisk -or $defaultHandlerTests -ne 1 -or
     $windowSnapSettingsTests -or $ShortcutEditorTest -or $ShortcutEditorResumeTest -or
     $SessionLockTest -or $SessionLockResumeTest)) {
    throw 'Default handler tests require -FileManagerOnly, -DataDisk and one test mode.'
}
if ($BmpPreviewTest -and (-not $FileManagerOnly -or -not $DataDisk -or
    $FileHistoryTest -or $NativeWindowControlsTest -or $SessionLockTest -or
    $SessionLockResumeTest)) {
    throw '-BmpPreviewTest requires -FileManagerOnly, -DataDisk and an exclusive test mode.'
}
if ($ImageViewerTest -and (-not $FileManagerOnly -or -not $DataDisk -or
    $BmpPreviewTest -or $ZipExtractTest -or $FileHistoryTest -or $FileTransferTest -or
    $FileClipboardTest -or $SessionLockTest -or $SessionLockResumeTest -or $defaultHandlerTests)) {
    throw '-ImageViewerTest requires -FileManagerOnly, -DataDisk and an exclusive test mode.'
}
if ($ZipExtractTest -and (-not $FileManagerOnly -or -not $DataDisk -or
    $FileTransferTest -or $FileClipboardTest -or $FileHistoryTest -or
    $BmpPreviewTest -or $SessionLockTest -or $SessionLockResumeTest)) {
    throw '-ZipExtractTest requires -FileManagerOnly, -DataDisk and an exclusive test mode.'
}
if (($SessionLockTest -or $SessionLockResumeTest) -and -not $FileManagerOnly) {
    throw 'Session lock tests require -FileManagerOnly.'
}
if ($SessionLockResumeTest -and (-not $DataDisk -or $SessionLockTest)) {
    throw '-SessionLockResumeTest requires -DataDisk and cannot be combined with -SessionLockTest.'
}
$sessionPasswordTests = @([bool]$SessionPasswordTest, [bool]$SessionPasswordResumeTest).Where({ $_ }).Count
if ($sessionPasswordTests -and (-not $FileManagerOnly -or -not $DataDisk -or
    $sessionPasswordTests -ne 1 -or $SessionLockTest -or $SessionLockResumeTest -or
    $WindowSnapSettingsTest -or $WindowSnapSettingsResumeTest -or $AccentTest -or $AccentResumeTest -or $LauncherGridTest -or $ShortcutEditorTest -or
    $ShortcutEditorResumeTest)) {
    throw 'Session password tests require -FileManagerOnly, -DataDisk and an exclusive test mode.'
}
if (($ShortcutEditorTest -or $ShortcutEditorResumeTest) -and
    (-not $FileManagerOnly -or -not $DataDisk -or
     ($ShortcutEditorTest -and $ShortcutEditorResumeTest))) {
    throw 'Shortcut editor tests require -FileManagerOnly, -DataDisk, and one test mode.'
}
if ($LauncherSearchTest -and
    (-not $FileManagerOnly -or $ShortcutEditorTest -or $ShortcutEditorResumeTest)) {
    throw '-LauncherSearchTest requires -FileManagerOnly and cannot be combined with shortcut editor tests.'
}
if ($FileHistoryTest -and
    (-not $FileManagerOnly -or -not $DataDisk -or $NativeWindowControlsTest -or
     $DockGroupTest -or $LauncherSearchTest -or $ShortcutEditorTest -or
     $ShortcutEditorResumeTest -or $SessionLockTest -or $SessionLockResumeTest)) {
    throw '-FileHistoryTest requires -FileManagerOnly, -DataDisk and an exclusive test mode.'
}
$installedCatalogTests = @([bool]$InstalledCatalogTest, [bool]$InstalledCatalogRemoveTest,
                            [bool]$InstalledCatalogEmptyTest).Where({ $_ }).Count
if ($installedCatalogTests -gt 0 -and
    (-not $FileManagerOnly -or -not $DataDisk -or
     $installedCatalogTests -ne 1)) {
    throw 'Installed catalog tests require -FileManagerOnly, -DataDisk, and one test mode.'
}
$dailyLifecycleTests = @([bool]$DailyLifecycleLoginPowerTest,
    [bool]$DailyLifecycleRecoveryTest,
    [bool]$DailyLifecycleRecoverySignInTest,
    [bool]$DailyLifecycleRestartTest,
    [bool]$DailyLifecycleUpdateFailTest).Where({ $_ }).Count
if ($dailyLifecycleTests -gt 0 -and
    (-not $FileManagerOnly -or -not $DataDisk -or $dailyLifecycleTests -ne 1)) {
    throw 'Daily lifecycle tests require -FileManagerOnly, -DataDisk and one test mode.'
}
if (($DockPinsTest -or $DockPinsResumeTest -or $DockPinsEmptyTest) -and
    (-not $FileManagerOnly -or -not $DataDisk -or
     @([bool]$DockPinsTest, [bool]$DockPinsResumeTest, [bool]$DockPinsEmptyTest).Where({ $_ }).Count -ne 1 -or $LauncherSearchTest -or
     $ShortcutEditorTest -or $ShortcutEditorResumeTest)) {
    throw 'Dock pin tests require -FileManagerOnly, -DataDisk, and one test mode.'
}
$dockAutoHideTests = @([bool]$DockAutoHideTest, [bool]$DockAutoHideResumeTest,
                       [bool]$DockAutoHideOffResumeTest).Where({ $_ }).Count
if ($dockAutoHideTests -gt 0 -and
    (-not $FileManagerOnly -or -not $DataDisk -or $dockAutoHideTests -ne 1 -or
     $SessionLockTest -or $SessionLockResumeTest -or $ShortcutEditorTest -or
     $ShortcutEditorResumeTest -or $LauncherSearchTest -or $installedCatalogTests -or
     $DockPinsTest -or $DockPinsResumeTest -or $DockPinsEmptyTest -or
     $NotificationPostTest -or $NotificationClearTest -or $NotificationDismissTest -or $NotificationEmptyTest)) {
    throw 'Dock auto-hide tests require -FileManagerOnly, -DataDisk, and one test mode.'
}
if ($DockGroupTest -and
    (-not $FileManagerOnly -or -not $DataDisk -or $dockAutoHideTests -or
     $installedCatalogTests -or $DockPinsTest -or $DockPinsResumeTest -or
     $DockPinsEmptyTest -or $ShortcutEditorTest -or $ShortcutEditorResumeTest -or
     $LauncherSearchTest -or $SessionLockTest -or $SessionLockResumeTest -or
     $NotificationPostTest -or $NotificationClearTest -or $NotificationDismissTest -or $NotificationEmptyTest)) {
    throw 'Dock group tests require -FileManagerOnly, -DataDisk, and an exclusive test mode.'
}
if ($NativeWindowControlsTest -and
    (-not $FileManagerOnly -or -not $DataDisk -or $DockGroupTest -or
     $dockAutoHideTests -or $installedCatalogTests -or $DockPinsTest -or
     $DockPinsResumeTest -or $DockPinsEmptyTest -or $ShortcutEditorTest -or
     $ShortcutEditorResumeTest -or $LauncherSearchTest -or $SessionLockTest -or
     $SessionLockResumeTest -or $NotificationPostTest -or $NotificationClearTest -or
     $NotificationDismissTest -or $NotificationEmptyTest)) {
    throw 'Native window controls tests require -FileManagerOnly, -DataDisk, and an exclusive test mode.'
}
$notificationTests = @([bool]$NotificationPostTest, [bool]$NotificationClearTest,
                       [bool]$NotificationDismissTest, [bool]$NotificationEmptyTest).Where({ $_ }).Count
if ($notificationTests -gt 0 -and
    (-not $FileManagerOnly -or -not $DataDisk -or $notificationTests -ne 1 -or
     $ShortcutEditorTest -or $ShortcutEditorResumeTest -or $LauncherSearchTest -or
     $DockPinsTest -or $DockPinsResumeTest -or $DockPinsEmptyTest)) {
    throw 'Notification tests require -FileManagerOnly, -DataDisk, and one test mode.'
}
if ($VirtioGpu -and $VirtioVgaFramebuffer) {
    throw '-VirtioGpu and -VirtioVgaFramebuffer use the same PCIe root port; choose one.'
}
if ($VirtioGpu3D -and -not $VirtioGpu) {
    throw '-VirtioGpu3D requires -VirtioGpu.'
}
if ($SimulateGpuHotplug -and -not $VirtioGpu) {
    throw '-SimulateGpuHotplug requires -VirtioGpu.'
}
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
if (@([bool]$DesktopFilesTest, [bool]$DesktopFilesResumeTest,
      [bool]$DesktopFilesRemovedTest).Where({ $_ }).Count -gt 0 -and
    (-not $FileManagerOnly -or -not $DesktopShellBootTest -or -not $DataDisk -or
     @([bool]$DesktopFilesTest, [bool]$DesktopFilesResumeTest,
       [bool]$DesktopFilesRemovedTest, [bool]$DesktopIconsTest,
       [bool]$DesktopIconsResumeTest, [bool]$DesktopIconsRemovedTest).Where({ $_ }).Count -ne 1)) {
    throw 'Desktop file tests require -FileManagerOnly, -DesktopShellBootTest, -DataDisk and one phase.'
}
if (@([bool]$DesktopIconsTest, [bool]$DesktopIconsResumeTest,
      [bool]$DesktopIconsRemovedTest).Where({ $_ }).Count -gt 0 -and
    (-not $FileManagerOnly -or -not $DesktopShellBootTest -or -not $DataDisk -or
     @([bool]$DesktopIconsTest, [bool]$DesktopIconsResumeTest,
       [bool]$DesktopIconsRemovedTest).Where({ $_ }).Count -ne 1)) {
    throw 'Desktop icon tests require -FileManagerOnly, -DesktopShellBootTest, -DataDisk and one phase.'
}
if (@([bool]$DesktopIconFreeTest, [bool]$DesktopIconFreeResumeTest,
      [bool]$DesktopFileDndTest, [bool]$DesktopFileDndResumeTest).Where({ $_ }).Count -gt 0 -and
    (-not $FileManagerOnly -or -not $DesktopShellBootTest -or -not $DataDisk -or
     @([bool]$DesktopIconFreeTest, [bool]$DesktopIconFreeResumeTest,
       [bool]$DesktopFileDndTest, [bool]$DesktopFileDndResumeTest).Where({ $_ }).Count -ne 1)) {
    throw 'Desktop free-position and file drag tests require -FileManagerOnly, -DesktopShellBootTest, -DataDisk and one phase.'
}
if (($DesktopContextTest -or $FileManagerIconViewTest) -and (-not $FileManagerOnly -or -not $DataDisk)) {
    throw 'Desktop context and file icon view tests require -FileManagerOnly and -DataDisk.'
}
if ($FileMultiSelectTest -and (-not $FileManagerOnly -or -not $DataDisk -or
    $FileClipboardTest -or $FileTransferTest -or $FileManagerIconViewTest)) {
    throw '-FileMultiSelectTest requires -FileManagerOnly, -DataDisk and an exclusive file test.'
}
if ($FileManagerSearchTest -and (-not $FileManagerOnly -or -not $DataDisk -or
    $FileManagerShortcutTest -or $ShowDesktopTest -or $TitlebarDoubleClickTest -or
    $WindowsKeyTest -or $SettingsShortcutTest -or $NotificationShortcutTest -or
    $FileClipboardTest -or $FileTransferTest -or $FileMultiSelectTest -or
    $FileHistoryTest -or $FileManagerIconViewTest -or $BmpPreviewTest -or
    $ImageViewerTest -or $ZipExtractTest -or $DesktopShellBootTest -or
    $DesktopFilesTest -or $DesktopFilesResumeTest -or $DesktopFilesRemovedTest -or
    $DesktopIconsTest -or $DesktopIconsResumeTest -or $DesktopIconsRemovedTest)) {
    throw '-FileManagerSearchTest requires -FileManagerOnly, -DataDisk and an exclusive file test mode.'
}
Set-Location $repoRoot
$dataDiskPath = if ($DataDisk) {
    $resolved = [IO.Path]::GetFullPath($DataDisk)
    if (-not (Test-Path -LiteralPath $resolved -PathType Leaf)) {
        throw "Data disk does not exist: $resolved"
    }
    foreach ($bootDisk in @('esp/boot-ext2.img', 'build/ext2-demo.img', 'build/ext4-journal-demo.img')) {
        if ($resolved.Equals([IO.Path]::GetFullPath($bootDisk), [StringComparison]::OrdinalIgnoreCase)) {
            throw "Refusing to attach a boot/test filesystem as /data: $resolved"
        }
    }
    $resolved
} else { 'build/ext2-demo.img' }
$appCatalogHeader = Join-Path $repoRoot 'kernel/include/abi/os_app_catalog.h'
$generatedAppCatalogHeader = Join-Path $repoRoot `
    'kernel/include/abi/os_app_catalog_generated.h'
$appCatalogBaseCount = @(
    Select-String -LiteralPath $appCatalogHeader `
        -Pattern '^\s+ENTRY\(OS_APP_ENTRY_'
).Count
$packageCountLine = Select-String -LiteralPath $generatedAppCatalogHeader `
    -Pattern '^#define OS_GENERATED_OSAPP_CATALOG_X86_64_COUNT (\d+)U$' |
    Select-Object -First 1
if (-not $packageCountLine) {
    throw "Could not determine the x86-64 packaged app count from $generatedAppCatalogHeader."
}
$appCatalogCount = $appCatalogBaseCount + [int]$packageCountLine.Matches[0].Groups[1].Value
if ($appCatalogCount -lt 1) {
    throw "Could not determine the built-in app count from $appCatalogHeader."
}
if ($DockOnly -or $FileManagerOnly -or $AltF4Only -or $AltTabOnly -or $AltF10Only -or $AppLaunchOnly -or $TextInputOnly -or $PointerSpeedOnly -or $WaylandOnly -or $VirtioInput -or $WelcomeResizeOnly -or $WindowMenuOnly -or $KeyboardMoveOnly -or $CherryUsbOnly -or $MesaOnly -or $SdlOnly) {
    if (@([bool]$DockOnly, [bool]$FileManagerOnly, [bool]$AltF4Only, [bool]$AltTabOnly, [bool]$AltF10Only, [bool]$AppLaunchOnly, [bool]$TextInputOnly, [bool]$PointerSpeedOnly, [bool]$WaylandOnly, [bool]$VirtioInput, [bool]$WelcomeResizeOnly, [bool]$WindowMenuOnly, [bool]$KeyboardMoveOnly, [bool]$CherryUsbOnly, [bool]$MesaOnly, [bool]$SdlOnly).Where({ $_ }).Count -gt 1) {
        throw '-DockOnly, -AltF4Only, -AltTabOnly, -AltF10Only, -AppLaunchOnly, -TextInputOnly, -PointerSpeedOnly, -WaylandOnly, -VirtioInput, -WelcomeResizeOnly, -WindowMenuOnly, -KeyboardMoveOnly, -CherryUsbOnly, -MesaOnly, and -SdlOnly are mutually exclusive.'
    }
    if (($DockOnly -or $FileManagerOnly -or $AltF4Only -or $AltTabOnly -or $AltF10Only -or $AppLaunchOnly -or $TextInputOnly -or $PointerSpeedOnly -or $WaylandOnly -or $VirtioInput -or $WelcomeResizeOnly -or $WindowMenuOnly -or $KeyboardMoveOnly) -and $RequireMesa) {
        throw '-DockOnly, -AltF4Only, -AltTabOnly, -AltF10Only, -AppLaunchOnly, -TextInputOnly, -PointerSpeedOnly, -WaylandOnly, -VirtioInput, -WelcomeResizeOnly, -WindowMenuOnly, and -KeyboardMoveOnly cannot be combined with -RequireMesa.'
    }
    if ($SdlOnly -and $RequireMesa) {
        throw '-SdlOnly cannot be combined with -RequireMesa.'
    }
    if ($CherryUsbOnly -and $RequireMesa) {
        throw '-CherryUsbOnly cannot be combined with -RequireMesa.'
    }
    if ($CherryUsbOnly) { $RequireCherryUsbPosix = $true }
    if ($MesaOnly) { $RequireMesa = $true }
}
$profile = if ($DesktopSession) { 'desktop-session' } elseif ($FileManagerOnly) { 'wayland-file-manager' } elseif ($DockOnly) { 'wayland-dock' } elseif ($AltF4Only) { 'wayland-alt-f4' } elseif ($AltTabOnly) { 'wayland-alt-tab' } elseif ($AltF10Only) { 'wayland-alt-f10' } elseif ($AppLaunchOnly) { 'wayland-app-launch' } elseif ($TextInputOnly) { 'wayland-text-input' } elseif ($PointerSpeedOnly) { 'wayland-pointer-speed' } elseif ($VirtioInput) { 'wayland-virtio-input' } elseif ($WaylandOnly) { 'wayland-only' } elseif ($WelcomeResizeOnly) { 'wayland-welcome-resize' } elseif ($WindowMenuOnly) { 'wayland-window-menu' } elseif ($KeyboardMoveOnly) { 'wayland-keyboard-move' } elseif ($CherryUsbOnly) {
    'cherryusb-only'
} elseif ($MesaOnly) { 'mesa-only' } elseif ($SdlOnly) {
    'sdl-only'
} else { 'wayland-qemu' }
if ($SimulateGpuHotplug) { $profile = 'wayland-gpu-hotplug' }
$stageName = if ($StageLabel) { "$profile-$StageLabel-esp" } else { "$profile-esp" }
$bootRoot = Join-Path $repoRoot "build/$stageName"
$sourceBootRoot = if ([IO.Path]::IsPathRooted($BaseEsp)) {
    [IO.Path]::GetFullPath($BaseEsp)
} else {
    [IO.Path]::GetFullPath((Join-Path $repoRoot $BaseEsp))
}
if (-not (Test-Path -LiteralPath (Join-Path $sourceBootRoot 'limine.conf') -PathType Leaf)) {
    throw "The base ESP is missing limine.conf: $sourceBootRoot"
}
if ($sourceBootRoot.Equals($bootRoot, [StringComparison]::OrdinalIgnoreCase) -or
    $sourceBootRoot.StartsWith($bootRoot + [IO.Path]::DirectorySeparatorChar,
                               [StringComparison]::OrdinalIgnoreCase)) {
    throw 'The base ESP must be outside the generated staging directory.'
}
if (Test-Path -LiteralPath $bootRoot) {
    $resolvedBootRoot = [IO.Path]::GetFullPath($bootRoot)
    $resolvedBuildRoot = [IO.Path]::GetFullPath((Join-Path $repoRoot 'build'))
    if (-not $resolvedBootRoot.StartsWith($resolvedBuildRoot + [IO.Path]::DirectorySeparatorChar,
                                           [StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to replace staging path outside build/: $resolvedBootRoot"
    }
    Remove-Item -LiteralPath $resolvedBootRoot -Recurse -Force
}
New-Item -ItemType Directory -Path $bootRoot | Out-Null
Get-ChildItem -LiteralPath $sourceBootRoot -Force |
    Copy-Item -Destination $bootRoot -Recurse -Force
$uefiStartup = Join-Path $bootRoot 'startup.nsh'
Set-Content -LiteralPath $uefiStartup `
    -Value 'FS0:\EFI\BOOT\BOOTX64.EFI' -Encoding ascii
$builtWaylandCompositor = Join-Path $repoRoot 'build/os-wayland-framebuffer-demo.elf'
$builtWaylandWelcome = Join-Path $repoRoot 'build/os-wayland-welcome.elf'
$builtWaylandInputMethod = Join-Path $repoRoot 'build/os-wayland-input-method.elf'
if ((Test-Path -LiteralPath $builtWaylandCompositor -PathType Leaf) -and
    (Test-Path -LiteralPath $builtWaylandWelcome -PathType Leaf)) {
    Copy-Item -LiteralPath $builtWaylandCompositor `
        -Destination (Join-Path $bootRoot 'os-wayland-framebuffer-demo.elf') -Force
    Copy-Item -LiteralPath $builtWaylandCompositor `
        -Destination (Join-Path $bootRoot 'os-wayland-compositor.elf') -Force
    Copy-Item -LiteralPath $builtWaylandWelcome `
        -Destination (Join-Path $bootRoot 'os-wayland-welcome.elf') -Force
    if (Test-Path -LiteralPath $builtWaylandInputMethod -PathType Leaf) {
        Copy-Item -LiteralPath $builtWaylandInputMethod `
            -Destination (Join-Path $bootRoot 'os-wayland-input-method.elf') -Force
    }
    Write-Output 'Staged current x86-64 Wayland compositor and Welcome build outputs.'
}
if ($KernelImage) {
    Copy-Item -LiteralPath $KernelImage -Destination (Join-Path $bootRoot 'kernel.elf') -Force
}
if ($LinuxSmokeImage) {
    Copy-Item -LiteralPath $LinuxSmokeImage -Destination (Join-Path $bootRoot 'linux-smoke.elf') -Force
}
if ($MlibcAppImage) {
    Copy-Item -LiteralPath $MlibcAppImage -Destination (Join-Path $bootRoot 'mlibc-linux-app.elf') -Force
}
if ($CompositorImage) {
    foreach ($name in @('os-wayland-compositor.elf', 'os-wayland-framebuffer-demo.elf')) {
        Copy-Item -LiteralPath $CompositorImage -Destination (Join-Path $bootRoot $name) -Force
    }
}
if ($WelcomeImage) {
    Copy-Item -LiteralPath $WelcomeImage -Destination (Join-Path $bootRoot 'os-wayland-welcome.elf') -Force
}
if ($InputMethodImage) {
    Copy-Item -LiteralPath $InputMethodImage -Destination (Join-Path $bootRoot 'os-wayland-input-method.elf') -Force
}

$templatePath = Join-Path $repoRoot "build/$profile-limine.template"
$configLines = @((Get-Content -LiteralPath (Join-Path $bootRoot 'limine.conf')) |
    ForEach-Object { $_ -replace '#[0-9a-fA-F]{128}', '' })
$skipLines = [Collections.Generic.HashSet[int]]::new()
for ($i = 0; $i -lt $configLines.Count; $i++) {
    $excludePattern = if ($DesktopSession -or $DockOnly -or $FileManagerOnly -or $AltF4Only -or $AltTabOnly -or $AltF10Only -or $AppLaunchOnly -or $TextInputOnly -or $PointerSpeedOnly -or $KeyboardMoveOnly) {
        $profileModules = 'user:os-(?:wayland-demo|mesa-demo|sdl3-demo)'
        if (-not $RequireDpdkEal) {
            $profileModules += '|linux:dpdk-eal-smoke'
        }
        if (-not $RequireCherryUsbPosix) {
            $profileModules += '|linux:cherryusb-posix-smoke'
        }
        '^\s*module_string:\s*(?:' + $profileModules + ')\s*$'
    } elseif ($WaylandOnly) {
        $profileModules = 'user:os-(?:wayland-compositor|mesa-demo|sdl3-demo)'
        if (-not $RequireDpdkEal) {
            $profileModules += '|linux:dpdk-eal-smoke'
        }
        if (-not $RequireCherryUsbPosix) {
            $profileModules += '|linux:cherryusb-posix-smoke'
        }
        '^\s*module_string:\s*(?:' + $profileModules + ')\s*$'
    } elseif ($WelcomeResizeOnly) {
        '^\s*module_string:\s*user:os-(?:wayland-demo|wayland-compositor|mesa-demo|sdl3-demo)\s*$'
    } elseif ($WindowMenuOnly) {
        '^\s*module_string:\s*user:os-(?:wayland-demo|mesa-demo|sdl3-demo)\s*$'
    } elseif ($CherryUsbOnly) {
        # With -CherryUsbHid the direct Wayland demo must stay (or be added
        # below) so the USB mouse can be observed at the Wayland pointer.
        $profileModules = if ($CherryUsbHid) {
            'user:os-(?:wayland-compositor|mesa-demo|sdl3-demo)'
        } else {
            'user:os-(?:wayland-demo|wayland-compositor|mesa-demo|sdl3-demo)'
        }
        if (-not $RequireDpdkEal) {
            $profileModules += '|linux:dpdk-eal-smoke'
        }
        '^\s*module_string:\s*(?:' + $profileModules + ')\s*$'
    } elseif ($MesaOnly) {
        '^\s*module_string:\s*user:os-(?:wayland-demo|wayland-compositor|sdl3-demo)\s*$'
    } elseif ($SdlOnly) {
        '^\s*module_string:\s*user:os-(?:wayland-demo|wayland-compositor|mesa-demo)\s*$'
    } else {
        '^\s*module_string:\s*user:os-wayland-compositor\s*$'
    }
    if ($configLines[$i] -match $excludePattern) {
        if ($i -eq 0 -or $configLines[$i - 1] -notmatch '^\s*module_path:') {
            throw "Could not pair framebuffer demo module entry at limine.conf line $($i + 1)."
        }
        [void]$skipLines.Add($i - 1)
        [void]$skipLines.Add($i)
    }
}
$templateLines = for ($i = 0; $i -lt $configLines.Count; $i++) {
    if (-not $skipLines.Contains($i)) { $configLines[$i] }
}
# The default acceptance run exercises the standalone protocol smoke, then
# releases the framebuffer for Mesa. Desktop interaction profiles use the
# persistent compositor and its separate clients.
$sessionWaylandProfile = $DesktopSession -or $DockOnly -or $FileManagerOnly -or $AltF4Only -or $AltTabOnly -or
    $AltF10Only -or $AppLaunchOnly -or $TextInputOnly -or
    $PointerSpeedOnly -or $WindowMenuOnly -or $KeyboardMoveOnly -or
    ($VirtioGpu3D -and -not $MesaOnly) -or
    $SimulateGpuHotplug
if ($sessionWaylandProfile) {
    foreach ($module in @(
        @{ File = 'os-wayland-compositor.elf'; Id = 'user:os-wayland-compositor' },
        @{ File = 'os-wayland-welcome.elf'; Id = 'user:os-wayland-welcome' },
        @{ File = 'os-wayland-input-method.elf'; Id = 'user:os-wayland-input-method' }
    )) {
        if ($templateLines -contains "module_string: $($module.Id)") { continue }
        if (-not (Test-Path -LiteralPath (Join-Path $bootRoot $module.File) `
                -PathType Leaf)) {
            throw "Wayland session profile requires boot module $($module.File)."
        }
        $templateLines += "module_path: boot():/$($module.File)"
        $templateLines += "module_string: $($module.Id)"
    }
    # Acceptance profiles use the Welcome window for focus and input tests.
    if (-not $DesktopShellBootTest -and -not $DesktopSession) {
        $templateLines += 'module_path: boot():/os-wayland-welcome.elf'
        $templateLines += 'module_string: test:wayland-welcome-autostart'
    }
} elseif (-not ($CherryUsbOnly -or $MesaOnly -or $SdlOnly)) {
    $module = @{ File = 'os-wayland-framebuffer-demo.elf'; Id = 'user:os-wayland-demo' }
    if (-not ($templateLines -contains "module_string: $($module.Id)")) {
        if (-not (Test-Path -LiteralPath (Join-Path $bootRoot $module.File) `
                -PathType Leaf)) {
            throw "Wayland direct-demo profile requires boot module $($module.File)."
        }
        $templateLines += "module_path: boot():/$($module.File)"
        $templateLines += "module_string: $($module.Id)"
    }
}
if ($CherryUsbOnly -and
    $templateLines -notcontains 'module_string: linux:cherryusb-posix-smoke') {
    # -CherryUsbOnly sets RequireCherryUsbPosix but the base ESP may have
    # been built without OS_CHERRYUSB_POSIX_QEMU_TEST=1. Wire the smoke
    # module explicitly instead of silently dropping the POSIX declaration.
    if (-not (Test-Path -LiteralPath (Join-Path $bootRoot 'cherryusb-posix-smoke.elf') `
            -PathType Leaf)) {
        throw 'CherryUSB-only profile requires boot module cherryusb-posix-smoke.elf; rebuild the ESP with OS_CHERRYUSB_POSIX_QEMU_TEST=1.'
    }
    $templateLines += 'module_path: boot():/cherryusb-posix-smoke.elf'
    $templateLines += 'module_string: linux:cherryusb-posix-smoke'
}
if ($CherryUsbHid) {
    # Keep the USB HID acceptance run headless but let the direct demo observe
    # the injected USB mouse as a real Wayland pointer. The marker module uses
    # the same ELF and switches the compositor into its USB HID smoke mode.
    foreach ($module in @(
        @{ File = 'os-wayland-framebuffer-demo.elf'; Id = 'user:os-wayland-demo' },
        @{ File = 'os-wayland-framebuffer-demo.elf'; Id = 'user:os-wayland-usb-hid-smoke' }
    )) {
        if ($templateLines -contains "module_string: $($module.Id)") { continue }
        if (-not (Test-Path -LiteralPath (Join-Path $bootRoot $module.File) `
                -PathType Leaf)) {
            throw "CherryUSB HID profile requires boot module $($module.File)."
        }
        $templateLines += "module_path: boot():/$($module.File)"
        $templateLines += "module_string: $($module.Id)"
    }
}
if ($sessionWaylandProfile -or $WaylandOnly -or $VirtioInput -or
    $WelcomeResizeOnly -or $WindowMenuOnly -or $VirtioGpu3D -or
    $VirtioGpuDrmSmoke -or $CherryUsbHid) {
    foreach ($module in @(
        @{ File = 'mlibc-ld.so'; Id = 'lib:ld.so' },
        @{ File = 'mlibc-libc.so'; Id = 'lib:libc.so' },
        @{ File = 'mlibc-libpthread.so'; Id = 'lib:libpthread.so' },
        @{ File = 'mlibc-libm.so'; Id = 'lib:libm.so' }
    )) {
        if ($templateLines -contains "module_string: $($module.Id)") { continue }
        if (-not (Test-Path -LiteralPath (Join-Path $bootRoot $module.File) `
                -PathType Leaf)) {
            throw "Wayland profile requires runtime module $($module.File)."
        }
        $templateLines += "module_path: boot():/$($module.File)"
        $templateLines += "module_string: $($module.Id)"
    }
}
if ($VirtioGpuDrmSmoke) {
    $drmSmokeSource = 'build/linux-drm-virtgpu-smoke.elf'
    $drmSmokeId = 'linux:drm-virtgpu-smoke'
    if (-not (Test-Path -LiteralPath $drmSmokeSource -PathType Leaf)) {
        throw "DRM VirtGPU smoke image is missing: $drmSmokeSource. Build it with scripts/build-linux-drm-virtgpu-smoke.ps1."
    }
    if (-not ($templateLines -contains "module_string: $drmSmokeId")) {
        Copy-Item -LiteralPath $drmSmokeSource `
            -Destination (Join-Path $bootRoot 'linux-drm-virtgpu-smoke.elf') -Force
        $templateLines += 'module_path: boot():/linux-drm-virtgpu-smoke.elf'
        $templateLines += "module_string: $drmSmokeId"
    }
}
# The glibc dynamic runtime uses distinct module tags (libc.so.6,
# ld-linux-x86-64.so.2) so it can coexist with the mlibc runtime above. The
# kernel exposes the same immutable modules at /lib64 for PT_INTERP lookup.
if ($GlibcRuntimeDirectory) {
    $resolvedGlibcRuntime = [IO.Path]::GetFullPath($GlibcRuntimeDirectory)
    foreach ($module in @(
        @{ File = 'glibc-ld-linux-x86-64.so.2'; Id = 'lib:ld-linux-x86-64.so.2' },
        @{ File = 'glibc-libc.so.6'; Id = 'lib:libc.so.6' },
        @{ File = 'glibc-libm.so.6'; Id = 'lib:libm.so.6' },
        @{ File = 'glibc-libdl.so.2'; Id = 'lib:libdl.so.2' },
        @{ File = 'glibc-libpthread.so.0'; Id = 'lib:libpthread.so.0' },
        @{ File = 'glibc-librt.so.1'; Id = 'lib:librt.so.1' },
        @{ File = 'glibc-libresolv.so.2'; Id = 'lib:libresolv.so.2' }
    )) {
        if ($templateLines -contains "module_string: $($module.Id)") { continue }
        $glibcSource = Join-Path $resolvedGlibcRuntime $module.File
        if (-not (Test-Path -LiteralPath $glibcSource -PathType Leaf)) {
            throw "Glibc runtime module not found: $glibcSource"
        }
        Copy-Item -LiteralPath $glibcSource `
            -Destination (Join-Path $bootRoot $module.File) -Force
        $templateLines += "module_path: boot():/$($module.File)"
        $templateLines += "module_string: $($module.Id)"
    }
    # libgcc_s.so.1 is staged by the build script only when the pinned package
    # set actually provides the runtime DSO (libgcc-s1); keep the optional
    # module out of older base ESPs until then.
    $glibcLibgccSource = Join-Path $resolvedGlibcRuntime 'glibc-libgcc_s.so.1'
    if (Test-Path -LiteralPath $glibcLibgccSource -PathType Leaf) {
        $libgccId = 'lib:libgcc_s.so.1'
        if (-not ($templateLines -contains "module_string: $libgccId")) {
            Copy-Item -LiteralPath $glibcLibgccSource `
                -Destination (Join-Path $bootRoot 'glibc-libgcc_s.so.1') -Force
            $templateLines += 'module_path: boot():/glibc-libgcc_s.so.1'
            $templateLines += "module_string: $libgccId"
        }
    }
}
if ($WineGuiRuntimeDirectory) {
    # Extra DSOs for the Wine Wayland/font closure. Each file is named
    # gui-<soname> and becomes Limine module lib:<soname>, matching the
    # kernel's flat immutable /lib namespace. These are additive; the
    # baseline glibc runtime above remains the only loader/libc source.
    $resolvedWineGuiRuntime = [IO.Path]::GetFullPath($WineGuiRuntimeDirectory)
    if (-not (Test-Path -LiteralPath $resolvedWineGuiRuntime -PathType Container)) {
        throw "Wine GUI runtime directory not found: $resolvedWineGuiRuntime"
    }
    $wineGuiModules = @(Get-ChildItem -LiteralPath $resolvedWineGuiRuntime -File |
        Where-Object { $_.Name -like 'gui-*.so*' } | Sort-Object Name)
    if ($wineGuiModules.Count -eq 0) {
        throw "Wine GUI runtime directory has no gui-*.so* files: $resolvedWineGuiRuntime"
    }
    foreach ($wineGuiModule in $wineGuiModules) {
        $guiSoname = $wineGuiModule.Name.Substring(4)
        if ($guiSoname -notmatch '^[A-Za-z0-9._+-]{1,64}$') {
            throw "Wine GUI runtime module name is not a valid lib: tag: $($wineGuiModule.Name)"
        }
        $guiModuleId = "lib:$guiSoname"
        if ($templateLines -contains "module_string: $guiModuleId") { continue }
        $guiModuleBootPath = Join-Path $bootRoot $wineGuiModule.Name
        Copy-Item -LiteralPath $wineGuiModule.FullName `
            -Destination $guiModuleBootPath -Force
        $templateLines += "module_path: boot():/$($wineGuiModule.Name)"
        $templateLines += "module_string: $guiModuleId"
    }
}
if ($VirtioGpu) {
    & 'scripts/build-virtio-gpu-driver.ps1' -SimulateHotplug:$SimulateGpuHotplug
    if ($LASTEXITCODE) { throw 'Could not build the opt-in VirtIO-GPU driver.' }
    $gpuBuildRoot = if ($SimulateGpuHotplug) {
        'build/virtio-gpu-hotplug-test-x86_64'
    } else { 'build/virtio-gpu-x86_64' }
    foreach ($artifact in @(
        @{ Source = (Join-Path $gpuBuildRoot 'virtio-gpu-2d.elf'); File = 'driver-virtio-gpu-2d.elf' },
        @{ Source = (Join-Path $gpuBuildRoot 'virtio-gpu-2d.manifest'); File = 'driver-virtio-gpu-2d.manifest' }
    )) {
        if (-not (Test-Path -LiteralPath $artifact.Source -PathType Leaf)) {
            throw "VirtIO-GPU build did not produce $($artifact.Source)."
        }
        Copy-Item -LiteralPath $artifact.Source `
            -Destination (Join-Path $bootRoot $artifact.File) -Force
    }
    foreach ($module in @(
        @{ File = 'driver-virtio-gpu-2d.elf'; Id = 'driver:virtio-gpu-2d-x86_64' },
        @{ File = 'driver-virtio-gpu-2d.manifest'; Id = 'manifest:driver:virtio-gpu-2d-x86_64' }
    )) {
        if ($templateLines -contains "module_string: $($module.Id)") { continue }
        $templateLines += "module_path: boot():/$($module.File)"
        $templateLines += "module_string: $($module.Id)"
    }
    if ($VirtioGpu3D -and -not $SkipGpu3DClient -and
        -not $MesaVirglSmoke -and -not $SimulateGpuHotplug) {
        foreach ($artifact in @(
            @{ Source = (Join-Path $gpuBuildRoot 'virtio-gpu-3d-client.elf'); File = 'driver-virtio-gpu-3d-client.elf' },
            @{ Source = (Join-Path $gpuBuildRoot 'virtio-gpu-3d-client.manifest'); File = 'driver-virtio-gpu-3d-client.manifest' }
        )) {
            if (-not (Test-Path -LiteralPath $artifact.Source -PathType Leaf)) {
                throw "VirtIO-GPU 3D build did not produce $($artifact.Source)."
            }
            Copy-Item -LiteralPath $artifact.Source `
                -Destination (Join-Path $bootRoot $artifact.File) -Force
        }
        foreach ($module in @(
            @{ File = 'driver-virtio-gpu-3d-client.elf'; Id = 'driver:virtio-gpu-3d-client' },
            @{ File = 'driver-virtio-gpu-3d-client.manifest'; Id = 'manifest:driver:virtio-gpu-3d-client' }
        )) {
            if ($templateLines -contains "module_string: $($module.Id)") { continue }
            $templateLines += "module_path: boot():/$($module.File)"
            $templateLines += "module_string: $($module.Id)"
        }
    }
}
if ($MesaVirglSmoke) {
    $mesaBuildRoot = 'build/mesa-x86_64-virgl'
    $mesaDemoRoot = 'build/mesa-demo-x86_64-virgl'
    $mesaMesaArtifacts = @(
        (Join-Path $mesaBuildRoot 'src/egl/libEGL.so.1.0.0'),
        (Join-Path $mesaBuildRoot 'src/gallium/targets/dri/libgallium-26.3.1.so'),
        (Join-Path $mesaBuildRoot 'src/gbm/libgbm.so.1.0.0')
    )
    $mesaDemoArtifacts = @(
        (Join-Path $mesaDemoRoot 'os-mesa-egl-demo.elf'),
        (Join-Path $mesaDemoRoot 'lib/libEGL.so.1'),
        (Join-Path $mesaDemoRoot 'lib/libgallium-26.3.1.so')
    )
    $mesaBuildMissing = ($mesaMesaArtifacts | Where-Object {
        -not (Test-Path -LiteralPath $_ -PathType Leaf) }).Count -gt 0
    $mesaDemoStale = -not (Test-Path -LiteralPath (Join-Path $mesaDemoRoot 'os-mesa-egl-demo.elf') -PathType Leaf) -or
        ((Get-Item -LiteralPath 'kernel/user/linux_mesa_egl_demo.c').LastWriteTimeUtc -gt
         (Get-Item -LiteralPath (Join-Path $mesaDemoRoot 'os-mesa-egl-demo.elf')).LastWriteTimeUtc)
    $mesaRuntimeMissing = ($mesaDemoArtifacts | Where-Object {
        -not (Test-Path -LiteralPath $_ -PathType Leaf) }).Count -gt 0
    if ($mesaBuildMissing -or $mesaDemoStale -or $mesaRuntimeMissing) {
        if ($mesaBuildMissing) {
            & 'scripts/build-mesa-demo.ps1' -Architecture 'x86_64' -EnableVirgl -SkipSdlBuild
        } else {
            & 'scripts/build-mesa-demo.ps1' -Architecture 'x86_64' -EnableVirgl -SkipSdlBuild -SkipMesaBuild
        }
        if ($LASTEXITCODE) { throw 'Could not build the Mesa virgl EGL smoke.' }
    }
    foreach ($artifact in @(
        @{ Source = (Join-Path $mesaDemoRoot 'os-mesa-egl-demo.elf'); File = 'os-mesa-egl-demo.elf' },
        @{ Source = (Join-Path $mesaDemoRoot 'lib/libEGL.so.1'); File = 'mesa-libEGL.so.1' },
        @{ Source = (Join-Path $mesaDemoRoot 'lib/libgallium-26.3.1.so'); File = 'mesa-libgallium-26.3.1.so' },
        @{ Source = (Join-Path $mesaBuildRoot 'src/gbm/libgbm.so.1.0.0'); File = 'mesa-libgbm.so.1' }
    )) {
        if (-not (Test-Path -LiteralPath $artifact.Source -PathType Leaf)) {
            throw "Mesa VirGL smoke build did not produce $($artifact.Source)."
        }
        Copy-Item -LiteralPath $artifact.Source `
            -Destination (Join-Path $bootRoot $artifact.File) -Force
    }
    foreach ($module in @(
        @{ File = 'os-mesa-egl-demo.elf'; Id = 'user:os-mesa-demo' },
        @{ File = 'mesa-libEGL.so.1'; Id = 'lib:libEGL.so.1' },
        @{ File = 'mesa-libgallium-26.3.1.so'; Id = 'lib:libgallium-26.3.1.so' },
        @{ File = 'mesa-libgbm.so.1'; Id = 'lib:libgbm.so.1' }
    )) {
        if ($templateLines -contains "module_string: $($module.Id)") { continue }
        $templateLines += "module_path: boot():/$($module.File)"
        $templateLines += "module_string: $($module.Id)"
    }
    foreach ($runtime in @(
        @{ File = 'mlibc-libdl.so'; Id = 'lib:libdl.so' },
        @{ File = 'mlibc-librt.so'; Id = 'lib:librt.so' }
    )) {
        if (-not (Test-Path -LiteralPath (Join-Path $bootRoot $runtime.File) -PathType Leaf)) {
            throw "Mesa VirGL smoke requires runtime module $($runtime.File)."
        }
        if ($templateLines -contains "module_string: $($runtime.Id)") { continue }
        $templateLines += "module_path: boot():/$($runtime.File)"
        $templateLines += "module_string: $($runtime.Id)"
    }
}
if ($VirtioSound) {
    & 'scripts/build-virtio-sound-driver.ps1'
    if ($LASTEXITCODE) { throw 'Could not build the opt-in VirtIO-Sound driver.' }
    foreach ($artifact in @(
        @{ Source = 'build/virtio-sound-x86_64/virtio-sound-output.elf'; File = 'driver-virtio-sound-output.elf' },
        @{ Source = 'build/virtio-sound-x86_64/virtio-sound-output.manifest'; File = 'driver-virtio-sound-output.manifest' }
    )) {
        if (-not (Test-Path -LiteralPath $artifact.Source -PathType Leaf)) {
            throw "VirtIO-Sound build did not produce $($artifact.Source)."
        }
        Copy-Item -LiteralPath $artifact.Source `
            -Destination (Join-Path $bootRoot $artifact.File) -Force
    }
    foreach ($module in @(
        @{ File = 'driver-virtio-sound-output.elf'; Id = 'driver:virtio-sound-output-x86_64' },
        @{ File = 'driver-virtio-sound-output.manifest'; Id = 'manifest:driver:virtio-sound-output-x86_64' }
    )) {
        if ($templateLines -contains "module_string: $($module.Id)") { continue }
        $templateLines += "module_path: boot():/$($module.File)"
        $templateLines += "module_string: $($module.Id)"
    }
}
if ($VirtioInput) {
    & 'scripts/build-virtio-input-driver.ps1' -Architecture x86_64
    if ($LASTEXITCODE) { throw 'Could not build the opt-in VirtIO-input pointer driver.' }
    foreach ($artifact in @(
        @{ Source = 'build/virtio-input-x86_64/virtio-input-pointer.elf'; File = 'driver-virtio-input-pointer.elf' },
        @{ Source = 'build/virtio-input-x86_64/virtio-input-pointer.manifest'; File = 'driver-virtio-input-pointer.manifest' }
    )) {
        if (-not (Test-Path -LiteralPath $artifact.Source -PathType Leaf)) {
            throw "VirtIO-input build did not produce $($artifact.Source)."
        }
        Copy-Item -LiteralPath $artifact.Source `
            -Destination (Join-Path $bootRoot $artifact.File) -Force
    }
    foreach ($module in @(
        @{ File = 'driver-virtio-input-pointer.elf'; Id = 'driver:virtio-input-pointer-x86_64' },
        @{ File = 'driver-virtio-input-pointer.manifest'; Id = 'manifest:driver:virtio-input-pointer-x86_64' }
    )) {
        if ($templateLines -contains "module_string: $($module.Id)") { continue }
        $templateLines += "module_path: boot():/$($module.File)"
        $templateLines += "module_string: $($module.Id)"
    }
    if ($templateLines -notcontains 'module_string: user:os-wayland-pointer-smoke') {
        $templateLines += 'module_path: boot():/os-wayland-framebuffer-demo.elf'
        $templateLines += 'module_string: user:os-wayland-pointer-smoke'
    }
}
if ($DockOnly -or $AltF4Only -or $AltTabOnly -or $AltF10Only -or $KeyboardMoveOnly) {
    $templateLines += 'module_path: boot():/os-wayland-welcome.elf'
    $templateLines += 'module_string: user:os-wayland-welcome-dock-secondary'
}
if ($AppLaunchOnly -or $TextInputOnly) {
    $templateLines += 'module_path: boot():/os-wayland-welcome.elf'
    $templateLines += 'module_string: user:os-wayland-app-launch-smoke'
}
if ($PointerSpeedOnly) {
    $templateLines += 'module_path: boot():/os-wayland-welcome.elf'
    $templateLines += 'module_string: test:wayland-pointer-settings'
}
# Legacy Settings acceptance drives the old compact layout with window
# coordinates and keyboard tab/arrow navigation. Boot images for those tests
# carry a marker so App Manager appends --compact-settings-ui. Normal images
# and normal launches keep the modern default UI. -SettingsCompactUi forces
# the marker for an explicit compact-only regression such as
# -SettingsShortcutTest; it is never needed for ordinary launches.
$legacySettingsLayout = @(
    $AppLaunchOnly, $PointerSpeedOnly,
    $DefaultHandlersTest, $DefaultHandlersResumeTest,
    $DockAutoHideTest, $DockAutoHideResumeTest, $DockAutoHideOffResumeTest,
    $InstalledCatalogTest, $InstalledCatalogRemoveTest,
    $NotificationPostTest, $SessionPasswordTest,
    $ShortcutEditorTest, $ShortcutEditorResumeTest,
    $WindowSnapSettingsTest, $WindowSnapSettingsResumeTest,
    $AccentTest, $AccentResumeTest
).Where({ $_ }).Count -gt 0
if (($legacySettingsLayout -or $SettingsCompactUi) -and
    $templateLines -notcontains 'module_string: test:settings-compact-ui') {
    $settingsMarker = Join-Path $bootRoot 'settings-compact-ui.marker'
    [IO.File]::WriteAllBytes($settingsMarker,
        [byte[]](0x53,0x45,0x54,0x54,0x49,0x4E,0x47,0x53,0x2D,0x43,0x4F,0x4D,0x50,0x41,0x43,0x54,0x0A))
    $templateLines += 'module_path: boot():/settings-compact-ui.marker'
    $templateLines += 'module_string: test:settings-compact-ui'
}
# The legacy File Manager QMP tests select rows, menu items and Places with
# window-coordinate clicks and compact paging. Those boot images carry a
# separate marker so App Manager appends --compact-file-manager-ui only when
# it launches the File Manager. Normal images and user launches keep the
# Android-style modern default. The modern File Manager acceptance and the
# Settings-only modern acceptance deliberately do not carry this marker.
# -FileManagerCompactUi forces it for an explicit compact regression.
$legacyFileManagerLayout =
    ($FileManagerOnly -and (-not $FileManagerModernTest) -and
        (-not $SettingsModernTest) -and (-not $WindowsStartMenuTest) -and
        (-not $DesktopIconFreeTest) -and (-not $DesktopIconFreeResumeTest) -and
        (-not $DesktopFileDndTest) -and (-not $DesktopFileDndResumeTest)) -or
        $AppLaunchOnly -or $TextInputOnly
if (($legacyFileManagerLayout -or $FileManagerCompactUi) -and
    $templateLines -notcontains 'module_string: test:file-manager-compact-ui') {
    $fileManagerMarker = Join-Path $bootRoot 'file-manager-compact-ui.marker'
    [IO.File]::WriteAllBytes($fileManagerMarker,
        [byte[]](0x46,0x49,0x4C,0x45,0x2D,0x4D,0x41,0x4E,0x41,0x47,0x45,0x52,
                 0x2D,0x43,0x4F,0x4D,0x50,0x41,0x43,0x54,0x0A))
    $templateLines += 'module_path: boot():/file-manager-compact-ui.marker'
    $templateLines += 'module_string: test:file-manager-compact-ui'
}
# The legacy launcher tests read the old left-anchored geometry and its
# four-column keyboard mapping. Those boot images carry test:start-menu-legacy
# so the kernel appends --legacy-start-menu to the compositor. Ordinary images
# and new Windows-style Start acceptance use the default Windows 11 layout.
# -StartMenuLegacy forces the old renderer for an explicit regression.
$legacyStartMenuLayout = @(
    $AppLaunchOnly, $LauncherGridTest,
    $LauncherStartMenuTest, $LauncherStartMenuResumeTest,
    $DockPinsTest, $DockPinsResumeTest, $DockPinsEmptyTest
).Where({ $_ }).Count -gt 0
if (($legacyStartMenuLayout -or $StartMenuLegacy) -and
    $templateLines -notcontains 'module_string: test:start-menu-legacy') {
    $startMenuMarker = Join-Path $bootRoot 'start-menu-legacy.marker'
    [IO.File]::WriteAllBytes($startMenuMarker,
        [byte[]](0x53,0x54,0x41,0x52,0x54,0x2D,0x4D,0x45,0x4E,0x55,0x2D,
                 0x4C,0x45,0x47,0x41,0x43,0x59,0x0A))
    $templateLines += 'module_path: boot():/start-menu-legacy.marker'
    $templateLines += 'module_string: test:start-menu-legacy'
}
$requiredPeSmokeModules = @(
    @{ File = 'windows-pe-smoke.exe'; Id = 'windows:pe-smoke' },
    @{ File = 'windows-pe-smoke-dll.dll'; Id = 'windows:pe-smoke-dll' },
    @{ File = 'windows-pe-win32-smoke.exe'; Id = 'windows:pe-win32-smoke' },
    @{ File = 'kernel32.dll'; Id = 'windows:kernel32' },
    @{ File = 'msvcrt.dll'; Id = 'windows:msvcrt' },
    @{ File = 'windows-pe-msvcrt-smoke.exe'; Id = 'windows:pe-msvcrt-smoke' }
)
foreach ($module in $requiredPeSmokeModules) {
    if ($templateLines -contains "module_string: $($module.Id)") { continue }
    if (-not (Test-Path -LiteralPath (Join-Path $bootRoot $module.File) `
            -PathType Leaf)) {
        throw "Wayland profile requires the kernel PE smoke module $($module.File)."
    }
    $templateLines += "module_path: boot():/$($module.File)"
    $templateLines += "module_string: $($module.Id)"
}
Set-Content -LiteralPath $templatePath -Value $templateLines -Encoding ascii
& node 'scripts/make-limine-config.js' $templatePath $bootRoot `
    (Join-Path $bootRoot 'limine.conf')
if ($LASTEXITCODE) { throw 'Could not generate the Wayland QEMU test configuration.' }
& node 'scripts/verify-limine-config.js' $bootRoot
if ($LASTEXITCODE) {
    throw 'x86-64 ESP Limine paths are stale; rebuild hashes before QEMU acceptance.'
}
$qemu = 'C:\Program Files\qemu\qemu-system-x86_64.exe'
$ovmf = 'C:\Program Files\qemu\share\edk2-x86_64-code.fd'
$logName = if ($AppLaunchOnly) {
    'qemu-x86-wayland-app-launch.log'
} elseif ($SimulateGpuHotplug) {
    'qemu-x86-wayland-gpu-hotplug.log'
} elseif ($TextInputOnly) {
    'qemu-x86-wayland-text-input.log'
} elseif ($PointerSpeedOnly) {
    'qemu-x86-wayland-pointer-speed.log'
} elseif ($VirtioInput) {
    'qemu-x86-wayland-virtio-input.log'
} else {
    'qemu-x86-wayland.log'
}
# Keep named acceptance runs from overwriting other serial logs.
if ($StageLabel) {
    $logName = "qemu-x86-$profile-$StageLabel.log"
}
$log = Join-Path $repoRoot "build/$logName"
$portProbe = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
$portProbe.Start()
$qmpPort = ([Net.IPEndPoint]$portProbe.LocalEndpoint).Port
$portProbe.Stop()
$cpuArguments = if ($RequireDpdkEal) { @('-cpu', 'Westmere') } else { @() }
# The USB HID acceptance run removes the emulated i8042 controller. QMP
# input-send-event selects only one mouse handler (the first unrouted one);
# without i8042 the USB mouse is the only mouse handler, so injected pointer
# events can only arrive over USB. A USB keyboard is bound to video0.
$machineArgument = if ($CherryUsbHid) { 'q35,i8042=off' } else { 'q35' }
$arguments = @(
    '-machine', $machineArgument, '-m', $MemoryMiB.ToString(), '-smp', '4'
) + $cpuArguments + @(
    '-device', 'intel-iommu',
    '-device', 'pcie-root-port,id=rp1,chassis=1,slot=1',
    '-device', 'pcie-root-port,id=rp2,chassis=2,slot=2,bus-reserve=1',
    '-netdev', 'user,id=net0', '-device', 'e1000e,netdev=net0,bus=rp1',
    '-device', 'ich9-ahci,id=ahci2,bus=rp2',
    '-drive', "if=none,id=ahci-disk,format=raw,file=$dataDiskPath",
    '-device', 'ide-hd,drive=ahci-disk,bus=ahci2.0',
    '-drive', "if=pflash,format=raw,readonly=on,file=$ovmf",
    '-drive', "format=raw,file=fat:rw:$bootRoot",
    '-qmp', "tcp:127.0.0.1:$qmpPort,server=on,wait=off",
    '-serial', "file:$log", '-serial', 'null',
    '-no-shutdown')
if (-not $DailyLifecycleRestartTest) { $arguments += '-no-reboot' }
if ($CherryUsbHid) {
    $arguments += @(
        # The display console must exist before usb-kbd is realized so its
        # display=video0 input-routing binding resolves. Previously the VGA
        # was added after the USB devices, leaving usb-kbd unbound.
        '-vga', 'none', '-device', 'VGA,id=video0',
        '-device', 'pcie-root-port,id=rp5,chassis=5,slot=5',
        '-device', 'usb-ehci,id=cherryusb-ehci,bus=rp5',
        '-device', 'usb-kbd,bus=cherryusb-ehci.0,display=video0',
        '-device', 'usb-mouse,bus=cherryusb-ehci.0')
}
if ($CherryUsbHid) {
    $usbVncDisplay = -1
    for ($candidate = 99; $candidate -ge 0; --$candidate) {
        $probe = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 5900 + $candidate)
        try {
            $probe.Start(); $probe.Stop(); $usbVncDisplay = $candidate; break
        } catch { try { $probe.Stop() } catch { } }
    }
    if ($usbVncDisplay -lt 0) { throw 'No loopback VNC port available for USB HID testing.' }
    $arguments += @('-display', "vnc=127.0.0.1:$usbVncDisplay")
} elseif ($VirtioGpu3D) {
    # virtio-gpu-gl-pci needs a GL-capable host display backend. egl-headless
    # keeps the 3D test headless while still creating a render context.
    $arguments += @('-display', 'egl-headless')
} elseif ($ShowDisplay) {
    $arguments += @('-display', 'gtk')
} else {
    $arguments += @('-display', 'none')
}
if ($VirtioVgaFramebuffer) {
    # Use VirtIO VGA as the firmware-selected primary display. The OS continues
    # through its existing Limine framebuffer ABI; this is a scanout path, not
    # a guest VirtIO-GPU command-queue or 3D acceleration driver.
    $arguments += @(
        '-vga', 'none',
        '-device', 'pcie-root-port,id=rp3,chassis=3,slot=3',
        '-device', 'virtio-vga,bus=rp3'
    )
}
if ($VirtioGpu) {
    # This is the explicit opt-in path: stage the isolated driver and manifest
    # above, then expose the VirtIO function behind its own IOMMU root port.
    # -VirtioGpu3D selects the GL-capable function; the guest driver still
    # keeps its existing 2D display path.
    $gpuDevice = if ($VirtioGpu3D) {
        'virtio-gpu-gl-pci,bus=rp3,iommu_platform=on,vectors=0'
    } else {
        'virtio-gpu-pci,bus=rp3,iommu_platform=on,vectors=0'
    }
    $arguments += @(
        '-device', 'pcie-root-port,id=rp3,chassis=3,slot=3',
        '-device', $gpuDevice
    )
}
if ($VirtioSound) {
    # The null backend is portable and still exercises device-to-backend PCM
    # consumption. Choose a host-supported QEMU backend for audible output.
    $arguments += @(
        '-audiodev', "$AudioBackend,id=os_audio",
        '-device', 'pcie-root-port,id=rp4,chassis=4,slot=4',
        '-device', 'virtio-sound-pci,audiodev=os_audio,bus=rp4,iommu_platform=on'
    )
}
if ($VirtioInput) {
    # A modern, non-transitional VirtIO-input mouse behind its own IOMMU root
    # port. vectors=0 leaves PCI INTx as the only (disabled) interrupt path;
    # the Ring 3 service polls the event queue instead.
    $arguments += @(
        '-device', 'pcie-root-port,id=rp6,chassis=6,slot=6',
        '-device', 'virtio-mouse-pci,bus=rp6,iommu_platform=on,vectors=0,disable-legacy=on'
    )
}
if ($DebugFaultCpu) {
    $arguments += @(
        '-d', 'cpu',
        '-D', 'build/qemu-x86-fault-cpu.log',
        '-dfilter', '0x100417d00+0x100,0x100418000+0x100')
}
$quoted = foreach ($argument in $arguments) {
    if ($argument -notmatch '[\s"]') { $argument; continue }
    '"' + ($argument -replace '(\\*)"', '$1$1\"' -replace '(\\+)$', '$1$1') + '"'
}
if ($StageOnly) {
    Write-Output "ESP staged: $bootRoot"
    Write-Output "Profile: $profile"
    Write-Output "Kernel image: $(Join-Path $bootRoot 'kernel.elf')"
    Write-Output "Compositor image: $(Join-Path $bootRoot 'os-wayland-framebuffer-demo.elf')"
    Write-Output "Welcome image: $(Join-Path $bootRoot 'os-wayland-welcome.elf')"
    Write-Output "Input method image: $(Join-Path $bootRoot 'os-wayland-input-method.elf')"
    Write-Output "Data disk: $dataDiskPath"
    Write-Output "Serial log: $log"
    if ($templateLines -contains 'module_string: test:settings-compact-ui') {
        Write-Output 'Compact Settings marker: present'
    } else {
        Write-Output 'Compact Settings marker: absent'
    }
    if ($templateLines -contains 'module_string: test:file-manager-compact-ui') {
        Write-Output 'Compact File Manager marker: present'
    } else {
        Write-Output 'Compact File Manager marker: absent'
    }
    if ($templateLines -contains 'module_string: test:start-menu-legacy') {
        Write-Output 'Legacy Start menu marker: present'
    } else {
        Write-Output 'Legacy Start menu marker: absent'
    }
    Write-Output "QEMU executable: $qemu"
    Write-Output "QEMU command: $qemu $($quoted -join ' ')"
    exit 0
}
$start = [Diagnostics.ProcessStartInfo]::new($qemu)
$start.WorkingDirectory = $repoRoot
$start.Arguments = $quoted -join ' '
$start.UseShellExecute = $false
$start.CreateNoWindow = $true
$start.WindowStyle = [Diagnostics.ProcessWindowStyle]::Hidden
Remove-Item -LiteralPath $log -Force -ErrorAction SilentlyContinue
$process = [Diagnostics.Process]::Start($start)
function Read-SerialLog([string]$path) {
    if (-not (Test-Path -LiteralPath $path)) { return '' }
    $stream = [IO.File]::Open($path, [IO.FileMode]::Open, [IO.FileAccess]::Read,
        [IO.FileShare]::ReadWrite)
    try {
        $reader = [IO.StreamReader]::new($stream)
        try { return $reader.ReadToEnd() }
        finally { $reader.Dispose() }
    } finally { $stream.Dispose() }
}
function Test-VirtioGpuHotplug([string]$text) {
    $initial = [regex]::Match($text,
        'Wayland compositor service: GPU output endpoint active \((\d+x\d+)\)')
    if (-not $initial.Success) { return $false }
    $position = 0
    foreach ($marker in @(
        'virtio-gpu: display disconnected',
        'virtio-gpu: display resource released',
        'Wayland compositor service: GPU output frame released',
        'Wayland compositor service: GPU output suspended',
        'Wayland compositor service: GPU output configuration applied (1024x768)',
        "Wayland compositor service: GPU output configuration applied ($($initial.Groups[1].Value))"
    )) {
        $position = $text.IndexOf($marker, $position, [StringComparison]::Ordinal)
        if ($position -lt 0) { return $false }
        $position += $marker.Length
    }
    return $true
}
function Send-QmpEvents([int]$port, $events, [string]$commandId,
                        [string]$device = '') {
    $client = [Net.Sockets.TcpClient]::new()
    try {
        $client.ReceiveTimeout = 4000
        $client.SendTimeout = 4000
        $client.Connect([Net.IPAddress]::Loopback, $port)
        $stream = $client.GetStream()
        $reader = [IO.StreamReader]::new($stream, [Text.Encoding]::UTF8, $false, 1024, $true)
        $writer = [IO.StreamWriter]::new($stream, [Text.Encoding]::UTF8, 1024, $true)
        $writer.NewLine = "`r`n"
        $writer.AutoFlush = $true
        if (-not $reader.ReadLine()) { throw 'QMP greeting was empty' }
        $writer.WriteLine('{"execute":"qmp_capabilities","id":"caps"}')
        do { $reply = $reader.ReadLine() } while ($reply -and
            ((ConvertFrom-Json $reply).id -ne 'caps'))
        if (-not $reply -or (ConvertFrom-Json $reply).error) {
            throw "QMP capability negotiation failed: $reply"
        }
        $arguments = @{ events = $events }
        if ($device) { $arguments.device = $device }
        $request = @{ execute = 'input-send-event'; arguments = $arguments; id = $commandId } |
            ConvertTo-Json -Compress -Depth 8
        $writer.WriteLine($request)
        do { $reply = $reader.ReadLine() } while ($reply -and
            ((ConvertFrom-Json $reply).id -ne $commandId))
        if (-not $reply -or (ConvertFrom-Json $reply).error) {
            throw "QMP input injection failed: $reply"
        }
    } finally {
        if ($writer) { $writer.Dispose() }
        if ($reader) { $reader.Dispose() }
        $client.Dispose()
    }
}
function Send-QmpPointerSmoke([int]$port) {
    Send-QmpEvents $port @(
        @{ type = 'rel'; data = @{ axis = 'x'; value = 325 } },
        @{ type = 'rel'; data = @{ axis = 'y'; value = 165 } }
    ) 'motion'
    Start-Sleep -Milliseconds 200
    Send-QmpEvents $port @(
        @{ type = 'rel'; data = @{ axis = 'x'; value = 25 } },
        @{ type = 'rel'; data = @{ axis = 'y'; value = 35 } }
    ) 'motion-in-region'
    Start-Sleep -Milliseconds 200
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'left' } }
    ) 'button-down'
    Start-Sleep -Milliseconds 200
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = 'left' } }
    ) 'button-up'
    Write-Output 'QMP injected relative mouse motion and left click.'
}
function Get-QmpDockLayout([int]$width, [int]$height, [int]$count) {
    $gap = if ($count -gt 1) { 4 } else { 0 }
    if ($width -ge 640 -and $height -ge 240) {
        $left = 96; $right = $width - 152; $available = $right - $left
        $gaps = ($count - 1) * $gap
        if ($count -le 0 -or $gaps -ge $available) {
            return @{ Start = $left; Width = 0; Gap = $gap }
        }
        $button = [Math]::Min(48, [int][Math]::Truncate(($available - $gaps) / $count))
        $total = $count * $button + $gaps
        $start = [Math]::Max($left, [int][Math]::Truncate(($width - $total) / 2))
        return @{ Start = [Math]::Min($start, $right - $total); Width = $button; Gap = $gap }
    }
    $left = if ($width -ge 320) { 96 } elseif ($width -ge 120) { 58 } elseif ($width -ge 48) { 32 } else { $width }
    $available = [Math]::Max(0, $width - $left - 8)
    if ($count -le 0 -or $available -eq 0) { return @{ Start = $left; Width = 0; Gap = $gap } }
    $gaps = ($count - 1) * $gap
    $button = if ($available -gt $gaps) { [int][Math]::Truncate(($available - $gaps) / $count) } else { 1 }
    $button = [Math]::Min(144, $button)
    $total = $count * $button + $gaps
    return @{ Start = $left + [int][Math]::Truncate([Math]::Max(0, $available - $total) / 2); Width = $button; Gap = $gap }
}
function Send-QmpDockClick([int]$port, [int]$pointerX, [int]$pointerY,
                           [int]$screenWidth, [int]$screenHeight,
                           [int]$windowCount, [int]$focusedIndex) {
    if ($windowCount -lt 2 -or $focusedIndex -lt 0 -or
        $focusedIndex -ge $windowCount -or $screenHeight -le 0) {
        throw 'Dock focus smoke requires at least two ready windows and a focused item.'
    }
    $layout = Get-QmpDockLayout $screenWidth $screenHeight $windowCount
    $gap = $layout.Gap; $buttonWidth = $layout.Width; $startX = $layout.Start
    if ($buttonWidth -le 0) {
        throw 'Dock geometry is empty; cannot inject a Dock click.'
    }
    $targetIndex = if ($focusedIndex -eq 0) { 1 } else { 0 }
    $targetX = $startX + $targetIndex * ($buttonWidth + $gap) +
        [int][Math]::Truncate($buttonWidth / 2)
    $barHeight = if ($screenHeight -lt 120) {
        if ($screenHeight -lt 32) { $screenHeight } else { 28 }
    } elseif ($screenHeight -lt 240) { 36 } else { 48 }
    $targetY = $screenHeight - [int][Math]::Truncate($barHeight / 2)
    $deltaX = $targetX - $pointerX
    $deltaY = $targetY - $pointerY
    while ($deltaX -ne 0 -or $deltaY -ne 0) {
        $stepX = [Math]::Max(-100, [Math]::Min(100, $deltaX))
        $stepY = [Math]::Max(-100, [Math]::Min(100, $deltaY))
        $events = @()
        if ($stepX -ne 0) {
            $events += @{ type = 'rel'; data = @{ axis = 'x'; value = $stepX } }
        }
        if ($stepY -ne 0) {
            $events += @{ type = 'rel'; data = @{ axis = 'y'; value = $stepY } }
        }
        Send-QmpEvents $port $events "dock-motion-$([Guid]::NewGuid().ToString('N'))"
        $deltaX -= $stepX
        $deltaY -= $stepY
        Start-Sleep -Milliseconds 120
    }
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'left' } }
    ) 'dock-button-down'
    Start-Sleep -Milliseconds 200
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = 'left' } }
    ) 'dock-button-up'
    Start-Sleep -Milliseconds 150
    $script:lastQmpPointerX = $targetX
    $script:lastQmpPointerY = $targetY
    Write-Output "QMP clicked Dock item $targetIndex of $windowCount at ($targetX,$targetY)."
}
function Send-QmpCoordinateClick([int]$port, [int]$pointerX, [int]$pointerY,
                                 [int]$targetX, [int]$targetY,
                                 [string]$name, [string]$button = 'left',
                                 [int]$stepSize = 100, [int]$sleepMs = 100,
                                 [int]$settleMs = 300) {
    if ($stepSize -le 0) { $stepSize = 100 }
    $deltaX = $targetX - $pointerX
    $deltaY = $targetY - $pointerY
    while ($deltaX -ne 0 -or $deltaY -ne 0) {
        $stepX = [Math]::Max(-$stepSize, [Math]::Min($stepSize, $deltaX))
        $stepY = [Math]::Max(-$stepSize, [Math]::Min($stepSize, $deltaY))
        $events = @()
        if ($stepX -ne 0) {
            $events += @{ type = 'rel'; data = @{ axis = 'x'; value = $stepX } }
        }
        if ($stepY -ne 0) {
            $events += @{ type = 'rel'; data = @{ axis = 'y'; value = $stepY } }
        }
        Send-QmpEvents $port $events "$name-motion-$([Guid]::NewGuid().ToString('N'))"
        $deltaX -= $stepX
        $deltaY -= $stepY
        Start-Sleep -Milliseconds $sleepMs
    }
    # Allow the compositor/client to process the last motion before pressing.
    Start-Sleep -Milliseconds $settleMs
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = $button } }
    ) "$name-down"
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = $button } }
    ) "$name-up"
    Start-Sleep -Milliseconds 150
    $script:lastQmpPointerX = $targetX
    $script:lastQmpPointerY = $targetY
}
function Send-QmpDoubleClick([int]$port, [int]$pointerX, [int]$pointerY,
                             [int]$targetX, [int]$targetY, [string]$name) {
    $deltaX = $targetX - $pointerX
    $deltaY = $targetY - $pointerY
    # Let the previous click's release and any pointer-focus update settle,
    # then absorb a potentially dropped first relative event with a tiny
    # out-and-back warmup before the real movement.
    Start-Sleep -Milliseconds 300
    Send-QmpEvents $port @(
        @{ type = 'rel'; data = @{ axis = 'x'; value = 1 } },
        @{ type = 'rel'; data = @{ axis = 'y'; value = 1 } }
    ) "$name-warmup"
    Start-Sleep -Milliseconds 80
    Send-QmpEvents $port @(
        @{ type = 'rel'; data = @{ axis = 'x'; value = -1 } },
        @{ type = 'rel'; data = @{ axis = 'y'; value = -1 } }
    ) "$name-warmup-cancel"
    Start-Sleep -Milliseconds 80
    while ($deltaX -ne 0 -or $deltaY -ne 0) {
        $stepX = [Math]::Max(-16, [Math]::Min(16, $deltaX))
        $stepY = [Math]::Max(-16, [Math]::Min(16, $deltaY))
        $events = @()
        if ($stepX -ne 0) {
            $events += @{ type = 'rel'; data = @{ axis = 'x'; value = $stepX } }
        }
        if ($stepY -ne 0) {
            $events += @{ type = 'rel'; data = @{ axis = 'y'; value = $stepY } }
        }
        Send-QmpEvents $port $events "$name-motion-$([Guid]::NewGuid().ToString('N'))"
        $deltaX -= $stepX
        $deltaY -= $stepY
        Start-Sleep -Milliseconds 140
    }
    Start-Sleep -Milliseconds 500
    foreach ($click in 1..2) {
        Send-QmpLeftButtonDown $port "$name-$click"
        Start-Sleep -Milliseconds 60
        Send-QmpLeftButtonUp $port "$name-$click"
        Start-Sleep -Milliseconds 80
    }
    Start-Sleep -Milliseconds 150
    $script:lastQmpPointerX = $targetX
    $script:lastQmpPointerY = $targetY
}
function Send-QmpSlowCoordinateClick([int]$port, [int]$pointerX, [int]$pointerY,
                                      [int]$targetX, [int]$targetY, [string]$name) {
    # Large resized surfaces can delay input processing on software QEMU.
    # Keep each axis movement small and allow the compositor to process it.
    $dx = $targetX - $pointerX
    $dy = $targetY - $pointerY
    while ($dx -ne 0 -or $dy -ne 0) {
        $stepX = [Math]::Max(-24, [Math]::Min(24, $dx))
        $stepY = [Math]::Max(-24, [Math]::Min(24, $dy))
        $events = @()
        if ($stepX) { $events += @{ type = 'rel'; data = @{ axis = 'x'; value = $stepX } } }
        if ($stepY) { $events += @{ type = 'rel'; data = @{ axis = 'y'; value = $stepY } } }
        Send-QmpEvents $port $events "$name-motion-$([Guid]::NewGuid().ToString('N'))"
        $dx -= $stepX
        $dy -= $stepY
        Start-Sleep -Milliseconds 180
    }
    Start-Sleep -Milliseconds 700
    Send-QmpLeftClick $port $name
    $script:lastQmpPointerX = $targetX
    $script:lastQmpPointerY = $targetY
}
function Send-QmpFocusSettings([int]$port, [string]$serialLog,
                               [int]$settingsX, [int]$settingsY) {
    $text = Read-SerialLog $serialLog
    $enteredAt = $text.LastIndexOf('Settings keyboard focus entered',
        [StringComparison]::Ordinal)
    $leftAt = $text.LastIndexOf('Settings keyboard focus left',
        [StringComparison]::Ordinal)
    if ($enteredAt -le $leftAt) {
        Send-QmpCoordinateClick $port $script:lastQmpPointerX `
            $script:lastQmpPointerY ($settingsX + 296) `
            ($settingsY + 10) 'settings-exposed-focus'
        $focusDeadline = [DateTime]::UtcNow.AddSeconds(20)
        do {
            Start-Sleep -Milliseconds 250
            $text = Read-SerialLog $serialLog
            $enteredAt = $text.LastIndexOf('Settings keyboard focus entered',
                [StringComparison]::Ordinal)
            $leftAt = $text.LastIndexOf('Settings keyboard focus left',
                [StringComparison]::Ordinal)
        } while ($enteredAt -le $leftAt -and [DateTime]::UtcNow -lt $focusDeadline)
    }
    if ($enteredAt -le $leftAt) {
        throw 'Settings exposed-content click did not transfer keyboard focus.'
    }
    Write-Output 'QMP focused Settings through its exposed client area.'
}
function Send-QmpWorkspaceControlSmoke([int]$port, [int]$pointerX,
                                       [int]$pointerY, [int]$settingsX,
                                       [int]$settingsY, [string]$serialLog) {
    if ($script:lastQmpPointerX -ge 0 -and $script:lastQmpPointerY -ge 0) {
        $pointerX = $script:lastQmpPointerX
        $pointerY = $script:lastQmpPointerY
    }
    Send-QmpFocusSettings $port $serialLog $settingsX $settingsY
    $pointerX = $script:lastQmpPointerX
    $pointerY = $script:lastQmpPointerY
    Send-QmpCoordinateClick $port $pointerX $pointerY `
        ($settingsX + 250) ($settingsY + 37) 'settings-desktop-tab'
    Send-QmpCoordinateClick $port ($settingsX + 250) ($settingsY + 37) `
        ($settingsX + 230) ($settingsY + 94) 'settings-next-window'
    Send-QmpCoordinateClick $port ($settingsX + 230) ($settingsY + 94) `
        ($settingsX + 250) ($settingsY + 122) 'settings-move-next-workspace'
    Send-QmpCoordinateClick $port ($settingsX + 250) ($settingsY + 122) `
        ($settingsX + 80) ($settingsY + 153) 'settings-keyboard-layout'
    Send-QmpCoordinateClick $port ($settingsX + 80) ($settingsY + 153) `
        ($settingsX + 160) ($settingsY + 37) 'settings-apps-tab'
    Write-Output "QMP moved the selected window and opened the Settings apps page at ($settingsX,$settingsY)."
}
function Send-QmpSettingsClipboardTest([int]$port, [int]$settingsX,
                                       [int]$settingsY, [string]$serialLog) {
    Send-QmpFocusSettings $port $serialLog $settingsX $settingsY
    Send-QmpCoordinateClick $port $script:lastQmpPointerX `
        $script:lastQmpPointerY ($settingsX + 160) ($settingsY + 122) `
        'settings-clipboard-clear'
    Send-QmpCoordinateClick $port $script:lastQmpPointerX `
        $script:lastQmpPointerY ($settingsX + 212) ($settingsY + 122) `
        'settings-clipboard-roundtrip'
    Write-Output "QMP cleared the existing Settings selection and ran clipboard controls at ($settingsX,$settingsY)."
}
function Move-QmpPointerToObserved([int]$port, [string]$serialLog,
                                 [int]$targetX, [int]$targetY) {
    $pattern = 'Wayland pointer smoke motion: .*?position=(-?\d+),(-?\d+)'
    for ($attempt = 0; $attempt -lt 100; ++$attempt) {
        $serial = Read-SerialLog $serialLog
        $matches = [regex]::Matches($serial, $pattern)
        $x = if ($matches.Count) { [int]$matches[$matches.Count - 1].Groups[1].Value } else { 0 }
        $y = if ($matches.Count) { [int]$matches[$matches.Count - 1].Groups[2].Value } else { 0 }
        if ($x -eq $targetX -and $y -eq $targetY) { return }
        $axis = if ($x -ne $targetX) { 'x' } else { 'y' }
        $delta = if ($axis -eq 'x') { $targetX - $x } else { $targetY - $y }
        $delta = [Math]::Max(-64, [Math]::Min(64, $delta))
        Send-QmpEvents $port @(@{ type = 'rel'; data = @{ axis = $axis; value = $delta } }) `
            "pointer-observed-$([Guid]::NewGuid().ToString('N'))"
        $deadline = [DateTime]::UtcNow.AddSeconds(8)
        do {
            Start-Sleep -Milliseconds 100
            $serial = Read-SerialLog $serialLog
            $observed = [regex]::Matches($serial, $pattern)
        } while ($observed.Count -le $matches.Count -and [DateTime]::UtcNow -lt $deadline)
        if ($observed.Count -le $matches.Count) {
            throw "Pointer motion on $axis was not observed at ($x,$y)."
        }
    }
    throw "Pointer did not reach ($targetX,$targetY)."
}
function Send-QmpObservedClick([int]$port, [string]$serialLog,
                               [int]$x, [int]$y) {
    Move-QmpPointerToObserved $port $serialLog $x $y
    Send-QmpEvents $port @(@{ type = 'btn'; data = @{ down = $true; button = 'left' } }) `
        "pointer-down-$([Guid]::NewGuid().ToString('N'))"
    Start-Sleep -Milliseconds 250
    Send-QmpEvents $port @(@{ type = 'btn'; data = @{ down = $false; button = 'left' } }) `
        "pointer-up-$([Guid]::NewGuid().ToString('N'))"
}
function Send-QmpPointerSpeedSmoke([int]$port, [int]$settingsX,
                                   [int]$settingsY, [string]$serialLog) {
    Send-QmpObservedClick $port $serialLog ($settingsX + 8) ($settingsY + 8)
    Send-QmpObservedClick $port $serialLog ($settingsX + 250) ($settingsY + 37)
    Send-QmpObservedClick $port $serialLog ($settingsX + 250) ($settingsY + 37)
    Send-QmpObservedClick $port $serialLog ($settingsX + 250) ($settingsY + 37)
    # Page 3 starts at category 21 (MOUSE) in the 50-category directory.
    Send-QmpObservedClick $port $serialLog ($settingsX + 80) ($settingsY + 55)
    Send-QmpObservedClick $port $serialLog ($settingsX + 80) ($settingsY + 130)
    Send-QmpObservedClick $port $serialLog ($settingsX + 80) ($settingsY + 171)
    Start-Sleep -Milliseconds 200
    foreach ($settingKey in @('s', 'b', 'd', 't')) {
        Send-QmpEvents $port @(
            @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = $settingKey } } },
            @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = $settingKey } } }
        ) "settings-pointer-extra-$settingKey"
        Start-Sleep -Milliseconds 150
    }
    # Restore the primary button to left, then exercise the Fluent 2 theme.
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'b' } } },
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'b' } } }
    ) 'settings-primary-restore'
    Start-Sleep -Milliseconds 150
    for ($i = 0; $i -lt 5; ++$i) {
        Send-QmpObservedClick $port $serialLog ($settingsX + 40) ($settingsY + 37)
    }
    Send-QmpObservedClick $port $serialLog ($settingsX + 80) ($settingsY + 104)
    Send-QmpObservedClick $port $serialLog ($settingsX + 80) ($settingsY + 130)
    Send-QmpObservedClick $port $serialLog ($settingsX + 250) ($settingsY + 84)
    Move-QmpPointerToObserved $port $serialLog ($settingsX + 160) ($settingsY + 100)
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'right' } }
    ) 'settings-context-menu-down'
    Start-Sleep -Milliseconds 250
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = 'right' } }
    ) 'settings-context-menu-up'
    Wait-SessionLockMarker $serialLog 'Settings: context menu opened'
    . (Join-Path $PSScriptRoot 'qemu-qmp-screenshot.ps1')
    Save-QemuDisplaySnapshot -Port $port -Path "$serialLog.settings-context.ppm"
    Send-QmpKeyTap $port 'esc' 'settings-context-menu-close'
    Wait-SessionLockMarker $serialLog 'Settings: context menu closed'
    Send-QmpObservedClick $port $serialLog ($settingsX + 80) ($settingsY + 126)
    Move-QmpPointerToObserved $port $serialLog 100 500
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'right' } }
    ) 'settings-desktop-context-acrylic-down'
    Start-Sleep -Milliseconds 250
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = 'right' } }
    ) 'settings-desktop-context-acrylic-up'
    Start-Sleep -Milliseconds 500
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'esc' } } }
    ) 'settings-close-desktop-menu-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'esc' } } }
    ) 'settings-close-desktop-menu-up'
    Start-Sleep -Milliseconds 200
    Send-QmpMetaTap $port 'fluent2-launcher-open'
    Start-Sleep -Milliseconds 500
    Send-QmpMetaTap $port 'fluent2-launcher-close'
    Start-Sleep -Milliseconds 300
    Send-QmpShortcutChord $port 'e'
    Start-Sleep -Milliseconds 1200
    Send-QmpLaunchSearch $port $serialLog 'clock' 'org.os.system.clock'
    Wait-SessionLockMarker $serialLog 'Wayland app: light palette active (Clock)'
    Send-QmpLaunchSearch $port $serialLog 'clipboard' 'org.os.example.clipboard'
    Wait-SessionLockMarker $serialLog 'Wayland app: light palette active (Clipboard Example)'
    Write-Output "QMP changed pointer settings, selected the Fluent 2 theme, opened the desktop menu, opened the launcher and launched File Manager, Clock and Clipboard Example at ($settingsX,$settingsY)."
}
function Get-QmpLauncherItemPosition([int]$width, [int]$height, [int]$count, [int]$index) {
    $bar = if ($height -lt 120) { [Math]::Min($height, 28) } elseif ($height -lt 240) { 36 } else { 48 }
    $dockTop = $height - $bar
    if ($width -ge 640 -and $height -ge 480) {
        $limit = [Math]::Min(4, [Math]::Max(1, [int][Math]::Truncate(($height - $bar - 48 - 28 - 12) / 84))) * 4
        $rows = [int][Math]::Ceiling([Math]::Min($count, $limit) / 4.0)
        $menuHeight = 4 + 48 + 28 + 84 * [Math]::Max(1, $rows)
        $menuY = [Math]::Max(0, $dockTop - $menuHeight - 4)
        if ($index -ge $limit) { throw 'Launcher item is outside the visible grid.' }
        return @{ X = 8 + 8 + ($index % 4) * 126 + 63
                  Y = $menuY + 2 + 48 + 28 + [int][Math]::Truncate($index / 4) * 84 + 42 }
    }
    $limit = [Math]::Max(1, [int][Math]::Truncate(($height - $bar - 48 - 12) / 36))
    $menuHeight = 4 + 48 + [Math]::Max(1, [Math]::Min($count, $limit)) * 36
    $menuY = [Math]::Max(0, $dockTop - $menuHeight - 4)
    $menuWidth = [Math]::Min(360, $width)
    $menuX = if ($width -gt ($menuWidth + 16)) { 8 } else { 0 }
    return @{ X = $menuX + [int][Math]::Truncate($menuWidth / 2)
              Y = $menuY + 2 + 48 + $index * 36 + 18 }
}
function Get-QmpLauncherSearchPosition([int]$width, [int]$height, [int]$count, [int]$index) {
    $bar = if ($height -lt 120) { [Math]::Min($height, 28) } elseif ($height -lt 240) { 36 } else { 48 }
    if ($width -ge 640 -and $height -ge 480) {
        $capacity = [Math]::Min(4, [Math]::Max(1, [int][Math]::Truncate(($height - $bar - 48 - 28 - 12) / 84)))
        $rows = [Math]::Min($capacity, [Math]::Max(1, [int][Math]::Ceiling($count / 4.0)))
        $panel = 4 + 48 + 28 + $rows * 84
        $top = [Math]::Max(0, $height - $bar - 4 - $panel)
        return @{ X = 8 + 260; PinX = 8 + 520 - 24; Y = $top + 2 + 48 + $index * 36 + 18 }
    }
    $limit = [Math]::Max(1, [int][Math]::Truncate(($height - $bar - 48 - 12) / 36))
    $panel = 4 + 48 + [Math]::Max(1, [Math]::Min($count, $limit)) * 36
    $top = [Math]::Max(0, $height - $bar - 4 - $panel)
    $left = if ($width -gt 376) { 8 } else { 0 }
    $menuWidth = [Math]::Min(360, $width)
    return @{ X = $left + [int][Math]::Truncate($menuWidth / 2); PinX = $left + $menuWidth - 24
              Y = $top + 2 + 48 + $index * 36 + 18 }
}
function Send-QmpDockLauncherSmoke([int]$port, [int]$pointerX,
                                  [int]$pointerY, [int]$screenWidth,
                                  [int]$screenHeight, [int]$row = 1) {
    $barHeight = if ($screenHeight -lt 120) {
        if ($screenHeight -lt 32) { $screenHeight } else { 28 }
    } elseif ($screenHeight -lt 240) { 36 } else { 48 }
    $dockTop = $screenHeight - $barHeight
    $launcherX = if ($screenWidth -ge 120) { 32 } elseif ($screenWidth -ge 48) { 16 } else { [int][Math]::Truncate($screenWidth / 2) }
    $launcherY = $dockTop + [int][Math]::Truncate($barHeight / 2)
    Send-QmpCoordinateClick $port $pointerX $pointerY $launcherX $launcherY 'dock-launcher-open'

    $position = Get-QmpLauncherItemPosition $screenWidth $screenHeight $appCatalogCount $row
    $itemX = $position.X; $itemY = $position.Y
    Send-QmpCoordinateClick $port $launcherX $launcherY $itemX $itemY "dock-launcher-row-$row"
    Write-Output "QMP opened the OS Dock launcher and selected row $row at ($itemX,$itemY)."
}
function Send-QmpDockLauncherKeyboardSmoke([int]$port) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'meta_l' } } }
    ) 'dock-launcher-meta-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'spc' } } }
    ) 'dock-launcher-space-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'spc' } } },
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'meta_l' } } }
    ) 'dock-launcher-hotkey-up'
    foreach ($key in @('down', 'right')) {
        Start-Sleep -Milliseconds 100
        Send-QmpEvents $port @(
            @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = $key } } }
        ) "dock-launcher-$key"
        Start-Sleep -Milliseconds 100
        Send-QmpEvents $port @(
            @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = $key } } }
        ) "dock-launcher-$key-up"
    }
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'ret' } } }
    ) 'dock-launcher-enter-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'ret' } } }
    ) 'dock-launcher-enter-up'
    Write-Output 'QMP opened the OS Dock with Super+Space and selected Hello OS by keyboard.'
}
function Send-QmpDockLauncherEscapeSmoke([int]$port) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'meta_l' } } }
    ) 'dock-launcher-escape-meta-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'spc' } } }
    ) 'dock-launcher-escape-space-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'spc' } } },
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'meta_l' } } }
    ) 'dock-launcher-escape-hotkey-up'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'esc' } } }
    ) 'dock-launcher-escape-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'esc' } } }
    ) 'dock-launcher-escape-up'
    Write-Output 'QMP reopened the OS Dock with Super+Space and dismissed it with Escape.'
}
function Send-QmpWheelSmoke([int]$port) {
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'wheel-up' } }
    ) 'wheel-up-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = 'wheel-up' } }
    ) 'wheel-up-release'
    Write-Output 'QMP injected a vertical wheel-up event.'
}
function Send-QmpUsbHidMouseSmoke([int]$port) {
    # QEMU's usb-mouse has five buttons, a vertical wheel, and no horizontal
    # axis. The profile boots with -machine q35,i8042=off, so the USB mouse is
    # the only input handler of its kind and a QMP event cannot be satisfied by
    # the PS/2 mouse. device=video0 is still passed to match the keyboard
    # routing used by the USB keyboard.
    Send-QmpEvents $port @(
        @{ type = 'rel'; data = @{ axis = 'x'; value = 96 } },
        @{ type = 'rel'; data = @{ axis = 'y'; value = -96 } }
    ) 'usb-hid-mouse-motion' 'video0'
    Start-Sleep -Milliseconds 300
    foreach ($button in @('left', 'right', 'middle', 'side', 'extra')) {
        Send-QmpEvents $port @(
            @{ type = 'btn'; data = @{ down = $true; button = $button } }
        ) "usb-hid-mouse-$button-down" 'video0'
        Start-Sleep -Milliseconds 180
        Send-QmpEvents $port @(
            @{ type = 'btn'; data = @{ down = $false; button = $button } }
        ) "usb-hid-mouse-$button-up" 'video0'
        Start-Sleep -Milliseconds 140
    }
    foreach ($wheel in @('wheel-up', 'wheel-down')) {
        Send-QmpEvents $port @(
            @{ type = 'btn'; data = @{ down = $true; button = $wheel } }
        ) "usb-hid-mouse-$wheel-down" 'video0'
        Start-Sleep -Milliseconds 160
        Send-QmpEvents $port @(
            @{ type = 'btn'; data = @{ down = $false; button = $wheel } }
        ) "usb-hid-mouse-$wheel-up" 'video0'
        Start-Sleep -Milliseconds 160
    }
    Write-Output 'QMP injected motion, left/right/middle/side/extra clicks, and wheel up/down through the x86-64 USB mouse console.'
}
function Send-QmpExplorerSmoke([int]$port) {
    foreach ($button in @('side', 'extra')) {
        Send-QmpEvents $port @(
            @{ type = 'btn'; data = @{ down = $true; button = $button } }
        ) "explorer-$button-down"
        Start-Sleep -Milliseconds 80
        Send-QmpEvents $port @(
            @{ type = 'btn'; data = @{ down = $false; button = $button } }
        ) "explorer-$button-up"
        Start-Sleep -Milliseconds 80
    }
    foreach ($button in @('wheel-left', 'wheel-right')) {
        Send-QmpEvents $port @(
            @{ type = 'btn'; data = @{ down = $true; button = $button } }
        ) "explorer-$button-down"
        Start-Sleep -Milliseconds 80
        Send-QmpEvents $port @(
            @{ type = 'btn'; data = @{ down = $false; button = $button } }
        ) "explorer-$button-up"
        Start-Sleep -Milliseconds 80
    }
    Write-Output 'QMP injected Explorer side/extra buttons and left/right wheel events.'
}
function Send-QmpClipboardFocusClick([int]$port) {
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'left' } }
    ) 'clipboard-consumer-down'
    Start-Sleep -Milliseconds 200
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = 'left' } }
    ) 'clipboard-consumer-up'
    Write-Output 'QMP focused the clipboard consumer window.'
}
function Send-QmpClipboardSourceFocus([int]$port, [int]$dx, [int]$dy) {
    Send-QmpEvents $port @(
        @{ type = 'rel'; data = @{ axis = 'x'; value = $dx } },
        @{ type = 'rel'; data = @{ axis = 'y'; value = $dy } }
    ) 'clipboard-source-serial-motion'
    Start-Sleep -Milliseconds 160
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'left' } }
    ) 'clipboard-source-serial-down'
    Start-Sleep -Milliseconds 160
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = 'left' } }
    ) 'clipboard-source-serial-up'
    Write-Output 'QMP created a fresh clipboard-selection input serial.'
}
function Send-QmpClipboardRestore([int]$port, [int]$dx, [int]$dy) {
    Send-QmpEvents $port @(
        @{ type = 'rel'; data = @{ axis = 'x'; value = $dx } },
        @{ type = 'rel'; data = @{ axis = 'y'; value = $dy } }
    ) 'clipboard-source-motion'
    Start-Sleep -Milliseconds 200
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'left' } }
    ) 'clipboard-source-down'
    Start-Sleep -Milliseconds 200
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = 'left' } }
    ) 'clipboard-source-up'
    Write-Output 'QMP restored focus to the clipboard source window.'
}
function Send-QmpRelativeMove([int]$port, [int]$dx, [int]$dy,
                              [string]$name) {
    $remainingX = $dx
    $remainingY = $dy
    $step = 0
    while ($remainingX -ne 0 -or $remainingY -ne 0) {
        $stepX = [Math]::Max(-100, [Math]::Min(100, $remainingX))
        $stepY = [Math]::Max(-100, [Math]::Min(100, $remainingY))
        $events = @()
        if ($stepX -ne 0) {
            $events += @{ type = 'rel'; data = @{ axis = 'x'; value = $stepX } }
        }
        if ($stepY -ne 0) {
            $events += @{ type = 'rel'; data = @{ axis = 'y'; value = $stepY } }
        }
        Send-QmpEvents $port $events "$name-motion-$step"
        $remainingX -= $stepX
        $remainingY -= $stepY
        $step++
        Start-Sleep -Milliseconds 120
    }
}
function Send-QmpPointerMove([int]$port, [int]$pointerX, [int]$pointerY,
                             [int]$targetX, [int]$targetY, [string]$name,
                             [int]$stepSize = 100, [int]$sleepMs = 100,
                             [int]$settleMs = 300) {
    if ($stepSize -le 0) { $stepSize = 100 }
    $deltaX = $targetX - $pointerX
    $deltaY = $targetY - $pointerY
    while ($deltaX -ne 0 -or $deltaY -ne 0) {
        $stepX = [Math]::Max(-$stepSize, [Math]::Min($stepSize, $deltaX))
        $stepY = [Math]::Max(-$stepSize, [Math]::Min($stepSize, $deltaY))
        $events = @()
        if ($stepX -ne 0) {
            $events += @{ type = 'rel'; data = @{ axis = 'x'; value = $stepX } }
        }
        if ($stepY -ne 0) {
            $events += @{ type = 'rel'; data = @{ axis = 'y'; value = $stepY } }
        }
        Send-QmpEvents $port $events "$name-motion-$([Guid]::NewGuid().ToString('N'))"
        $deltaX -= $stepX
        $deltaY -= $stepY
        Start-Sleep -Milliseconds $sleepMs
    }
    Start-Sleep -Milliseconds $settleMs
    $script:lastQmpPointerX = $targetX
    $script:lastQmpPointerY = $targetY
}
function Send-QmpWheelButton([int]$port, [string]$button, [string]$name) {
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = $button } }
    ) "$name-down"
    Start-Sleep -Milliseconds 80
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = $button } }
    ) "$name-up"
    Start-Sleep -Milliseconds 120
}
function Get-SettingsWindowBounds([string]$path) {
    $text = Read-SerialLog $path
    $boundsMatches = [regex]::Matches($text,
        'Desktop Session: auto-activated instance \d+ window \d+ \(System Settings\) bounds x=(-?\d+) y=(-?\d+) width=(\d+) height=(\d+)')
    if (-not $boundsMatches.Count) {
        throw "System Settings window bounds were not logged in $path"
    }
    $match = $boundsMatches[$boundsMatches.Count - 1]
    return [pscustomobject]@{
        X = [int]$match.Groups[1].Value
        Y = [int]$match.Groups[2].Value
        Width = [int]$match.Groups[3].Value
        Height = [int]$match.Groups[4].Value
    }
}
function Get-FileManagerWindowBounds([string]$path) {
    $text = Read-SerialLog $path
    $boundsMatches = [regex]::Matches($text,
        'Desktop Session: auto-activated instance \d+ window \d+ \(File Manager\) bounds x=(-?\d+) y=(-?\d+) width=(\d+) height=(\d+)')
    if (-not $boundsMatches.Count) {
        throw "File Manager window bounds were not logged in $path"
    }
    $match = $boundsMatches[$boundsMatches.Count - 1]
    return [pscustomobject]@{
        X = [int]$match.Groups[1].Value
        Y = [int]$match.Groups[2].Value
        Width = [int]$match.Groups[3].Value
        Height = [int]$match.Groups[4].Value
    }
}
function Get-SettingsModernNavScroll([string]$path) {
    $text = Read-SerialLog $path
    $scrollMatches = [regex]::Matches($text,
        'Settings modern nav scroll=(\d+)')
    if (-not $scrollMatches.Count) { return -1 }
    return [int]$scrollMatches[$scrollMatches.Count - 1].Groups[1].Value
}
function Save-SettingsModernWindowSnapshot([int]$port, [string]$pathPrefix,
                                           [string]$suffix, [int]$x, [int]$y,
                                           [int]$width, [int]$height) {
    . (Join-Path $PSScriptRoot 'qemu-qmp-screenshot.ps1')
    $full = "$pathPrefix.$suffix.ppm"
    $window = "$pathPrefix.$suffix-window.ppm"
    Save-QemuDisplaySnapshot -Port $port -Path $full
    $crop = Join-Path $PSScriptRoot '..\tests\settings_modern_window_snapshot.py'
    & python $crop $full $window $x $y $width $height
    if ($LASTEXITCODE) {
        throw "Modern Settings window crop failed for $window"
    }
    Write-Output "Modern Settings screenshot: $window (full display $full)"
}
function Send-QmpPointerHome([int]$port, [int]$width, [int]$height,
                             [string]$name) {
    if ($width -le 0 -or $height -le 0) { throw 'Pointer home needs a valid screen size.' }
    # Saturate at the top-left corner to remove accumulated relative-motion drift.
    Send-QmpRelativeMove $port (-3 * $width) (-3 * $height) $name
    Start-Sleep -Milliseconds 400
    $script:lastQmpPointerX = 0
    $script:lastQmpPointerY = 0
}
function Send-QmpLeftButtonDown([int]$port, [string]$name) {
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'left' } }
    ) "$name-down"
}
function Send-QmpLeftButtonUp([int]$port, [string]$name) {
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = 'left' } }
    ) "$name-up"
}
function Send-QmpLeftClick([int]$port, [string]$name) {
    Send-QmpLeftButtonDown $port $name
    Start-Sleep -Milliseconds 160
    Send-QmpLeftButtonUp $port $name
}
function Send-QmpDragDropSmoke([int]$port, [int]$startDx, [int]$startDy,
                               [int]$targetDx, [int]$targetDy, [string]$serialLog) {
    Send-QmpRelativeMove $port $startDx $startDy 'dnd-source'
    Start-Sleep -Milliseconds 160
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'left' } }
    ) 'dnd-source-button-down'
    Start-Sleep -Milliseconds 400
    Send-QmpRelativeMove $port $targetDx $targetDy 'dnd-target'
    Start-Sleep -Milliseconds 120
    Send-QmpEvents $port @(
        @{ type = 'rel'; data = @{ axis = 'x'; value = 2 } },
        @{ type = 'rel'; data = @{ axis = 'y'; value = 2 } }
    ) 'dnd-target-in-window-motion'
    $deadline = [DateTime]::UtcNow.AddSeconds(30)
    $accepted = $false
    try {
        while ([DateTime]::UtcNow -lt $deadline) {
            if ((Read-SerialLog $serialLog).Contains('Wayland DnD target accepted COPY')) {
                $accepted = $true
                break
            }
            Start-Sleep -Milliseconds 100
        }
    } finally {
        Send-QmpEvents $port @(
            @{ type = 'btn'; data = @{ down = $false; button = 'left' } }
        ) 'dnd-target-button-up'
    }
    if (-not $accepted) { throw 'The Wayland drag target did not accept COPY.' }
    $deadline = [DateTime]::UtcNow.AddSeconds(30)
    while (-not (Read-SerialLog $serialLog).Contains('Wayland DnD source focus restore ready')) {
        if ([DateTime]::UtcNow -ge $deadline) { throw 'Wayland drag restore did not start.' }
        Start-Sleep -Milliseconds 100
    }
    Send-QmpRelativeMove $port (-$targetDx) (-$targetDy) 'dnd-source-restore'
    $deadline = [DateTime]::UtcNow.AddSeconds(30)
    while (-not (Read-SerialLog $serialLog).Contains('Wayland DnD source pointer arrived')) {
        if ([DateTime]::UtcNow -ge $deadline) { throw 'Wayland drag source pointer did not arrive.' }
        Start-Sleep -Milliseconds 100
    }
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'left' } }
    ) 'dnd-source-restore-down'
    Start-Sleep -Milliseconds 800
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = 'left' } }
    ) 'dnd-source-restore-up'
    $deadline = [DateTime]::UtcNow.AddSeconds(30)
    while (-not (Read-SerialLog $serialLog).Contains('Wayland DnD pointer focus restored PASS')) {
        if ([DateTime]::UtcNow -ge $deadline) { throw 'Wayland drag source focus was not restored.' }
        Start-Sleep -Milliseconds 100
    }
    Send-QmpEvents $port @(
        @{ type = 'rel'; data = @{ axis = 'x'; value = (-$startDx) } },
        @{ type = 'rel'; data = @{ axis = 'y'; value = (-$startDy) } }
    ) 'dnd-original-pointer-restore'
    Write-Output 'QMP injected a Wayland drag-and-drop gesture and restored source focus.'
}
function Send-QmpMoveSmoke([int]$port) {
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'left' } }
    ) 'move-button-down'
    Start-Sleep -Milliseconds 200
    Send-QmpEvents $port @(
        @{ type = 'rel'; data = @{ axis = 'x'; value = 35 } },
        @{ type = 'rel'; data = @{ axis = 'y'; value = 24 } }
    ) 'move-drag'
    Start-Sleep -Milliseconds 200
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = 'left' } }
    ) 'move-button-up'
    Write-Output 'QMP injected an xdg_toplevel drag.'
}
function Send-QmpResizeSmoke([int]$port) {
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'left' } }
    ) 'resize-button-down'
    Start-Sleep -Milliseconds 200
    Send-QmpEvents $port @(
        @{ type = 'rel'; data = @{ axis = 'x'; value = 40 } },
        @{ type = 'rel'; data = @{ axis = 'y'; value = 30 } }
    ) 'resize-drag'
    Start-Sleep -Milliseconds 200
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = 'left' } }
    ) 'resize-button-up'
    Write-Output 'QMP injected an xdg_toplevel resize drag.'
}
function Send-QmpSubsurfacePointerSmoke([int]$port, [int]$pointerX,
                                        [int]$pointerY, [int]$targetX,
                                        [int]$targetY) {
    $deltaX = $targetX - $pointerX
    $deltaY = $targetY - $pointerY
    $step = 0
    while ($deltaX -ne 0 -or $deltaY -ne 0) {
        $stepX = [Math]::Max(-100, [Math]::Min(100, $deltaX))
        $stepY = [Math]::Max(-100, [Math]::Min(100, $deltaY))
        $events = @()
        if ($stepX -ne 0) {
            $events += @{ type = 'rel'; data = @{ axis = 'x'; value = $stepX } }
        }
        if ($stepY -ne 0) {
            $events += @{ type = 'rel'; data = @{ axis = 'y'; value = $stepY } }
        }
        Send-QmpEvents $port $events "subsurface-pointer-motion-$step"
        $deltaX -= $stepX
        $deltaY -= $stepY
        $step++
        Start-Sleep -Milliseconds 120
    }
    Write-Output "QMP moved the pointer from $pointerX,$pointerY into subsurface $targetX,$targetY."
}
function Send-QmpDecorationCloseSmoke([int]$port, [int]$pointerX,
                                      [int]$pointerY, [int]$targetX,
                                      [int]$targetY) {
    $deltaX = $targetX - $pointerX
    $deltaY = $targetY - $pointerY
    $step = 0
    while ($deltaX -ne 0 -or $deltaY -ne 0) {
        $stepX = [Math]::Max(-100, [Math]::Min(100, $deltaX))
        $stepY = [Math]::Max(-100, [Math]::Min(100, $deltaY))
        $events = @()
        if ($stepX -ne 0) {
            $events += @{ type = 'rel'; data = @{ axis = 'x'; value = $stepX } }
        }
        if ($stepY -ne 0) {
            $events += @{ type = 'rel'; data = @{ axis = 'y'; value = $stepY } }
        }
        Send-QmpEvents $port $events "decoration-close-motion-$step"
        $deltaX -= $stepX
        $deltaY -= $stepY
        $step++
        Start-Sleep -Milliseconds 120
    }
    Start-Sleep -Milliseconds 160
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'left' } }
    ) 'decoration-close-down'
    Start-Sleep -Milliseconds 120
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = 'left' } }
    ) 'decoration-close-up'
    Write-Output "QMP clicked the OS decoration close control at $targetX,$targetY."
}
function Send-QmpPopupDismiss([int]$port) {
    Send-QmpEvents $port @(
        @{ type = 'rel'; data = @{ axis = 'x'; value = 250 } },
        @{ type = 'rel'; data = @{ axis = 'y'; value = 200 } }
    ) 'popup-outside-motion'
    Start-Sleep -Milliseconds 200
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $true; button = 'left' } }
    ) 'popup-outside-button-down'
    Start-Sleep -Milliseconds 200
    Send-QmpEvents $port @(
        @{ type = 'btn'; data = @{ down = $false; button = 'left' } }
    ) 'popup-outside-button-up'
    Write-Output 'QMP injected an outside click to dismiss the grabbed popup.'
}
function Send-QmpKeyboardSmoke([int]$port) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'a' } } }
    ) 'key-down'
    Start-Sleep -Milliseconds 200
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'a' } } }
    ) 'key-up'
    Write-Output 'QMP injected the A key press/release.'
}
function Send-QmpComposeSmoke([int]$port) {
    Send-QmpKeyTap $port 'compose' 'text-compose-start'
    Send-QmpKeyTap $port 'apostrophe' 'text-compose-acute'
    Send-QmpKeyTap $port 'e' 'text-compose-e'
    Write-Output 'QMP injected Compose, apostrophe, and E for the text-input smoke.'
}
function Send-QmpKeyTap([int]$port, [string]$qcode, [string]$label,
                        [switch]$PressOnly) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = $qcode } } }
    ) "$label-down"
    if ($PressOnly) { return }
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = $qcode } } }
    ) "$label-up"
    Start-Sleep -Milliseconds 100
}
function Wait-FileManagerMarker([string]$path, [string]$marker, [int]$count = 1,
                                [int]$timeoutSeconds = 20, [bool]$allowCollision = $false) {
    $until = [DateTime]::UtcNow.AddSeconds($timeoutSeconds)
    while ([DateTime]::UtcNow -lt $until) {
        $text = Read-SerialLog $path
        if ([regex]::Matches($text, [regex]::Escape($marker)).Count -ge $count) { return }
        $failureText = $text
        if ($allowCollision) {
            $failureText = $failureText.Replace(
                'File Manager: transfer paste FAIL (errno=17 cleanup=0)', '')
        }
        if ($marker -eq 'File Manager: transfer paste PASS' -and
            $failureText.Contains('File Manager: transfer paste FAIL')) {
            throw "File transfer failed; inspect $path"
        }
        if ($text.Contains('File Manager: operation') -and
            $text -match 'File Manager: operation \d+ FAIL') {
            throw "File Manager operation failed; inspect $path"
        }
        Start-Sleep -Milliseconds 200
    }
    throw "Timed out waiting for $marker in $path"
}
function Send-QmpFileManagerLaunch([int]$port) {
    $launchKey = if ($ShortcutEditorResumeTest) { 'f1' } else { 'spc' }
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'meta_l' } } },
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = $launchKey } } }
    ) 'file-manager-launch-down'
    Start-Sleep -Milliseconds 120
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = $launchKey } } },
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'meta_l' } } }
    ) 'file-manager-launch-up'
    Start-Sleep -Milliseconds 200
    # Search by name so the test works with either the grid or compact list.
    foreach ($key in @('f', 'i', 'l', 'e')) { Send-QmpKeyTap $port $key 'file-manager-search' }
    Send-QmpKeyTap $port 'ret' 'file-manager-launch'
}
function Wait-SessionLockMarker([string]$path, [string]$marker, [int]$count = 1) {
    $until = [DateTime]::UtcNow.AddSeconds(180)
    while ([DateTime]::UtcNow -lt $until) {
        $text = Read-SerialLog $path
        if ([regex]::Matches($text, [regex]::Escape($marker)).Count -ge $count) { return }
        if ($text.Contains('KERNEL PANIC')) { throw "Kernel panic; inspect $path" }
        Start-Sleep -Milliseconds 200
    }
    throw "Timed out waiting for $marker in $path"
}
function Wait-SessionLockRegex([string]$path, [string]$pattern, [int]$count = 1) {
    $until = [DateTime]::UtcNow.AddSeconds(180)
    while ([DateTime]::UtcNow -lt $until) {
        $text = Read-SerialLog $path
        if ($text.Contains('KERNEL PANIC')) { throw "Kernel panic; inspect $path" }
        if ([regex]::Matches($text, $pattern).Count -ge $count) { return }
        Start-Sleep -Milliseconds 200
    }
    throw "Timed out waiting for regex '$pattern' in $path"
}
function Send-QmpSessionLock([int]$port) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'meta_l' } } },
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'l' } } }
    ) 'session-lock-down'
    Start-Sleep -Milliseconds 120
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'l' } } },
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'meta_l' } } }
    ) 'session-lock-up'
}
function Send-QmpShortcutChord([int]$port, [string]$key) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'meta_l' } } },
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = $key } } }
    ) 'shortcut-chord-down'
    Start-Sleep -Milliseconds 120
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = $key } } },
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'meta_l' } } }
    ) 'shortcut-chord-up'
}
function Send-QmpCtrlTap([int]$port, [string]$key, [string]$label) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'ctrl' } } },
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = $key } } }
    ) "$label-down"
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = $key } } },
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'ctrl' } } }
    ) "$label-up"
    Start-Sleep -Milliseconds 100
}
function Send-QmpCtrlAltSpace([int]$port) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'ctrl' } } },
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'alt' } } },
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'spc' } } }
    ) 'input-language-switch-down'
    Start-Sleep -Milliseconds 120
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'spc' } } },
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'alt' } } },
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'ctrl' } } }
    ) 'input-language-switch-up'
    Start-Sleep -Milliseconds 200
}
function Send-QmpCtrlSpace([int]$port) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'ctrl' } } },
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'spc' } } }
    ) 'input-method-ctrl-space-down'
    Start-Sleep -Milliseconds 120
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'spc' } } },
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'ctrl' } } }
    ) 'input-method-ctrl-space-up'
    Start-Sleep -Milliseconds 200
}
function Send-QmpShiftTap([int]$port, [string]$key, [string]$label) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'shift' } } },
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = $key } } }
    ) "$label-down"
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = $key } } },
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'shift' } } }
    ) "$label-up"
    Start-Sleep -Milliseconds 100
}
function Send-QmpMetaTap([int]$port, [string]$name) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'meta_l' } } }
    ) "$name-down"
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'meta_l' } } }
    ) "$name-up"
    Start-Sleep -Milliseconds 150
}
function Test-QmpWindowsKeyLauncher([int]$port, [string]$path) {
    $before = Read-SerialLog $path
    $openedBefore = ([regex]::Matches($before, 'Global shortcut launcher opened')).Count
    $closedBefore = ([regex]::Matches($before, 'Global shortcut launcher closed')).Count
    Send-QmpMetaTap $port 'windows-key-open'
    Wait-SessionLockMarker $path 'Wayland Windows key tap toggled launcher'
    Wait-SessionLockMarker $path 'Global shortcut launcher opened' ($openedBefore + 1)
    Send-QmpMetaTap $port 'windows-key-close'
    Wait-SessionLockMarker $path 'Wayland Windows key tap toggled launcher' 2
    Wait-SessionLockMarker $path 'Global shortcut launcher closed' ($closedBefore + 1)
    # A chord's Meta release must not act like a bare Windows-key tap.
    Send-QmpShortcutChord $port 'spc'
    Wait-SessionLockMarker $path 'Global shortcut launcher opened' ($openedBefore + 2)
    Start-Sleep -Milliseconds 500
    $after = Read-SerialLog $path
    if (([regex]::Matches($after,
            'Wayland Windows key tap toggled launcher')).Count -ne 2) {
        throw 'Meta+Space unexpectedly triggered the Windows key tap action.'
    }
    if (([regex]::Matches($after,
            'Global shortcut launcher closed')).Count -ne ($closedBefore + 1)) {
        throw 'Meta+Space closed the launcher on Meta release.'
    }
    Write-Output 'Windows key tap launcher toggle PASS.'
}
function Test-QmpSettingsShortcut([int]$port, [string]$path) {
    $before = Read-SerialLog $path
    $launchedBefore = ([regex]::Matches($before,
        'Global shortcut Settings launched')).Count
    $managerBefore = ([regex]::Matches($before,
        [regex]::Escape('app-manager: launched org.os.system.settings instance'))).Count
    $focusBefore = ([regex]::Matches($before,
        'Settings keyboard focus entered')).Count
    Send-QmpShortcutChord $port 'i'
    Wait-SessionLockMarker $path 'Global shortcut Settings launched' ($launchedBefore + 1)
    Wait-SessionLockMarker $path 'app-manager: launched org.os.system.settings instance' ($managerBefore + 1)
    Wait-SessionLockMarker $path 'Settings keyboard focus entered' ($focusBefore + 1)
    Write-Output 'Settings shortcut (Meta+I) PASS.'
}
function Test-QmpSettingsModern([int]$port, [string]$path) {
    . (Join-Path $PSScriptRoot 'qemu-qmp-screenshot.ps1')
    $serial = Read-SerialLog $path
    $screen = [regex]::Match($serial,
        'Wayland compositor service ready at /os-wayland-0 width=(\d+) height=(\d+)')
    if (-not $screen.Success) {
        throw "Modern Settings test could not read the screen size from $path"
    }
    $screenWidth = [int]$screen.Groups[1].Value
    $screenHeight = [int]$screen.Groups[2].Value

    Wait-SessionLockMarker $path 'Desktop shortcut Settings default added slot=' 1
    $firstRunLog = Read-SerialLog $path
    $firstRun = [regex]::Match($firstRunLog,
        'Desktop shortcut Settings default added slot=(\d+)')
    if (-not $firstRun.Success) {
        throw 'The first-run Settings desktop shortcut marker was invalid.'
    }
    $settingsSlot = [int]$firstRun.Groups[1].Value
    Save-QemuDisplaySnapshot -Port $port -Path "$path.settings-modern-desktop.ppm"
    Write-Output "Modern Settings first-run desktop icon present at slot $settingsSlot; snapshot $path.settings-modern-desktop.ppm"

    $before = Read-SerialLog $path
    $launchedBefore = ([regex]::Matches($before, 'Global shortcut Settings launched')).Count
    $managerBefore = ([regex]::Matches($before,
        [regex]::Escape('app-manager: launched org.os.system.settings instance'))).Count
    $focusBefore = ([regex]::Matches($before, 'Settings keyboard focus entered')).Count
    $modernBefore = ([regex]::Matches($before, 'Settings modern UI ready:')).Count
    $firstFrameBefore = ([regex]::Matches($before,
        'Settings modern first frame:')).Count
    $boundsBefore = ([regex]::Matches($before,
        'Desktop Session: auto-activated instance \d+ window \d+ \(System Settings\) bounds')).Count
    Send-QmpShortcutChord $port 'i'
    Wait-SessionLockMarker $path 'Global shortcut Settings launched' ($launchedBefore + 1)
    Wait-SessionLockMarker $path 'app-manager: launched org.os.system.settings instance' ($managerBefore + 1)
    Wait-SessionLockMarker $path 'Settings keyboard focus entered' ($focusBefore + 1)
    Wait-SessionLockMarker $path 'Settings modern UI ready:' ($modernBefore + 1)
    Wait-SessionLockMarker $path 'Settings modern first frame:' ($firstFrameBefore + 1)
    Wait-SessionLockRegex $path 'Desktop Session: auto-activated instance \d+ window \d+ \(System Settings\) bounds x=-?\d+ y=-?\d+ width=\d+ height=\d+' ($boundsBefore + 1)

    $current = Read-SerialLog $path
    $modern = [regex]::Match($current,
        'Settings modern UI ready: window=(\d+)x(\d+) layout=(two-pane|single-pane)')
    if (-not $modern.Success -or
        [int]$modern.Groups[1].Value -ne 960 -or
        [int]$modern.Groups[2].Value -ne 620 -or
        $modern.Groups[3].Value -ne 'two-pane') {
        throw 'Modern Settings did not start as a 960x620 two-pane window.'
    }
    $firstFrame = [regex]::Match($current,
        'Settings modern first frame: nav_scroll=(\d+) selected=(\d+)')
    if (-not $firstFrame.Success -or
        [int]$firstFrame.Groups[1].Value -ne 600 -or
        [int]$firstFrame.Groups[2].Value -ne 0) {
        throw "Modern Settings first frame did not select Display at nav_scroll 600: $($firstFrame.Value)"
    }
    $bounds = Get-SettingsWindowBounds $path
    if ($bounds.Width -ne 960 -or $bounds.Height -ne 620) {
        throw "Modern Settings window bounds were $($bounds.Width)x$($bounds.Height), expected 960x620."
    }
    $launches = [regex]::Matches($current,
        'app-manager: launched org\.os\.system\.settings instance (\d+)')
    if (-not $launches.Count) {
        throw 'The Settings app-manager launch did not report an instance id.'
    }
    $settingsInstance = [int]$launches[$launches.Count - 1].Groups[1].Value
    Save-SettingsModernWindowSnapshot $port $path 'settings-modern-launch' $bounds.X $bounds.Y $bounds.Width $bounds.Height

    # The host layout test locks these local coordinates: at 960x620 the
    # initially selected Display row starts with nav_scroll=600, and scroll
    # 824 places the Theme row at y=528..584.  Drive the wheel against the
    # app's runtime scroll markers so a dropped QMP wheel event is retried
    # instead of silently clicking the wrong navigation row.
    Send-QmpPointerHome $port $screenWidth $screenHeight 'settings-modern-home'
    Send-QmpPointerMove $port $script:lastQmpPointerX $script:lastQmpPointerY ($bounds.X + 200) ($bounds.Y + 300) 'settings-modern-nav-hover'
    Start-Sleep -Milliseconds 500
    $targetScroll = 824
    $wheelEvents = 0
    $wheelDeadline = [DateTime]::UtcNow.AddSeconds(60)
    while ($wheelEvents -lt 48 -and [DateTime]::UtcNow -lt $wheelDeadline) {
        $scroll = Get-SettingsModernNavScroll $path
        if ($scroll -lt 0) {
            throw 'Modern Settings did not publish a navigation scroll marker.'
        }
        if ($scroll -eq $targetScroll) {
            # Let any already-queued axis event settle before deciding that
            # the target is stable.
            Start-Sleep -Milliseconds 400
            if ((Get-SettingsModernNavScroll $path) -eq $targetScroll) { break }
            $scroll = Get-SettingsModernNavScroll $path
        }
        $button = if ($scroll -lt $targetScroll) { 'wheel-down' } else { 'wheel-up' }
        $markerCount = ([regex]::Matches((Read-SerialLog $path),
            'Settings modern nav scroll=')).Count
        Send-QmpWheelButton $port $button "settings-modern-wheel-$wheelEvents"
        $wheelEvents++
        $markerDeadline = [DateTime]::UtcNow.AddSeconds(2)
        while ([DateTime]::UtcNow -lt $markerDeadline) {
            $markerCountNow = ([regex]::Matches((Read-SerialLog $path),
                'Settings modern nav scroll=')).Count
            if ($markerCountNow -gt $markerCount) { break }
            Start-Sleep -Milliseconds 100
        }
    }
    $finalScroll = Get-SettingsModernNavScroll $path
    if ($finalScroll -ne $targetScroll) {
        throw "Modern Settings nav wheel target $targetScroll was not reached (scroll=$finalScroll, events=$wheelEvents)."
    }
    Write-Output "Modern Settings nav wheel PASS: scroll=$finalScroll after $wheelEvents wheel events."
    $themeBefore = ([regex]::Matches((Read-SerialLog $path),
        'Settings category opened index=4 page=16')).Count
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY ($bounds.X + 128) ($bounds.Y + 556) 'settings-modern-theme-click'
    Wait-SessionLockMarker $path 'Settings category opened index=4 page=16' ($themeBefore + 1)
    Start-Sleep -Milliseconds 400
    Save-SettingsModernWindowSnapshot $port $path 'settings-modern-theme' $bounds.X $bounds.Y $bounds.Width $bounds.Height

    $displayBefore = ([regex]::Matches((Read-SerialLog $path),
        'Settings category opened index=0 page=9')).Count
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY ($bounds.X + 179) ($bounds.Y + 116) 'settings-modern-search-click'
    foreach ($key in @('d', 'i', 's', 'p', 'l', 'a', 'y')) {
        Send-QmpKeyTap $port $key 'settings-modern-search'
    }
    Send-QmpKeyTap $port 'ret' 'settings-modern-search-enter'
    Wait-SessionLockMarker $path 'Settings category opened index=0 page=9' ($displayBefore + 1)
    Start-Sleep -Milliseconds 400
    Save-SettingsModernWindowSnapshot $port $path 'settings-modern-display' $bounds.X $bounds.Y $bounds.Width $bounds.Height

    Send-QmpAltF4 $port
    Wait-SessionLockMarker $path "Wayland app window surface resource reclaimed instance=$settingsInstance" 1
    Start-Sleep -Milliseconds 500

    $afterClose = Read-SerialLog $path
    $launchCountBefore = ([regex]::Matches($afterClose,
        'app-manager: launched org\.os\.system\.settings instance')).Count
    $focusBefore = ([regex]::Matches($afterClose, 'Settings keyboard focus entered')).Count
    $modernBefore = ([regex]::Matches($afterClose, 'Settings modern UI ready:')).Count
    $firstFrameBefore = ([regex]::Matches($afterClose,
        'Settings modern first frame:')).Count
    $boundsBefore = ([regex]::Matches($afterClose,
        'Desktop Session: auto-activated instance \d+ window \d+ \(System Settings\) bounds')).Count
    $entryOpenBefore = ([regex]::Matches($afterClose,
        'Desktop shortcut opened entry=3')).Count
    $columns = [int][Math]::Floor(($screenWidth - 16) / 88)
    if ($columns -lt 1) {
        throw 'Modern Settings test could not calculate the desktop icon grid.'
    }
    $iconX = 12 + ($settingsSlot % $columns) * 88 + 40
    $iconY = 8 + [int][Math]::Floor($settingsSlot / $columns) * 96 + 44
    Send-QmpPointerHome $port $screenWidth $screenHeight 'settings-modern-reopen-home'
    Send-QmpPointerMove $port $script:lastQmpPointerX $script:lastQmpPointerY $iconX $iconY 'settings-modern-reopen-hover'
    Send-QmpDoubleClick $port $script:lastQmpPointerX $script:lastQmpPointerY $iconX $iconY 'settings-modern-reopen-double'
    Wait-SessionLockMarker $path 'Desktop shortcut opened entry=3' ($entryOpenBefore + 1)
    Wait-SessionLockMarker $path 'app-manager: launched org.os.system.settings instance' ($launchCountBefore + 1)
    Wait-SessionLockMarker $path 'Settings keyboard focus entered' ($focusBefore + 1)
    Wait-SessionLockMarker $path 'Settings modern UI ready:' ($modernBefore + 1)
    Wait-SessionLockMarker $path 'Settings modern first frame:' ($firstFrameBefore + 1)
    Wait-SessionLockRegex $path 'Desktop Session: auto-activated instance \d+ window \d+ \(System Settings\) bounds x=-?\d+ y=-?\d+ width=\d+ height=\d+' ($boundsBefore + 1)

    $reopened = Read-SerialLog $path
    $reopenLaunches = [regex]::Matches($reopened,
        'app-manager: launched org\.os\.system\.settings instance (\d+)')
    $reopenInstance = [int]$reopenLaunches[$reopenLaunches.Count - 1].Groups[1].Value
    if ($reopenInstance -eq $settingsInstance) {
        throw 'The Settings instance id did not change after closing and reopening.'
    }
    $reopenFrames = [regex]::Matches($reopened,
        'Settings modern first frame: nav_scroll=(\d+) selected=(\d+)')
    if (-not $reopenFrames.Count) {
        throw 'The reopened Settings window did not publish a first-frame marker.'
    }
    $reopenFrame = $reopenFrames[$reopenFrames.Count - 1]
    if ([int]$reopenFrame.Groups[1].Value -ne 600 -or
        [int]$reopenFrame.Groups[2].Value -ne 0) {
        throw "Reopened Settings window did not select Display at nav_scroll 600: $($reopenFrame.Value)"
    }
    $reopenBounds = Get-SettingsWindowBounds $path
    if ($reopenBounds.Width -ne 960 -or $reopenBounds.Height -ne 620) {
        throw "Reopened Settings window bounds were $($reopenBounds.Width)x$($reopenBounds.Height), expected 960x620."
    }
    Save-SettingsModernWindowSnapshot $port $path 'settings-modern-reopen' $reopenBounds.X $reopenBounds.Y $reopenBounds.Width $reopenBounds.Height

    Write-Output "Modern Settings QMP acceptance PASS (instance $settingsInstance -> $reopenInstance); serial log: $path"
}
function Test-QmpInputLanguage([int]$port, [string]$path) {
    . (Join-Path $PSScriptRoot 'qemu-qmp-screenshot.ps1')
    $serial = Read-SerialLog $path
    $screen = [regex]::Match($serial,
        'Wayland compositor service ready at /os-wayland-0 width=(\d+) height=(\d+)')
    if (-not $screen.Success) {
        throw "Input language test could not read the screen size from $path"
    }
    $screenWidth = [int]$screen.Groups[1].Value
    $screenHeight = [int]$screen.Groups[2].Value
    Wait-SessionLockRegex $path 'Input language (restored|initialized):' 1

    # The real Welcome window is launched through the Windows Start menu.  The
    # isolated test:wayland-welcome-autostart client has no Desktop Session or
    # text-input authority and must not be used as the IME target.
    Send-QmpMetaTap $port 'input-language-start-menu-open'
    Wait-SessionLockMarker $path 'Windows Start menu opened page=home' 1
    foreach ($key in @('w', 'e', 'l', 'c', 'o', 'm', 'e')) {
        Send-QmpKeyTap $port $key 'input-language-start-menu-search'
    }
    Start-Sleep -Milliseconds 300
    Save-QemuDisplaySnapshot -Port $port -Path "$path.input-language-start-menu-launch.ppm"
    Send-QmpKeyTap $port 'ret' 'input-language-start-menu-launch'
    Wait-SessionLockMarker $path 'Wayland Dock launched org.os.system.welcome' 1
    Wait-SessionLockRegex $path 'Desktop Session: auto-activated instance \d+ window \d+ \(Welcome to your OS\) bounds x=-?\d+ y=-?\d+ width=\d+ height=\d+' 1
    $welcome = [regex]::Match((Read-SerialLog $path),
        'Desktop Session: auto-activated instance \d+ window \d+ \(Welcome to your OS\) bounds x=(-?\d+) y=(-?\d+) width=(\d+) height=(\d+)')
    if (-not $welcome.Success) {
        throw "Welcome window bounds were not logged in $path"
    }
    $welcomeX = [int]$welcome.Groups[1].Value
    $welcomeY = [int]$welcome.Groups[2].Value
    Save-QemuDisplaySnapshot -Port $port -Path "$path.input-language-desktop.ppm"

    Send-QmpPointerHome $port $screenWidth $screenHeight 'input-language-home'
    Send-QmpCoordinateClick $port $script:lastQmpPointerX `
        $script:lastQmpPointerY ($welcomeX + 12) ($welcomeY + 12) `
        'input-language-welcome-raise'
    Send-QmpCoordinateClick $port $script:lastQmpPointerX `
        $script:lastQmpPointerY ($welcomeX + 50) ($welcomeY + 124) `
        'input-language-welcome-text-input'
    Wait-SessionLockMarker $path 'Wayland input method service activated' 1
    Wait-SessionLockMarker $path 'Welcome text-input v3 focus entered' 1
    Start-Sleep -Milliseconds 300

    # Reserved shortcut: Ctrl+Alt+Space cycles the catalog from en-US to en-GB.
    Send-QmpCtrlAltSpace $port
    $gbPoundBefore = ([regex]::Matches((Read-SerialLog $path),
        'Welcome text-input commit bytes=c2a3')).Count
    Send-QmpShiftTap $port '3' 'input-language-gb-pound'
    Wait-SessionLockMarker $path `
        'Input method language applied: en-GB layout=10 engine=0' 1
    Wait-SessionLockMarker $path 'Welcome text-input commit bytes=c2a3' `
        ($gbPoundBefore + 1)
    Write-Output 'Input language QMP: Ctrl+Alt+Space switched to en-GB and Shift+3 committed the pound sign.'

    $launchBefore = ([regex]::Matches((Read-SerialLog $path),
        'Global shortcut Settings launched')).Count
    $modernBefore = ([regex]::Matches((Read-SerialLog $path),
        'Settings modern UI ready:')).Count
    $firstFrameBefore = ([regex]::Matches((Read-SerialLog $path),
        'Settings modern first frame:')).Count
    Send-QmpShortcutChord $port 'i'
    Wait-SessionLockMarker $path 'Global shortcut Settings launched' ($launchBefore + 1)
    Wait-SessionLockMarker $path 'Settings modern UI ready:' ($modernBefore + 1)
    Wait-SessionLockMarker $path 'Settings modern first frame:' ($firstFrameBefore + 1)
    Wait-SessionLockRegex $path 'Desktop Session: auto-activated instance \d+ window \d+ \(System Settings\) bounds x=-?\d+ y=-?\d+ width=\d+ height=\d+' 1
    $settingsBounds = Get-SettingsWindowBounds $path
    $settingsLog = Read-SerialLog $path
    $settingsLaunches = [regex]::Matches($settingsLog,
        'app-manager: launched org\.os\.system\.settings instance (\d+)')
    if (-not $settingsLaunches.Count) {
        throw 'Input language test could not read the Settings instance id.'
    }
    $settingsInstance = [int]$settingsLaunches[$settingsLaunches.Count - 1].Groups[1].Value
    Save-QemuDisplaySnapshot -Port $port -Path `
        "$path.input-language-settings-launch.ppm"

    Send-QmpPointerHome $port $screenWidth $screenHeight 'input-language-settings-home'
    Send-QmpCoordinateClick $port $script:lastQmpPointerX `
        $script:lastQmpPointerY ($settingsBounds.X + 179) `
        ($settingsBounds.Y + 116) 'input-language-settings-search'
    foreach ($key in @('r', 'e', 'g', 'i', 'o', 'n')) {
        Send-QmpKeyTap $port $key 'input-language-category-search'
    }
    Send-QmpKeyTap $port 'ret' 'input-language-category-open'
    Wait-SessionLockMarker $path 'Settings category opened index=27 page=17' 1
    Start-Sleep -Milliseconds 1200
    Save-QemuDisplaySnapshot -Port $port -Path `
        "$path.input-language-settings-page.ppm"

    # Page-local search, filtered selection and explicit Apply.
    Send-QmpCtrlTap $port 'f' 'input-language-page-search-focus'
    foreach ($key in @('c', 'h', 'i', 'n', 'e', 's', 'e')) {
        Send-QmpKeyTap $port $key 'input-language-page-search'
    }
    Send-QmpKeyTap $port 'ret' 'input-language-page-search-done'
    Send-QmpCtrlTap $port 'down' 'input-language-select-zh-cn'
    Send-QmpCtrlTap $port 'ret' 'input-language-apply-zh-cn'
    Wait-SessionLockMarker $path 'Settings language selected: zh-CN' 1
    # Clear the page filter so the evidence screenshot shows the full 43-row
    # catalog and the updated current selection rather than only the filter.
    Send-QmpCtrlTap $port 'f' 'input-language-page-search-refocus'
    Send-QmpKeyTap $port 'esc' 'input-language-page-search-clear'
    Send-QmpKeyTap $port 'esc' 'input-language-page-filter-exit'
    Start-Sleep -Milliseconds 1200
    Save-QemuDisplaySnapshot -Port $port -Path `
        "$path.input-language-settings-selected.ppm"

    $focusBefore = ([regex]::Matches((Read-SerialLog $path),
        'Welcome text-input v3 focus entered')).Count
    Send-QmpAltF4 $port
    Wait-SessionLockMarker $path `
        "Wayland app window surface resource reclaimed instance=$settingsInstance" 1
    Start-Sleep -Milliseconds 500

    Send-QmpPointerHome $port $screenWidth $screenHeight 'input-language-return-home'
    Send-QmpCoordinateClick $port $script:lastQmpPointerX `
        $script:lastQmpPointerY ($welcomeX + 12) ($welcomeY + 12) `
        'input-language-welcome-raise-2'
    Send-QmpCoordinateClick $port $script:lastQmpPointerX `
        $script:lastQmpPointerY ($welcomeX + 50) ($welcomeY + 124) `
        'input-language-welcome-text-input-2'
    Wait-SessionLockMarker $path 'Welcome text-input v3 focus entered' ($focusBefore + 1)
    Start-Sleep -Milliseconds 300

    # Pinyin: type nihao and Space. The first candidate is U+4F60 U+597D.
    $pinyinCommitBefore = ([regex]::Matches((Read-SerialLog $path),
        'Welcome text-input commit bytes=e4bda0e5a5bd')).Count
    foreach ($key in @('n', 'i', 'h', 'a', 'o')) {
        Send-QmpKeyTap $port $key 'input-language-pinyin'
    }
    Start-Sleep -Milliseconds 200
    Send-QmpKeyTap $port 'spc' 'input-language-pinyin-commit'
    Wait-SessionLockMarker $path `
        'Input method language applied: zh-CN layout=0 engine=1' 1
    Wait-SessionLockMarker $path `
        'Welcome text-input commit bytes=e4bda0e5a5bd' ($pinyinCommitBefore + 1)
    Start-Sleep -Milliseconds 1200
    Save-QemuDisplaySnapshot -Port $port -Path "$path.input-language-welcome-pinyin.ppm"

    # The Start menu footer shows "INPUT zh-CN" after the selection.
    $launcherBefore = ([regex]::Matches((Read-SerialLog $path),
        'Wayland Windows key tap toggled launcher')).Count
    Send-QmpMetaTap $port 'input-language-start-menu'
    Wait-SessionLockMarker $path 'Wayland Windows key tap toggled launcher' `
        ($launcherBefore + 1)
    Start-Sleep -Milliseconds 400
    Save-QemuDisplaySnapshot -Port $port -Path "$path.input-language-start-menu.ppm"
    Send-QmpKeyTap $port 'esc' 'input-language-start-menu-close'

    Write-Output 'Input language QMP: selected zh-CN through Settings search, typed nihao and committed UTF-8 你好, and captured the Start menu indicator.'
    Write-Output "Input language QMP acceptance PASS; serial log: $path"
}

function Send-QmpTextKeys([int]$port, [string]$text, [string]$label) {
    foreach ($character in $text.ToCharArray()) {
        if ($character -eq ' ') {
            Send-QmpKeyTap $port 'spc' $label
        } elseif ($character -eq '!') {
            Send-QmpShiftTap $port '1' $label
        } elseif ($character -eq ',') {
            Send-QmpKeyTap $port 'comma' $label
        } elseif ($character -eq "'") {
            Send-QmpKeyTap $port 'apostrophe' $label
        } elseif ([char]::IsUpper($character)) {
            Send-QmpShiftTap $port $character.ToString().ToLower() $label
        } else {
            Send-QmpKeyTap $port $character.ToString() $label
        }
    }
}

function Focus-QmpWelcomeInput([int]$port, [string]$path, [int]$welcomeX,
                               [int]$welcomeY, [int]$screenWidth,
                               [int]$screenHeight, [string]$label,
                               [switch]$Initial, [int]$MinimumCount = 0) {
    . (Join-Path $PSScriptRoot 'qemu-qmp-screenshot.ps1')
    $focusBefore = ([regex]::Matches((Read-SerialLog $path),
        [regex]::Escape('Welcome text-input v3 focus entered'))).Count
    # The Welcome client auto-focuses its text field on launch.  When the
    # initial focus is already present, clicking that same field does not
    # emit a second focus event, so -Initial waits for the cumulative marker.
    # After closing Settings the field regains focus either automatically or
    # from the click; callers pass the pre-Settings count + 1 as MinimumCount
    # because the focus event can arrive during Close-QmpSettings.
    $target = $focusBefore + 1
    if ($Initial) { $target = 1 }
    if ($MinimumCount -gt 0) { $target = $MinimumCount }
    Send-QmpPointerHome $port $screenWidth $screenHeight "$label-home"
    Send-QmpCoordinateClick $port $script:lastQmpPointerX `
        $script:lastQmpPointerY ($welcomeX + 12) ($welcomeY + 12) `
        "$label-raise"
    Send-QmpCoordinateClick $port $script:lastQmpPointerX `
        $script:lastQmpPointerY ($welcomeX + 50) ($welcomeY + 124) `
        "$label-text-input"
    Wait-SessionLockMarker $path 'Welcome text-input v3 focus entered' $target
    Start-Sleep -Milliseconds 300
}

function Start-QmpWelcomeInput([int]$port, [string]$path, [int]$screenWidth,
                               [int]$screenHeight, [string]$label) {
    . (Join-Path $PSScriptRoot 'qemu-qmp-screenshot.ps1')
    Send-QmpMetaTap $port "$label-start-menu"
    Wait-SessionLockMarker $path 'Windows Start menu opened page=home' 1
    Send-QmpTextKeys $port 'welcome' "$label-start-menu-search"
    Start-Sleep -Milliseconds 300
    Send-QmpKeyTap $port 'ret' "$label-start-menu-launch"
    Wait-SessionLockMarker $path 'Wayland Dock launched org.os.system.welcome' 1
    Wait-SessionLockRegex $path `
        'Desktop Session: auto-activated instance \d+ window \d+ \(Welcome to your OS\) bounds x=-?\d+ y=-?\d+ width=\d+ height=\d+' 1
    $welcome = [regex]::Match((Read-SerialLog $path),
        'Desktop Session: auto-activated instance \d+ window \d+ \(Welcome to your OS\) bounds x=(-?\d+) y=(-?\d+) width=(\d+) height=(\d+)')
    if (-not $welcome.Success) {
        throw "Welcome window bounds were not logged in $path"
    }
    $welcomeX = [int]$welcome.Groups[1].Value
    $welcomeY = [int]$welcome.Groups[2].Value
    Focus-QmpWelcomeInput $port $path $welcomeX $welcomeY $screenWidth `
        $screenHeight "$label-focus" -Initial
    return @{ X = $welcomeX; Y = $welcomeY }
}

function Open-QmpSettingsCategory([int]$port, [string]$path,
                                  [int]$screenWidth, [int]$screenHeight,
                                  [string]$query, [int]$categoryIndex,
                                  [int]$page, [string]$label) {
    . (Join-Path $PSScriptRoot 'qemu-qmp-screenshot.ps1')
    $launchBefore = ([regex]::Matches((Read-SerialLog $path),
        [regex]::Escape('Global shortcut Settings launched'))).Count
    $welcomeFocusBefore = ([regex]::Matches((Read-SerialLog $path),
        [regex]::Escape('Welcome text-input v3 focus entered'))).Count
    $modernBefore = ([regex]::Matches((Read-SerialLog $path),
        [regex]::Escape('Settings modern UI ready:'))).Count
    $frameBefore = ([regex]::Matches((Read-SerialLog $path),
        [regex]::Escape('Settings modern first frame:'))).Count
    $boundsBefore = ([regex]::Matches((Read-SerialLog $path),
        'Desktop Session: auto-activated instance \d+ window \d+ \(System Settings\) bounds')).Count
    Send-QmpShortcutChord $port 'i'
    Wait-SessionLockMarker $path 'Global shortcut Settings launched' `
        ($launchBefore + 1)
    Wait-SessionLockMarker $path 'Settings modern UI ready:' ($modernBefore + 1)
    Wait-SessionLockMarker $path 'Settings modern first frame:' ($frameBefore + 1)
    Wait-SessionLockRegex $path `
        'Desktop Session: auto-activated instance \d+ window \d+ \(System Settings\) bounds x=-?\d+ y=-?\d+ width=\d+ height=\d+' ($boundsBefore + 1)
    Start-Sleep -Milliseconds 300
    $settingsBounds = Get-SettingsWindowBounds $path
    $settingsLog = Read-SerialLog $path
    $settingsLaunches = [regex]::Matches($settingsLog,
        'app-manager: launched org\.os\.system\.settings instance (\d+)')
    if (-not $settingsLaunches.Count) {
        throw 'Input method test could not read the Settings instance id.'
    }
    $settingsInstance = [int]$settingsLaunches[$settingsLaunches.Count - 1].Groups[1].Value
    Send-QmpPointerHome $port $screenWidth $screenHeight "$label-home"
    Send-QmpCoordinateClick $port $script:lastQmpPointerX `
        $script:lastQmpPointerY ($settingsBounds.X + 179) `
        ($settingsBounds.Y + 116) "$label-search"
    Send-QmpTextKeys $port $query "$label-search-query"
    $categoryBefore = ([regex]::Matches((Read-SerialLog $path),
        [regex]::Escape("Settings category opened index=$categoryIndex page=$page"))).Count
    Send-QmpKeyTap $port 'ret' "$label-search-open"
    Wait-SessionLockMarker $path `
        "Settings category opened index=$categoryIndex page=$page" `
        ($categoryBefore + 1)
    Start-Sleep -Milliseconds 800
    return @{ Bounds = $settingsBounds; Instance = $settingsInstance;
              FocusBefore = $welcomeFocusBefore }
}

function Close-QmpSettings([int]$port, [string]$path, [int]$settingsInstance,
                           [string]$label) {
    Send-QmpAltF4 $port
    Wait-SessionLockMarker $path `
        "Wayland app window surface resource reclaimed instance=$settingsInstance" 1
    Start-Sleep -Milliseconds 500
}

function Select-QmpInputLanguage([int]$port, [string]$path, [int]$screenWidth,
                                 [int]$screenHeight, [int]$welcomeX,
                                 [int]$welcomeY, [string]$query,
                                 [string]$locale, [int]$engine,
                                 [string]$label) {
    $open = Open-QmpSettingsCategory $port $path $screenWidth $screenHeight `
        'region' 27 17 "$label-settings"
    Send-QmpCtrlTap $port 'f' "$label-page-search-focus"
    Send-QmpTextKeys $port $query "$label-page-search"
    Send-QmpKeyTap $port 'ret' "$label-page-search-done"
    Send-QmpCtrlTap $port 'down' "$label-select"
    $languageBefore = ([regex]::Matches((Read-SerialLog $path),
        [regex]::Escape("Settings language selected: $locale"))).Count
    Send-QmpCtrlTap $port 'ret' "$label-apply"
    Wait-SessionLockMarker $path "Settings language selected: $locale" `
        ($languageBefore + 1)
    $selectedCount = $languageBefore + 1
    Close-QmpSettings $port $path $open.Instance "$label-close"
    $appliedPattern = "Input method language applied: " +
        [regex]::Escape($locale) + " layout=\d+ engine=$engine"
    Focus-QmpWelcomeInput $port $path $welcomeX $welcomeY $screenWidth `
        $screenHeight "$label-focus" -MinimumCount ($open.FocusBefore + 1)
    # Settings' own text-input focus can keep the IME active, so the service
    # may already have applied the language while Settings was open.  Wait for
    # the cumulative count rather than requiring a new event after focus.
    Wait-SessionLockRegex $path $appliedPattern $selectedCount
    if ($engine -ne 0) {
        Wait-SessionLockRegex $path `
            "Input method dictionary loaded: engine=$engine entries=" `
            $selectedCount
    }
}

function Test-QmpInputMethodComplete([int]$port, [string]$path) {
    . (Join-Path $PSScriptRoot 'qemu-qmp-screenshot.ps1')
    $serial = Read-SerialLog $path
    $screen = [regex]::Match($serial,
        'Wayland compositor service ready at /os-wayland-0 width=(\d+) height=(\d+)')
    if (-not $screen.Success) {
        throw "Input method complete test could not read the screen size from $path"
    }
    $screenWidth = [int]$screen.Groups[1].Value
    $screenHeight = [int]$screen.Groups[2].Value
    Wait-SessionLockMarker $path 'Input method popup font loaded: glyphs=' 1
    Wait-SessionLockMarker $path 'Input method user dictionary empty' 1
    $welcome = Start-QmpWelcomeInput $port $path $screenWidth $screenHeight `
        'input-method-start-menu'
    Select-QmpInputLanguage $port $path $screenWidth $screenHeight `
        $welcome.X $welcome.Y 'chinese' 'zh-CN' 1 'input-method-zh-cn'

    $settings = Open-QmpSettingsCategory $port $path $screenWidth $screenHeight `
        'open data' 26 18 'input-method-options-open'
    Wait-SessionLockMarker $path `
        'Settings IME preferences read: page=7 flags=12 userdict=0' 1
    Send-QmpCtrlTap $port '1' 'input-method-fullwidth-on'
    Send-QmpCtrlTap $port '2' 'input-method-punctuation-on'
    Send-QmpCtrlTap $port '5' 'input-method-page-size'
    Wait-SessionLockMarker $path `
        'Settings IME preferences set: page=9 flags=15 userdict=0' 1
    Start-Sleep -Milliseconds 800
    Save-QemuDisplaySnapshot -Port $port -Path `
        "$path.input-method-settings-options.ppm"
    Close-QmpSettings $port $path $settings.Instance 'input-method-options-close'
    Focus-QmpWelcomeInput $port $path $welcome.X $welcome.Y $screenWidth `
        $screenHeight 'input-method-options-focus' `
        -MinimumCount ($settings.FocusBefore + 1)
    Wait-SessionLockRegex $path `
        'Input method preferences applied: generation=\d+ page=9 flags=15' 1

    Send-QmpTextKeys $port 'nihao' 'input-method-pinyin'
    Wait-SessionLockMarker $path `
        'Wayland input-method popup cursor-anchored render PASS' 1
    Start-Sleep -Milliseconds 500
    Save-QemuDisplaySnapshot -Port $port -Path `
        "$path.input-method-candidates.ppm"
    Send-QmpKeyTap $port 'pgdn' 'input-method-page-down'
    Wait-SessionLockRegex $path `
        'Input method candidate page: selected=9 count=\d+' 1
    Send-QmpKeyTap $port 'pgup' 'input-method-page-up'
    Wait-SessionLockRegex $path `
        'Input method candidate page: selected=0 count=\d+' 1
    Send-QmpKeyTap $port 'down' 'input-method-candidate-down'
    Wait-SessionLockRegex $path `
        'Input method candidate move: selected=1 count=\d+' 1
    Send-QmpKeyTap $port 'up' 'input-method-candidate-up'
    Wait-SessionLockRegex $path `
        'Input method candidate move: selected=0 count=\d+' 1
    Send-QmpKeyTap $port '2' 'input-method-learn-user-word'
    Wait-SessionLockMarker $path 'Welcome text-input commit bytes=e4bda0e58fb7' 1
    Wait-SessionLockMarker $path 'Input method user dictionary saved: entries=1' 1
    Wait-SessionLockMarker $path `
        'Wayland input-method popup hide after commit PASS' 1
    Write-Output 'Input method QMP: candidate paging, arrow selection, digit selection, and user learning passed.'

    Send-QmpTextKeys $port 'woxiangyaochifan' 'input-method-long-pinyin'
    Start-Sleep -Milliseconds 500
    Save-QemuDisplaySnapshot -Port $port -Path `
        "$path.input-method-long-pinyin.ppm"
    Send-QmpKeyTap $port '3' 'input-method-long-sentence'
    Wait-SessionLockMarker $path `
        'Welcome text-input commit bytes=e68891e683b3e8a681e59083e9a5ad' 1
    Wait-SessionLockMarker $path 'Input method user dictionary saved: entries=2' 1
    Send-QmpTextKeys $port "xi'an" 'input-method-forced-segmentation'
    Send-QmpKeyTap $port 'spc' 'input-method-forced-segmentation-commit'
    Wait-SessionLockMarker $path 'Welcome text-input commit bytes=e8a5bfe5ae89' 1
    Send-QmpTextKeys $port 'ni,' 'input-method-punctuation'
    Wait-SessionLockMarker $path 'Welcome text-input commit bytes=e4bda0efbc8c' 1
    Write-Output 'Input method QMP: long Pinyin, forced segmentation, and punctuation passed.'

    Select-QmpInputLanguage $port $path $screenWidth $screenHeight `
        $welcome.X $welcome.Y 'japanese' 'ja-JP' 3 'input-method-ja-jp'
    Send-QmpTextKeys $port 'nihongo' 'input-method-japanese'
    Send-QmpKeyTap $port 'spc' 'input-method-japanese-commit'
    Wait-SessionLockMarker $path `
        'Welcome text-input commit bytes=e697a5e69cace8aa9e' 1
    Select-QmpInputLanguage $port $path $screenWidth $screenHeight `
        $welcome.X $welcome.Y 'korean' 'ko-KR' 4 'input-method-ko-kr'
    Send-QmpTextKeys $port 'gksrmf' 'input-method-korean'
    Send-QmpKeyTap $port 'spc' 'input-method-korean-commit'
    Wait-SessionLockMarker $path `
        'Welcome text-input commit bytes=ed959ceab88020' 1
    Select-QmpInputLanguage $port $path $screenWidth $screenHeight `
        $welcome.X $welcome.Y 'vietnamese' 'vi-VN' 5 'input-method-vi-vn'
    Send-QmpTextKeys $port 'tieengs' 'input-method-vietnamese'
    Send-QmpKeyTap $port 'spc' 'input-method-vietnamese-commit'
    Wait-SessionLockMarker $path `
        'Welcome text-input commit bytes=7469e1babf6e6720' 1
    Write-Output 'Input method QMP: Japanese, Korean, and Vietnamese conversions passed.'

    Select-QmpInputLanguage $port $path $screenWidth $screenHeight `
        $welcome.X $welcome.Y 'taiwan' 'zh-TW' 2 'input-method-zh-tw'
    Send-QmpTextKeys $port 'su3cl3' 'input-method-zhuyin'
    Send-QmpKeyTap $port 'spc' 'input-method-zhuyin-commit'
    Wait-SessionLockMarker $path 'Welcome text-input commit bytes=e4bda0e5a5bd' 1
    Write-Output 'Input method QMP: multiplayer Zhuyin with tones passed.'

    Select-QmpInputLanguage $port $path $screenWidth $screenHeight `
        $welcome.X $welcome.Y 'france' 'fr-FR' 0 'input-method-fr-fr'
    Send-QmpKeyTap $port 'bracket_left' 'input-method-dead-circumflex'
    Start-Sleep -Milliseconds 400
    Save-QemuDisplaySnapshot -Port $port -Path `
        "$path.input-method-dead-key.ppm"
    Send-QmpKeyTap $port 'e' 'input-method-dead-e'
    Wait-SessionLockMarker $path 'Welcome text-input commit bytes=c3aa' 1
    Write-Output 'Input method QMP: French direct-layout dead key composed e circumflex.'

    Select-QmpInputLanguage $port $path $screenWidth $screenHeight `
        $welcome.X $welcome.Y 'chinese' 'zh-CN' 1 'input-method-zh-cn-final'
    Send-QmpCtrlSpace $port
    Wait-SessionLockMarker $path 'Input method mode: English' 1
    # The Welcome client logs its pending commit once per frame.  Send the
    # English/number/symbol sequence one character at a time and wait for each
    # marker; blasting all seven keys can overwrite pending_commit before the
    # next frame and make the log miss an intermediate character.
    foreach ($pair in @(@('a','61'), @('b','62'), @('c','63'),
                        @('1','31'), @('2','32'), @('3','33'),
                        @('comma','2c'))) {
        $commitBefore = ([regex]::Matches((Read-SerialLog $path),
            [regex]::Escape("Welcome text-input commit bytes=$($pair[1])"))).Count
        Send-QmpKeyTap $port $pair[0] 'input-method-english'
        Wait-SessionLockMarker $path `
            "Welcome text-input commit bytes=$($pair[1])" ($commitBefore + 1)
    }
    Send-QmpCtrlSpace $port
    Wait-SessionLockMarker $path 'Input method mode: Native' 1
    Send-QmpShiftTap $port 'spc' 'input-method-width-half'
    Wait-SessionLockMarker $path 'Input method width: half' 1
    Send-QmpShiftTap $port 'spc' 'input-method-width-full'
    Wait-SessionLockMarker $path 'Input method width: full' 1
    Write-Output 'Input method QMP: English/number mode and Shift+Space width toggle passed.'

    $settings = Open-QmpSettingsCategory $port $path $screenWidth $screenHeight `
        'open data' 26 18 'input-method-final-options-open'
    Wait-SessionLockMarker $path `
        'Settings IME preferences read: page=9 flags=15 userdict=2' 1
    Start-Sleep -Milliseconds 800
    Save-QemuDisplaySnapshot -Port $port -Path `
        "$path.input-method-settings-final.ppm"
    Close-QmpSettings $port $path $settings.Instance 'input-method-final-options-close'
    Focus-QmpWelcomeInput $port $path $welcome.X $welcome.Y $screenWidth `
        $screenHeight 'input-method-final-focus' `
        -MinimumCount ($settings.FocusBefore + 1)
    $launcherBefore = ([regex]::Matches((Read-SerialLog $path),
        [regex]::Escape('Wayland Windows key tap toggled launcher'))).Count
    Send-QmpMetaTap $port 'input-method-start-menu-indicator'
    Wait-SessionLockMarker $path 'Wayland Windows key tap toggled launcher' `
        ($launcherBefore + 1)
    Start-Sleep -Milliseconds 400
    Save-QemuDisplaySnapshot -Port $port -Path `
        "$path.input-method-start-menu.ppm"
    Send-QmpKeyTap $port 'esc' 'input-method-start-menu-close'
    Write-Output 'Input method QMP acceptance PASS; serial log: ' + $path
}

function Test-QmpInputMethodCompleteResume([int]$port, [string]$path) {
    . (Join-Path $PSScriptRoot 'qemu-qmp-screenshot.ps1')
    $serial = Read-SerialLog $path
    $screen = [regex]::Match($serial,
        'Wayland compositor service ready at /os-wayland-0 width=(\d+) height=(\d+)')
    if (-not $screen.Success) {
        throw "Input method resume test could not read the screen size from $path"
    }
    $screenWidth = [int]$screen.Groups[1].Value
    $screenHeight = [int]$screen.Groups[2].Value
    Wait-SessionLockMarker $path 'Input language restored: zh-CN' 1
    Wait-SessionLockMarker $path 'IME preferences restored: page=9 flags=15' 1
    Wait-SessionLockMarker $path 'Input method user dictionary loaded: entries=2' 1
    Wait-SessionLockRegex $path `
        'Input method preferences restored: generation=\d+ page=9 flags=15' 1
    Wait-SessionLockMarker $path 'Input method language applied: zh-CN layout=0 engine=1' 1
    $welcome = Start-QmpWelcomeInput $port $path $screenWidth $screenHeight `
        'input-method-resume-start-menu'
    Send-QmpTextKeys $port 'nihao' 'input-method-resume-learned-nihao'
    Send-QmpKeyTap $port 'spc' 'input-method-resume-learned-nihao-commit'
    Wait-SessionLockMarker $path 'Welcome text-input commit bytes=e4bda0e58fb7' 1
    Send-QmpTextKeys $port 'woxiangyaochifan' 'input-method-resume-learned-long'
    Send-QmpKeyTap $port 'spc' 'input-method-resume-learned-long-commit'
    Wait-SessionLockMarker $path `
        'Welcome text-input commit bytes=e68891e683b3e8a681e59083e9a5ad' 1
    Send-QmpTextKeys $port 'ni,' 'input-method-resume-punctuation'
    Wait-SessionLockMarker $path 'Welcome text-input commit bytes=e4bda0efbc8c' 1
    Write-Output 'Input method resume QMP: learned words, punctuation, and restored language passed.'

    $settings = Open-QmpSettingsCategory $port $path $screenWidth $screenHeight `
        'open data' 26 18 'input-method-resume-options-open'
    Wait-SessionLockMarker $path `
        'Settings IME preferences read: page=9 flags=15 userdict=2' 1
    Start-Sleep -Milliseconds 800
    Save-QemuDisplaySnapshot -Port $port -Path `
        "$path.input-method-resume-settings.ppm"
    Send-QmpCtrlTap $port '6' 'input-method-resume-clear-userdict'
    Wait-SessionLockMarker $path 'Settings IME user dictionary cleared: userdict=0' 1
    Close-QmpSettings $port $path $settings.Instance 'input-method-resume-options-close'
    Focus-QmpWelcomeInput $port $path $welcome.X $welcome.Y $screenWidth `
        $screenHeight 'input-method-resume-focus' `
        -MinimumCount ($settings.FocusBefore + 1)
    Wait-SessionLockMarker $path 'Input method user dictionary cleared: generation=' 1
    Write-Output 'Input method resume QMP acceptance PASS; serial log: ' + $path
}

function Test-QmpFileManagerModern([int]$port, [string]$path) {
    . (Join-Path $PSScriptRoot 'qemu-qmp-screenshot.ps1')
    $serial = Read-SerialLog $path
    $screen = [regex]::Match($serial,
        'Wayland compositor service ready at /os-wayland-0 width=(\d+) height=(\d+)')
    if (-not $screen.Success) {
        throw "Modern File Manager test could not read the screen size from $path"
    }
    $screenWidth = [int]$screen.Groups[1].Value
    $screenHeight = [int]$screen.Groups[2].Value
    Wait-SessionLockMarker $path 'Desktop shortcut Settings default added slot=' 1
    Save-QemuDisplaySnapshot -Port $port -Path "$path.file-manager-modern-desktop.ppm"

    $before = Read-SerialLog $path
    $shortcutBefore = ([regex]::Matches($before,
        'Global shortcut File Manager launched')).Count
    $managerBefore = ([regex]::Matches($before,
        [regex]::Escape('app-manager: launched org.os.system.file-manager instance'))).Count
    $focusBefore = ([regex]::Matches($before,
        'File Manager: keyboard focus entered')).Count
    $modernBefore = ([regex]::Matches($before,
        'File Manager modern UI ready:')).Count
    $frameBefore = ([regex]::Matches($before,
        'File Manager modern first frame:')).Count
    $boundsBefore = ([regex]::Matches($before,
        'Desktop Session: auto-activated instance \d+ window \d+ \(File Manager\) bounds')).Count
    Send-QmpShortcutChord $port 'e'
    Wait-SessionLockMarker $path 'Global shortcut File Manager launched' ($shortcutBefore + 1)
    Wait-SessionLockMarker $path 'app-manager: launched org.os.system.file-manager instance' ($managerBefore + 1)
    Wait-SessionLockMarker $path 'File Manager: keyboard focus entered' ($focusBefore + 1)
    Wait-SessionLockMarker $path 'File Manager modern UI ready:' ($modernBefore + 1)
    Wait-SessionLockMarker $path 'File Manager modern first frame:' ($frameBefore + 1)
    Wait-SessionLockRegex $path 'Desktop Session: auto-activated instance \d+ window \d+ \(File Manager\) bounds x=-?\d+ y=-?\d+ width=\d+ height=\d+' ($boundsBefore + 1)

    $current = Read-SerialLog $path
    $modern = [regex]::Match($current,
        'File Manager modern UI ready: window=(\d+)x(\d+) layout=(two-pane|single-pane)')
    if (-not $modern.Success -or
        [int]$modern.Groups[1].Value -ne 960 -or
        [int]$modern.Groups[2].Value -ne 620 -or
        $modern.Groups[3].Value -ne 'two-pane') {
        throw 'Modern File Manager did not start as a 960x620 two-pane window.'
    }
    $firstFrame = [regex]::Match($current,
        'File Manager modern first frame: place=(\w+) path=([^ ]+) view=(grid|list) items=(\d+)')
    if (-not $firstFrame.Success -or
        $firstFrame.Groups[1].Value -ne 'Recents' -or
        $firstFrame.Groups[2].Value -ne '/data/home' -or
        $firstFrame.Groups[3].Value -ne 'grid' -or
        [int]$firstFrame.Groups[4].Value -lt 1) {
        throw "Modern File Manager first frame was unexpected: $($firstFrame.Value)"
    }
    $bounds = Get-FileManagerWindowBounds $path
    if ($bounds.Width -ne 960 -or $bounds.Height -ne 620) {
        throw "Modern File Manager window bounds were $($bounds.Width)x$($bounds.Height), expected 960x620."
    }
    $launches = [regex]::Matches($current,
        'app-manager: launched org\.os\.system\.file-manager instance (\d+)')
    if (-not $launches.Count) {
        throw 'The File Manager app-manager launch did not report an instance id.'
    }
    $fileManagerInstance = [int]$launches[$launches.Count - 1].Groups[1].Value
    Save-SettingsModernWindowSnapshot $port $path 'file-manager-modern-launch' $bounds.X $bounds.Y $bounds.Width $bounds.Height

    # Android-style navigation: category -> recents -> internal storage -> recents.
    Send-QmpPointerHome $port $screenWidth $screenHeight 'fm-modern-home'
    Send-QmpPointerMove $port $script:lastQmpPointerX $script:lastQmpPointerY ($bounds.X + 116) ($bounds.Y + 171) 'fm-modern-images-hover'
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY ($bounds.X + 116) ($bounds.Y + 171) 'fm-modern-images'
    Wait-SessionLockMarker $path 'File Manager modern place=Images path=/data/home' 1
    Start-Sleep -Milliseconds 300
    Save-SettingsModernWindowSnapshot $port $path 'file-manager-modern-images' $bounds.X $bounds.Y $bounds.Width $bounds.Height

    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY ($bounds.X + 116) ($bounds.Y + 125) 'fm-modern-recents'
    Wait-SessionLockMarker $path 'File Manager modern place=Recents path=/data/home' 1

    # Search field: type "notes" and apply. The fresh data disk seeds one match.
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY ($bounds.X + 794) ($bounds.Y + 32) 'fm-modern-search-click'
    foreach ($key in @('n', 'o', 't', 'e', 's')) {
        Send-QmpKeyTap $port $key "fm-modern-search-$key"
    }
    Send-QmpKeyTap $port 'ret' 'fm-modern-search-enter'
    Wait-SessionLockMarker $path 'File Manager: search query=notes path=/data/home matches=1' 1
    Start-Sleep -Milliseconds 300
    Save-SettingsModernWindowSnapshot $port $path 'file-manager-modern-search' $bounds.X $bounds.Y $bounds.Width $bounds.Height
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY ($bounds.X + 920) ($bounds.Y + 32) 'fm-modern-search-clear'
    Wait-SessionLockMarker $path 'File Manager: search cleared path=/data/home' 1

    # View toggle: grid -> list -> grid, with the legacy view markers.
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY ($bounds.X + 335) ($bounds.Y + 142) 'fm-modern-view-list'
    Wait-SessionLockMarker $path 'File Manager: view list' 1
    Start-Sleep -Milliseconds 300
    Save-SettingsModernWindowSnapshot $port $path 'file-manager-modern-list' $bounds.X $bounds.Y $bounds.Width $bounds.Height
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY ($bounds.X + 335) ($bounds.Y + 142) 'fm-modern-view-grid'
    Wait-SessionLockMarker $path 'File Manager: view icons' 1

    # Context menu on the first grid card, Escape closes it.
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY ($bounds.X + 355) ($bounds.Y + 232) 'fm-modern-context-open' 'right'
    Wait-SessionLockMarker $path 'File Manager: context menu opened' 1
    Start-Sleep -Milliseconds 300
    Save-SettingsModernWindowSnapshot $port $path 'file-manager-modern-context' $bounds.X $bounds.Y $bounds.Width $bounds.Height
    Send-QmpKeyTap $port 'esc' 'fm-modern-context-close'
    Wait-SessionLockMarker $path 'File Manager: context menu closed' 1

    # Storage navigation proves the rail reaches the real /data volume.
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY ($bounds.X + 116) ($bounds.Y + 427) 'fm-modern-storage'
    Wait-SessionLockMarker $path 'File Manager modern place=Internal storage path=/data' 1
    Start-Sleep -Milliseconds 300
    Save-SettingsModernWindowSnapshot $port $path 'file-manager-modern-storage' $bounds.X $bounds.Y $bounds.Width $bounds.Height
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY ($bounds.X + 116) ($bounds.Y + 125) 'fm-modern-home-again'
    Wait-SessionLockMarker $path 'File Manager modern place=Recents path=/data/home' 2

    Send-QmpAltF4 $port
    Wait-SessionLockMarker $path "Wayland app window surface resource reclaimed instance=$fileManagerInstance" 1
    Start-Sleep -Milliseconds 500

    $afterClose = Read-SerialLog $path
    $entryOpenBefore = ([regex]::Matches($afterClose,
        'Desktop shortcut opened entry=6')).Count
    $launchCountBefore = ([regex]::Matches($afterClose,
        'app-manager: launched org\.os\.system\.file-manager instance')).Count
    $focusBefore = ([regex]::Matches($afterClose, 'File Manager: keyboard focus entered')).Count
    $modernBefore = ([regex]::Matches($afterClose, 'File Manager modern UI ready:')).Count
    $frameBefore = ([regex]::Matches($afterClose, 'File Manager modern first frame:')).Count
    $boundsBefore = ([regex]::Matches($afterClose,
        'Desktop Session: auto-activated instance \d+ window \d+ \(File Manager\) bounds')).Count
    $columns = [int][Math]::Floor(($screenWidth - 16) / 88)
    if ($columns -lt 1) {
        throw 'Modern File Manager test could not calculate the desktop icon grid.'
    }
    # First-run desktop slot 0 is the built-in File Manager shortcut.
    $iconX = 12 + 40
    $iconY = 8 + 44
    Send-QmpPointerHome $port $screenWidth $screenHeight 'fm-modern-reopen-home'
    Send-QmpPointerMove $port $script:lastQmpPointerX $script:lastQmpPointerY $iconX $iconY 'fm-modern-reopen-hover'
    Send-QmpDoubleClick $port $script:lastQmpPointerX $script:lastQmpPointerY $iconX $iconY 'fm-modern-reopen-double'
    Wait-SessionLockMarker $path 'Desktop shortcut opened entry=6' ($entryOpenBefore + 1)
    Wait-SessionLockMarker $path 'app-manager: launched org.os.system.file-manager instance' ($launchCountBefore + 1)
    Wait-SessionLockMarker $path 'File Manager: keyboard focus entered' ($focusBefore + 1)
    Wait-SessionLockMarker $path 'File Manager modern UI ready:' ($modernBefore + 1)
    Wait-SessionLockMarker $path 'File Manager modern first frame:' ($frameBefore + 1)
    Wait-SessionLockRegex $path 'Desktop Session: auto-activated instance \d+ window \d+ \(File Manager\) bounds x=-?\d+ y=-?\d+ width=\d+ height=\d+' ($boundsBefore + 1)

    $reopened = Read-SerialLog $path
    $reopenLaunches = [regex]::Matches($reopened,
        'app-manager: launched org\.os\.system\.file-manager instance (\d+)')
    $reopenInstance = [int]$reopenLaunches[$reopenLaunches.Count - 1].Groups[1].Value
    if ($reopenInstance -eq $fileManagerInstance) {
        throw 'The File Manager instance id did not change after closing and reopening.'
    }
    $reopenBounds = Get-FileManagerWindowBounds $path
    if ($reopenBounds.Width -ne 960 -or $reopenBounds.Height -ne 620) {
        throw "Reopened File Manager window bounds were $($reopenBounds.Width)x$($reopenBounds.Height), expected 960x620."
    }
    Save-SettingsModernWindowSnapshot $port $path 'file-manager-modern-reopen' $reopenBounds.X $reopenBounds.Y $reopenBounds.Width $reopenBounds.Height

    Write-Output "Modern File Manager QMP acceptance PASS (instance $fileManagerInstance -> $reopenInstance); serial log: $path"
}
function Test-QmpNotificationShortcut([int]$port, [string]$path) {
    $before = Read-SerialLog $path
    $launchedBefore = ([regex]::Matches($before,
        'Global shortcut Notification Center launched')).Count
    $managerBefore = ([regex]::Matches($before,
        [regex]::Escape('app-manager: launched org.os.system.notification-center instance'))).Count
    $focusBefore = ([regex]::Matches($before,
        'Notification Center: keyboard focus entered')).Count
    Send-QmpShortcutChord $port 'a'
    Wait-SessionLockMarker $path 'Global shortcut Notification Center launched' ($launchedBefore + 1)
    Wait-SessionLockMarker $path 'app-manager: launched org.os.system.notification-center instance' ($managerBefore + 1)
    Wait-SessionLockMarker $path 'Notification Center: keyboard focus entered' ($focusBefore + 1)
    Write-Output 'Notification Center shortcut (Meta+A) PASS.'
}
function Test-QmpShortcutEditor([int]$port, [string]$path) {
    # Search by name so this test is independent of catalog/package ordering.
    Send-QmpShortcutChord $port 'spc'
    Start-Sleep -Milliseconds 250
    foreach ($key in @('s', 'e', 't', 't', 'i', 'n', 'g', 's')) {
        Send-QmpKeyTap $port $key 'shortcut-settings-search'
    }
    Send-QmpKeyTap $port 'ret' 'shortcut-settings-launch'
    Wait-SessionLockMarker $path 'Settings keyboard focus entered'
    Send-QmpKeyTap $port 'end' 'shortcut-category-last'
    Send-QmpKeyTap $port 'ret' 'shortcut-category-open'
    Send-QmpKeyTap $port 'ret' 'shortcut-controls-open'
    Wait-SessionLockMarker $path 'Settings shortcut: loaded slot=0 key=38 modifiers=8'
    Send-QmpKeyTap $port 'down' 'shortcut-action-next'
    Wait-SessionLockMarker $path 'Settings shortcut: loaded slot=1 key=57 modifiers=8'
    # Change Meta+Space to Alt+Space, which belongs to the second launcher.
    foreach ($key in @('4', '3', 'ret')) { Send-QmpKeyTap $port $key 'shortcut-conflict' }
    Wait-SessionLockMarker $path 'Settings shortcut: CHORD ALREADY IN USE'
    foreach ($key in @('3', '4', 'right', 'ret')) { Send-QmpKeyTap $port $key 'shortcut-save' }
    Wait-SessionLockMarker $path 'Settings shortcut: loaded slot=1 key=59 modifiers=8'
    Wait-SessionLockMarker $path 'Settings shortcut: SHORTCUT SAVED'
    Write-Output 'Global shortcut editing and conflict detection PASS.'
}
function Test-QmpShortcutResume([int]$port, [string]$path) {
    Wait-SessionLockMarker $path 'Global shortcuts restored'
    Send-QmpShortcutChord $port 'f1'
    Wait-SessionLockMarker $path 'Global shortcut launcher opened'
    Write-Output 'Global shortcut restored and invoked after reboot PASS.'
}
function Test-QmpShowDesktop([int]$port, [string]$path) {
    Send-QmpShortcutChord $port 'd'
    Wait-SessionLockMarker $path 'Show desktop minimized'
    Send-QmpShortcutChord $port 'd'
    Wait-SessionLockMarker $path 'Show desktop restored'
    Wait-SessionLockMarker $path 'File Manager: keyboard focus entered' 2
    Write-Output 'Show Desktop (Meta+D) minimize/restore PASS.'
}
function Test-QmpLauncherSearch([int]$port, [string]$path) {
    Send-QmpShortcutChord $port 'spc'
    foreach ($key in @('z', 'z', 'z', 'ret')) {
        Send-QmpKeyTap $port $key 'launcher-no-match'
    }
    Wait-SessionLockMarker $path 'Wayland launcher: no matching applications'
    foreach ($key in @('backspace', 'backspace', 'backspace', 's', 'e', 't', 't', 'i', 'n', 'g', 's', 'ret')) {
        Send-QmpKeyTap $port $key 'launcher-search'
    }
    Wait-SessionLockMarker $path 'Wayland Dock launched org.os.system.settings'
    Write-Output 'Global launcher search, backspace and activation PASS.'
}
function Send-QmpDockPinSelection([int]$port, [string]$path, [bool]$remove) {
    Send-QmpShortcutChord $port 'spc'
    Start-Sleep -Milliseconds 250
    foreach ($key in @('c', 'l', 'o', 'c', 'k')) {
        Send-QmpKeyTap $port $key 'dock-pin-search'
    }
    Send-QmpKeyTap $port 'f2' 'dock-pin-toggle'
    $action = if ($remove) { 'removed' } else { 'added' }
    Wait-SessionLockMarker $path "Dock pin $action entry=7"
    Send-QmpKeyTap $port 'esc' 'dock-pin-close'
    Wait-SessionLockMarker $path 'Wayland Dock keyboard dismissal handled'
}
function Test-QmpDockPinnedLaunch([int]$port, [string]$path) {
    $text = Read-SerialLog $path
    $matches = [regex]::Matches($text, 'Wayland Dock windows ready: count=(\d+) focused=-?\d+ pointer_x=(-?\d+) pointer_y=(-?\d+) width=(\d+) height=(\d+)')
    if (-not $matches.Count) { throw 'Dock geometry unavailable.' }
    $m = $matches[$matches.Count - 1]
    $windowCount = [int]$m.Groups[1].Value
    $pointerX = [int]$m.Groups[2].Value
    $pointerY = [int]$m.Groups[3].Value
    $width = [int]$m.Groups[4].Value
    $height = [int]$m.Groups[5].Value
    # This smoke starts with Welcome and File Manager, and Clock is pinned first.
    if ($windowCount -ne 2 -or $width -lt 320 -or $height -lt 240) {
        throw 'Unexpected Dock smoke layout.'
    }
    $count = $windowCount + 1
    $layout = Get-QmpDockLayout $width $height $count
    $buttonWidth = $layout.Width
    $startX = $layout.Start
    Send-QmpCoordinateClick $port $pointerX $pointerY `
        ($startX + [int][Math]::Truncate($buttonWidth / 2)) ($height - 24) 'dock-pinned-clock'
    Wait-SessionLockMarker $path 'Dock pinned launch entry=7'
    Wait-SessionLockMarker $path 'Wayland Dock launched org.os.system.clock'
    Wait-SessionLockMarker $path '(Clock) bounds'
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
        $script:lastQmpPointerX $script:lastQmpPointerY 'dock-pinned-minimize'
    Wait-SessionLockMarker $path 'Wayland Dock minimized active window'
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
        $script:lastQmpPointerX $script:lastQmpPointerY 'dock-pinned-restore'
    Wait-SessionLockMarker $path 'Wayland Dock restored minimized window and focus'
}
function Test-QmpDockPinPointerRemove([int]$port, [string]$path) {
    $text = Read-SerialLog $path
    $matches = [regex]::Matches($text, 'Wayland Dock windows ready: count=\d+ focused=-?\d+ pointer_x=-?\d+ pointer_y=-?\d+ width=(\d+) height=(\d+)')
    if (-not $matches.Count) { throw 'Dock dimensions unavailable.' }
    $m = $matches[$matches.Count - 1]
    $width = [int]$m.Groups[1].Value
    $height = [int]$m.Groups[2].Value
    Send-QmpShortcutChord $port 'spc'
    Start-Sleep -Milliseconds 250
    foreach ($key in @('c', 'l', 'o', 'c', 'k')) { Send-QmpKeyTap $port $key 'dock-pin-search' }
    $position = Get-QmpLauncherSearchPosition $width $height $appCatalogCount 0
    $rowY = $position.Y
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
        $position.X $rowY 'dock-unpin-right' 'right'
    Wait-SessionLockMarker $path 'Dock pin removed entry=7'
    Send-QmpSlowCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
        $position.PinX $rowY 'dock-pin-button'
    Wait-SessionLockMarker $path 'Dock pin added entry=7'
    Send-QmpSlowCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
        $position.PinX $rowY 'dock-unpin-button'
    Wait-SessionLockMarker $path 'Dock pin removed entry=7' 2
    Send-QmpKeyTap $port 'esc' 'dock-pin-close'
}
function Test-QmpDockPins([int]$port, [string]$path, [bool]$resume) {
    if ($resume) {
        Wait-SessionLockMarker $path 'Dock pins restored count=1'
    } else {
        Send-QmpDockPinSelection $port $path $false
    }
    Test-QmpDockPinnedLaunch $port $path
    if ($resume) { Test-QmpDockPinPointerRemove $port $path }
    Write-Output 'Dock pin persistence and launch PASS.'
}
function Test-QmpDockGroup([int]$port, [string]$path) {
    Send-QmpShortcutChord $port 'spc'
    Wait-SessionLockMarker $path 'Global shortcut launcher opened'
    Start-Sleep -Milliseconds 400
    . (Join-Path $PSScriptRoot 'qemu-qmp-screenshot.ps1')
    Save-QemuDisplaySnapshot -Port $port -Path "$path.app-launcher.ppm"
    Send-QmpKeyTap $port 'esc' 'dock-group-launcher-close'
    Send-QmpLaunchSearch $port $path 'clock' 'org.os.system.clock'
    Wait-SessionLockMarker $path '(Clock) bounds'
    Send-QmpLaunchSearch $port $path 'clock' 'org.os.system.clock'
    Wait-SessionLockMarker $path '(Clock) bounds' 2
    Wait-SessionLockMarker $path 'Wayland Dock windows ready: count=4 '
    $text = Read-SerialLog $path
    $geometry = [regex]::Matches($text,
        'Wayland Dock windows ready: count=(\d+) focused=-?\d+ pointer_x=(-?\d+) pointer_y=(-?\d+) width=(\d+) height=(\d+)')
    if (-not $geometry.Count) { throw 'Dock geometry unavailable.' }
    $m = $geometry[$geometry.Count - 1]
    $width = [int]$m.Groups[4].Value
    $height = [int]$m.Groups[5].Value
    # Welcome, File Manager, and two Clock windows produce three task buttons.
    if ([int]$m.Groups[1].Value -ne 4 -or $width -lt 400 -or $height -lt 240) {
        throw 'Unexpected Dock group layout.'
    }
    $count = 3
    $layout = Get-QmpDockLayout $width $height $count
    $taskX = $layout.Start + 2 * ($layout.Width + $layout.Gap) + [int][Math]::Truncate($layout.Width / 2)
    $taskY = $height - 24
    Send-QmpCoordinateClick $port ([int]$m.Groups[2].Value) ([int]$m.Groups[3].Value) `
        $taskX $taskY 'dock-group-open'
    Wait-SessionLockMarker $path 'Dock window chooser opened entry='
    . (Join-Path $PSScriptRoot 'qemu-qmp-screenshot.ps1')
    Save-QemuDisplaySnapshot -Port $port -Path "$path.dock-group.ppm"
    Send-QmpKeyTap $port 'up' 'dock-group-previous'
    Send-QmpKeyTap $port 'ret' 'dock-group-activate'
    Wait-SessionLockMarker $path 'Dock window chooser activated window='
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
        $taskX $taskY 'dock-group-reopen'
    Wait-SessionLockMarker $path 'Dock window chooser opened entry=' 2
    $firstRowY = $height - 48 - (28 + 2 * 56) - 4 + 28 + 28
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
        ([int][Math]::Truncate($width / 2)) $firstRowY 'dock-group-click-row'
    Wait-SessionLockMarker $path 'Dock window chooser activated window=' 2
    Write-Output 'Dock window chooser keyboard and pointer activation PASS.'
}
function Test-QmpNativeWindowControls([int]$port, [string]$path) {
    Send-QmpLaunchSearch $port $path 'clock' 'org.os.system.clock'
    Wait-SessionLockMarker $path '(Clock) bounds'
    Wait-SessionLockMarker $path 'Wayland Dock windows ready: count=3 '
    $text = Read-SerialLog $path
    $m = [regex]::Match($text,
        '\(Clock\) bounds x=(-?\d+) y=(-?\d+) width=(\d+) height=(\d+)')
    $screen = [regex]::Match($text,
        'Wayland Dock windows ready: count=3 focused=-?\d+ pointer_x=(-?\d+) pointer_y=(-?\d+) width=(\d+) height=(\d+)')
    if (-not $m.Success -or -not $screen.Success) { throw 'Native window geometry unavailable.' }
    $x = [int]$m.Groups[1].Value
    $y = [int]$m.Groups[2].Value
    $windowWidth = [int]$m.Groups[3].Value
    $width = [int]$screen.Groups[3].Value
    $height = [int]$screen.Groups[4].Value
    # QMP relative motion can accumulate drift over long pointer paths. Re-home
    # to the top-left before each precise titlebar/dock target so 40 px buttons
    # remain reachable across repeated runs.
    Send-QmpPointerHome $port $width $height 'native-maximize-home'
    Send-QmpCoordinateClick $port 0 0 `
        ($x + $windowWidth - 60) ($y - 20) 'native-maximize'
    Wait-SessionLockMarker $path 'Wayland welcome: window maximized'
    Wait-SessionLockMarker $path "Wayland welcome: resized SHM buffer to ${width}x$($height - 80)"
    Start-Sleep -Seconds 2
    Send-QmpPointerHome $port $width $height 'native-restore-home'
    Send-QmpSlowCoordinateClick $port 0 0 `
        ($width - 60) 20 'native-restore-size'
    Wait-SessionLockMarker $path 'Wayland welcome: window restored'
    $layout = Get-QmpDockLayout $width $height 3
    $clockX = $layout.Start + 2 * ($layout.Width + $layout.Gap) + [int][Math]::Truncate($layout.Width / 2)

    Send-QmpShortcutChord $port 'up'
    Wait-SessionLockMarker $path 'Wayland window shortcut maximize'
    Wait-SessionLockMarker $path 'Wayland welcome: window maximized' 2
    Start-Sleep -Seconds 2
    Send-QmpShortcutChord $port 'down'
    Wait-SessionLockMarker $path 'Wayland window shortcut restore'
    Wait-SessionLockMarker $path 'Wayland welcome: window restored' 2
    Start-Sleep -Seconds 1
    Send-QmpShortcutChord $port 'down'
    Wait-SessionLockMarker $path 'Wayland window shortcut minimize'
    Send-QmpPointerHome $port $width $height 'native-shortcut-home'
    Send-QmpSlowCoordinateClick $port $script:lastQmpPointerX `
        $script:lastQmpPointerY $clockX ($height - 24) 'native-shortcut-restore-task'
    Wait-SessionLockMarker $path 'Wayland Dock restored minimized window and focus'
    Write-Output 'Native window keyboard Meta+Up/Meta+Down control PASS.'

    $minX = $x + $windowWidth - 100
    $titleY = $y - 20
    Send-QmpPointerHome $port $width $height 'native-minimize-home'
    Send-QmpRelativeMove $port $minX $titleY 'native-minimize-position'
    Start-Sleep -Milliseconds 700
    $minimizeCount = ([regex]::Matches((Read-SerialLog $path),
        'Wayland window decoration minimize')).Count
    Send-QmpLeftButtonDown $port 'native-minimize-cancel'
    Start-Sleep -Milliseconds 400
    Send-QmpRelativeMove $port -60 0 'native-minimize-leave'
    Start-Sleep -Milliseconds 400
    Send-QmpLeftButtonUp $port 'native-minimize-cancel'
    Start-Sleep -Milliseconds 700
    if (([regex]::Matches((Read-SerialLog $path),
            'Wayland window decoration minimize')).Count -ne $minimizeCount) {
        throw 'A window button activated after release outside its bounds.'
    }
    Send-QmpRelativeMove $port 60 0 'native-minimize-return-position'
    Start-Sleep -Milliseconds 500
    Send-QmpLeftButtonDown $port 'native-minimize-reenter'
    Start-Sleep -Milliseconds 400
    Send-QmpRelativeMove $port 40 0 'native-minimize-cross-maximize'
    Start-Sleep -Milliseconds 400
    Send-QmpRelativeMove $port -40 0 'native-minimize-reenter'
    Start-Sleep -Milliseconds 400
    Send-QmpLeftButtonUp $port 'native-minimize-reenter'
    $script:lastQmpPointerX = $minX
    $script:lastQmpPointerY = $titleY
    Wait-SessionLockMarker $path 'Wayland window decoration minimize'
    Send-QmpPointerHome $port $width $height 'native-restore-task-home'
    Send-QmpSlowCoordinateClick $port 0 0 `
        $clockX ($height - 24) 'native-restore-task'
    Wait-SessionLockMarker $path 'Wayland Dock restored minimized window and focus' 2
    Send-QmpPointerHome $port $width $height 'native-close-home'
    Send-QmpSlowCoordinateClick $port 0 0 `
        ($x + $windowWidth - 20) ($y - 20) 'native-close'
    Wait-SessionLockMarker $path 'Wayland welcome: toplevel close received'
    Write-Output 'Native window maximize, restore, minimize and close PASS.'
}
function Test-QmpTitlebarDoubleClick([int]$port, [string]$path) {
    Send-QmpLaunchSearch $port $path 'clock' 'org.os.system.clock'
    Wait-SessionLockMarker $path '(Clock) bounds'
    Wait-SessionLockMarker $path 'Wayland Dock windows ready: count=3 '
    $text = Read-SerialLog $path
    $window = [regex]::Match($text,
        'auto-activated instance \d+ window (\d+) \(Clock\) bounds x=(-?\d+) y=(-?\d+) width=(\d+) height=(\d+)')
    $screen = [regex]::Match($text,
        'Wayland Dock windows ready: count=3 focused=-?\d+ pointer_x=(-?\d+) pointer_y=(-?\d+) width=(\d+) height=(\d+)')
    if (-not $window.Success -or -not $screen.Success) {
        throw 'Titlebar double-click window geometry unavailable.'
    }
    $clockWindow = [int]$window.Groups[1].Value
    $x = [int]$window.Groups[2].Value
    $y = [int]$window.Groups[3].Value
    $windowWidth = [int]$window.Groups[4].Value
    $width = [int]$screen.Groups[3].Value
    $height = [int]$screen.Groups[4].Value
    . (Join-Path $PSScriptRoot 'qemu-qmp-screenshot.ps1')
    Start-Sleep -Milliseconds 600
    Save-QemuDisplaySnapshot -Port $port -Path "$path.titlebar-normal.ppm"
    # Hover (without clicking) the close control to capture its Windows-style
    # red hover state on the server-drawn title bar.
    Send-QmpPointerHome $port $width $height 'titlebar-hover-home'
    Send-QmpRelativeMove $port ($x + $windowWidth - 23) ($y - 16) 'titlebar-hover-close'
    Start-Sleep -Milliseconds 500
    Save-QemuDisplaySnapshot -Port $port -Path "$path.titlebar-close-hover.ppm"
    Send-QmpPointerHome $port $width $height 'titlebar-double-home-normal'
    Send-QmpDoubleClick $port 0 0 ($x + [int][Math]::Floor($windowWidth / 2)) `
        ($y - 20) 'titlebar-double-maximize'
    Wait-SessionLockMarker $path "Wayland titlebar double-click toggled window=$clockWindow"
    Wait-SessionLockMarker $path "Wayland window decoration maximize window=$clockWindow"
    Wait-SessionLockMarker $path 'Wayland welcome: window maximized'
    Wait-SessionLockMarker $path "Wayland welcome: resized SHM buffer to ${width}x$($height - 80)"
    Start-Sleep -Seconds 2
    Save-QemuDisplaySnapshot -Port $port -Path "$path.titlebar-maximized.ppm"
    Send-QmpPointerHome $port $width $height 'titlebar-double-home-maximized'
    Send-QmpDoubleClick $port 0 0 ([int][Math]::Floor($width / 2)) 18 `
        'titlebar-double-restore'
    Wait-SessionLockMarker $path "Wayland titlebar double-click toggled window=$clockWindow" 2
    Wait-SessionLockMarker $path "Wayland window decoration maximize window=$clockWindow" 2
    Wait-SessionLockMarker $path 'Wayland welcome: window restored'
    Write-Output 'Titlebar double-click maximize/restore PASS.'
}
function Test-QmpSnapPicker([int]$port, [string]$path) {
    Send-QmpLaunchSearch $port $path 'clock' 'org.os.system.clock'
    Wait-SessionLockMarker $path '(Clock) bounds'
    Wait-SessionLockMarker $path 'Wayland Dock windows ready: count=3 '
    Send-QmpWelcomeWindowMenuAction $port 4
    Wait-SessionLockMarker $path 'Window snap picker opened candidates='
    Send-QmpKeyTap $port 'esc' 'snap-picker-cancel'
    Wait-SessionLockMarker $path 'Window snap picker cancelled'
    Send-QmpWelcomeWindowMenuAction $port 4
    Wait-SessionLockMarker $path 'Window snap picker opened candidates=' 2
    $text = Read-SerialLog $path
    $screen = [regex]::Match($text, 'Wayland Dock windows ready: count=3 focused=-?\d+ pointer_x=(-?\d+) pointer_y=(-?\d+) width=(\d+) height=(\d+)')
    $candidates = [regex]::Matches($text, 'Window snap picker opened candidates=(\d+)')
    if (-not $screen.Success -or -not $candidates.Count) { throw 'Snap picker geometry unavailable.' }
    $width = [int]$screen.Groups[3].Value; $height = [int]$screen.Groups[4].Value
    $count = [int]$candidates[$candidates.Count - 1].Groups[1].Value
    $panelWidth = [Math]::Min(360, [int][Math]::Floor($width / 2) - 8)
    $visible = [Math]::Min($count, [int][Math]::Floor(($height - 48 - 36) / 48))
    $x = [int][Math]::Floor($width / 2) + [int][Math]::Floor(($width / 2 - $panelWidth) / 2) + 20
    $y = [int][Math]::Floor(($height - 48 - (28 + 48 * $visible)) / 2) + 28 + 24
    . (Join-Path $PSScriptRoot 'qemu-qmp-screenshot.ps1')
    Save-QemuDisplaySnapshot -Port $port -Path "$path.snap-picker.ppm"
    Send-QmpCoordinateClick $port ([int]$screen.Groups[1].Value) ([int]$screen.Groups[2].Value) `
        $x $y 'snap-picker-click'
    Wait-SessionLockMarker $path 'Window snap picker selected window='
    Send-QmpWelcomeWindowMenuAction $port 5
    Wait-SessionLockMarker $path 'Window snap picker opened candidates=' 3
    Send-QmpKeyTap $port 'down' 'snap-picker-next'
    Send-QmpKeyTap $port 'ret' 'snap-picker-confirm'
    Wait-SessionLockMarker $path 'Window snap picker selected window=' 2
    Start-Sleep -Seconds 2
    $text = Read-SerialLog $path
    if ($text.Contains('error in client communication') -or
        $text.Contains('keyboard grab requires')) {
        throw 'Snap picker caused a Wayland client protocol error.'
    }
    Write-Output 'Window snap picker cancellation, pointer and keyboard selection PASS.'
}
function Wait-SplitResizeMarker([string]$path, [string]$marker, [int]$count = 1) {
    $until = [DateTime]::UtcNow.AddSeconds(25)
    while ([DateTime]::UtcNow -lt $until) {
        $text = Read-SerialLog $path
        if ([regex]::Matches($text, [regex]::Escape($marker)).Count -ge $count) { return }
        if ($text.Contains('KERNEL PANIC')) { throw "Kernel panic; inspect $path" }
        Start-Sleep -Milliseconds 200
    }
    throw "Timed out waiting for $marker in $path"
}

function Test-QmpSplitResize([int]$port, [string]$path) {
    Send-QmpLaunchSearch $port $path 'clock' 'org.os.system.clock'
    Wait-SessionLockMarker $path '(Clock) bounds'
    Wait-SessionLockMarker $path 'Wayland Dock windows ready: count=3 '
    Send-QmpWelcomeWindowMenuAction $port 4
    Wait-SessionLockMarker $path 'Window snap picker opened candidates='
    Send-QmpKeyTap $port 'ret' 'split-picker-confirm'
    Wait-SessionLockMarker $path 'Window snap picker selected window='
    Start-Sleep -Seconds 3
    $text = Read-SerialLog $path
    $screen = [regex]::Match($text, 'Wayland Dock windows ready: count=3 focused=-?\d+ pointer_x=(-?\d+) pointer_y=(-?\d+) width=(\d+) height=(\d+)')
    if (-not $screen.Success) { throw 'Split resize screen geometry unavailable.' }
    $px = [int]$screen.Groups[1].Value; $py = [int]$screen.Groups[2].Value
    $width = [int]$screen.Groups[3].Value; $height = [int]$screen.Groups[4].Value
    $split = [int][Math]::Floor($width / 2); $y = [int][Math]::Floor($height / 3)
    Send-QmpRelativeMove $port ($split - $px) ($y - $py) 'split-divider'
    Start-Sleep -Milliseconds 500
    Send-QmpLeftButtonDown $port 'split-divider'
    Wait-SplitResizeMarker $path "Window split resize started x=$split"
    foreach ($target in @(($split + 80), ($split - 80))) {
        Send-QmpRelativeMove $port ($target - $split) 0 "split-to-$target"
        Wait-SplitResizeMarker $path "Window split resize requested x=$target"
        Wait-SplitResizeMarker $path "x=0 width=$target"
        Wait-SplitResizeMarker $path "x=$target width=$($width - $target)"
        Wait-SplitResizeMarker $path 'Window split presentation paired'
        $split = $target
    }
    Send-QmpLeftButtonUp $port 'split-divider'
    # Replace the left window through the picker while retaining the divider.
    Send-QmpWelcomeWindowMenuAction $port 5
    Wait-SessionLockMarker $path 'Window snap picker opened candidates=' 2
    Send-QmpKeyTap $port 'ret' 'split-replacement-confirm'
    Wait-SessionLockMarker $path 'Window snap picker selected window=' 2
    Wait-SplitResizeMarker $path "Wayland window tile applied edge=1 width=$split "
    Start-Sleep -Seconds 2
    $next = $split + 40
    Send-QmpLeftButtonDown $port 'split-replacement-divider'
    Wait-SplitResizeMarker $path "Window split resize started x=$split"
    Send-QmpRelativeMove $port 40 0 'split-replacement-drag'
    Wait-SplitResizeMarker $path "Window split resize requested x=$next"
    Wait-SplitResizeMarker $path "x=0 width=$next"
    Wait-SplitResizeMarker $path "x=$next width=$($width - $next)"
    Send-QmpLeftButtonUp $port 'split-replacement-divider'
    Send-QmpWelcomeResize $port
    $keyboardSplit = $next + 16
    Wait-SplitResizeMarker $path "Window split resize started x=$next input=2"
    Wait-SplitResizeMarker $path "Window split resize requested x=$keyboardSplit"
    Wait-SplitResizeMarker $path "x=0 width=$keyboardSplit"
    Wait-SplitResizeMarker $path "x=$keyboardSplit width=$($width - $keyboardSplit)"
    Send-QmpAltF8 $port
    Wait-SplitResizeMarker $path "Window split resize started x=$keyboardSplit input=2"
    Send-QmpKeyTap $port 'left' 'split-keyboard-left'
    Wait-SplitResizeMarker $path "Window split resize requested x=$next"
    Send-QmpKeyTap $port 'esc' 'split-keyboard-cancel'
    Wait-SessionLockMarker $path "Window split resize requested x=$keyboardSplit" 2
    Wait-SplitResizeMarker $path "x=0 width=$keyboardSplit" 2
    Wait-SplitResizeMarker $path "x=$keyboardSplit width=$($width - $keyboardSplit)" 2
    Write-Output 'Shared split drag, replacement, keyboard resize and cancel PASS.'
}

function Test-QmpWindowSnap([int]$port, [string]$path) {
    Send-QmpLaunchSearch $port $path 'clock' 'org.os.system.clock'
    Wait-SessionLockMarker $path '(Clock) bounds'
    Wait-SessionLockMarker $path 'Wayland Dock windows ready: count=3 '
    $text = Read-SerialLog $path
    $window = [regex]::Match($text, '\(Clock\) bounds x=(-?\d+) y=(-?\d+) width=(\d+) height=(\d+)')
    $screen = [regex]::Match($text, 'Wayland Dock windows ready: count=3 focused=-?\d+ pointer_x=(-?\d+) pointer_y=(-?\d+) width=(\d+) height=(\d+)')
    if (-not $window.Success -or -not $screen.Success) { throw 'Window snap geometry unavailable.' }
    $sw = [int]$screen.Groups[3].Value; $sh = [int]$screen.Groups[4].Value
    $px = [int]$screen.Groups[1].Value; $py = [int]$screen.Groups[2].Value
    $titleX = [int]$window.Groups[1].Value + 80
    $titleY = [int]$window.Groups[2].Value - 20
    $workHeight = $sh - 48
    # Drag the clock next to the File Manager, stopping a few pixels short of
    # the shared edges. The compositor should align their decorated frames.
    $fileWindow = [regex]::Match($text,
        '\(File Manager\) bounds x=(-?\d+) y=(-?\d+) width=(\d+) height=(\d+)')
    if (-not $fileWindow.Success) { throw 'File Manager geometry unavailable for sibling snap.' }
    $clockX = [int]$window.Groups[1].Value
    $clockY = [int]$window.Groups[2].Value
    $snapX = [int]$fileWindow.Groups[1].Value - [int]$window.Groups[3].Value - 8
    $snapY = [int]$fileWindow.Groups[2].Value
    Send-QmpRelativeMove $port ($titleX - $px) ($titleY - $py) 'sibling-title'
    Start-Sleep -Milliseconds 600
    Send-QmpLeftButtonDown $port 'sibling-drag'
    Start-Sleep -Milliseconds 500
    $dx = $snapX + 5 - $clockX
    $dy = $snapY + 3 - $clockY
    Send-QmpRelativeMove $port $dx $dy 'sibling-drag'
    Start-Sleep -Milliseconds 800
    Send-QmpLeftButtonUp $port 'sibling-drag'
    Wait-SessionLockMarker $path "Wayland window sibling snap released x=$snapX y=$snapY horizontal=1 vertical=1"
    $px = $titleX + $dx; $py = $titleY + $dy
    $titleX = $snapX + 80; $titleY = $snapY - 20
    Write-Output 'Window sibling edge snapping PASS.'
    foreach ($tile in @(3, 4, 6, 5)) {
        Send-QmpRelativeMove $port ($titleX - $px) ($titleY - $py) "snap-$tile-title"
        Start-Sleep -Milliseconds 600
        Send-QmpLeftButtonDown $port "snap-$tile"
        Start-Sleep -Milliseconds 500
        $right = $tile -in @(4, 6); $bottom = $tile -in @(5, 6)
        $tx = if ($right) { $sw - 1 } else { 0 }
        $ty = if ($bottom) { $sh - 1 } else { 0 }
        $overshootX = if ($right) { 30 } else { -30 }
        $overshootY = if ($bottom) { 30 } else { -30 }
        Send-QmpRelativeMove $port ($tx - $titleX + $overshootX) `
            ($ty - $titleY + $overshootY) "snap-$tile-drag"
        Start-Sleep -Milliseconds 1000
        . (Join-Path $PSScriptRoot 'qemu-qmp-screenshot.ps1')
        $snapshot = "$path.snap-$tile.ppm"
        Save-QemuDisplaySnapshot -Port $port -Path $snapshot
        & python (Join-Path $PSScriptRoot '../tests/window_snap_snapshot.py') $snapshot $tile
        if ($LASTEXITCODE) { throw "Snap preview missing for tile $tile." }
        Send-QmpLeftButtonUp $port "snap-$tile"
        $tileWidth = if ($right) { $sw - [int][math]::Floor($sw / 2) } else { [int][math]::Floor($sw / 2) }
        $tileHeight = if ($bottom) { $workHeight - [int][math]::Floor($workHeight / 2) - 40 } else { [int][math]::Floor($workHeight / 2) - 40 }
        $frameX = if ($right) { [int][math]::Floor($sw / 2) } else { 0 }
        $frameY = if ($bottom) { [int][math]::Floor($workHeight / 2) } else { 0 }
        Wait-SessionLockMarker $path "Wayland window tile applied edge=$tile width=$tileWidth height=$tileHeight x=$frameX y=$frameY"
        Start-Sleep -Milliseconds 1000
        $px = $tx; $py = $ty
        $titleX = if ($right) { [int][math]::Floor($sw / 2) + 80 } else { 80 }
        $titleY = if ($bottom) { [int][math]::Floor($workHeight / 2) + 20 } else { 20 }
    }
    Write-Output 'Window corner snap previews and tile application PASS.'
}
function Test-QmpWindowSnapSettings([int]$port, [string]$path, [bool]$resume) {
    Send-QmpLaunchSearch $port $path 'settings' 'org.os.system.settings'
    Wait-SessionLockMarker $path 'Settings keyboard focus entered'
    Send-QmpKeyTap $port 'end' 'snap-settings-last-category'
    Send-QmpKeyTap $port 'up' 'snap-settings-category'
    Send-QmpKeyTap $port 'ret' 'snap-settings-open'
    Send-QmpKeyTap $port 'ret' 'snap-settings-controls'
    $expected = if ($resume) { 16 } else { 12 }
    Wait-SessionLockMarker $path "Settings window snap: loaded distance=$expected"
    if ($resume) {
        Send-QmpKeyTap $port 'd' 'snap-settings-reset'
        Wait-SessionLockMarker $path 'Settings: window snap distance changed to 12 pixels'
        Write-Output 'Window snap preference restored after reboot and reset PASS.'
        return
    }
    foreach ($i in 1..3) { Send-QmpKeyTap $port 'right' 'snap-settings-increase' }
    Wait-SessionLockMarker $path 'Settings: window snap distance changed to 24 pixels'
    foreach ($i in 1..6) { Send-QmpKeyTap $port 'left' 'snap-settings-disable' }
    Wait-SessionLockMarker $path 'Settings: window snap distance changed to 0 pixels'
    foreach ($i in 1..4) { Send-QmpKeyTap $port 'right' 'snap-settings-restore' }
    Wait-SessionLockMarker $path 'Settings: window snap distance changed to 16 pixels' 3
    Write-Output 'Window snap preference adjustment and disable PASS.'
}
function Test-QmpDesktopAccent([int]$port, [string]$path, [bool]$resume) {
    Send-QmpLaunchSearch $port $path 'settings' 'org.os.system.settings'
    Wait-SessionLockMarker $path 'Settings keyboard focus entered'
    Send-QmpKeyTap $port 'home' 'accent-settings-first-category'
    foreach ($i in 1..6) { Send-QmpKeyTap $port 'down' 'accent-settings-color-category' }
    Send-QmpKeyTap $port 'ret' 'accent-settings-open'
    Send-QmpKeyTap $port 'ret' 'accent-settings-controls'
    $expected = if ($resume) { 2 } else { 0 }
    Wait-SessionLockMarker $path "Settings desktop accent: loaded=$expected"
    if ($resume) {
        foreach ($i in 1..2) { Send-QmpKeyTap $port 'left' 'accent-settings-reset' }
        Wait-SessionLockMarker $path 'Settings: desktop accent changed to 0'
        Write-Output 'Desktop accent restored after reboot and reset PASS.'
    } else {
        foreach ($i in 1..2) { Send-QmpKeyTap $port 'right' 'accent-settings-select' }
        Wait-SessionLockMarker $path 'Settings: desktop accent changed to 2'
        $serial = Get-Content -LiteralPath $path -Raw
        $matches = [regex]::Matches($serial, 'Wayland Dock windows ready: count=\d+ focused=-?\d+ pointer_x=(-?\d+) pointer_y=(-?\d+) width=(\d+) height=(\d+)')
        if (-not $matches.Count) { throw 'Taskbar geometry unavailable.' }
        $screen = $matches[$matches.Count - 1]
        $width = [int]$screen.Groups[3].Value
        $height = [int]$screen.Groups[4].Value
        if ($width -lt 640 -or $height -lt 80) { throw 'Taskbar status area unavailable.' }
        Send-QmpCoordinateClick $port ([int]$screen.Groups[1].Value) ([int]$screen.Groups[2].Value) `
            ($width - 72) ($height - 24) 'taskbar-notification-center'
        Wait-SessionLockMarker $path 'Wayland taskbar opened Notification Center'
        Wait-SessionLockMarker $path '(Notification Center) bounds'
        Send-QmpCoordinateClick $port ($width - 72) ($height - 24) `
            ($width - 72) ($height - 24) 'taskbar-notification-center-refocus'
        Wait-SessionLockMarker $path 'Wayland taskbar activated Notification Center'
        . (Join-Path $PSScriptRoot 'qemu-qmp-screenshot.ps1')
        Save-QemuDisplaySnapshot -Port $port -Path "$path.desktop.ppm"
        Write-Output 'Desktop accent selection PASS.'
    }
}
function Test-QmpDesktopLauncherGrid([int]$port, [string]$path) {
    $serial = Read-SerialLog $path
    $matches = [regex]::Matches($serial, 'Wayland Dock windows ready: count=\d+ focused=-?\d+ pointer_x=(-?\d+) pointer_y=(-?\d+) width=(\d+) height=(\d+)')
    if (-not $matches.Count) { throw 'Launcher geometry unavailable.' }
    $m = $matches[$matches.Count - 1]
    $px = [int]$m.Groups[1].Value; $py = [int]$m.Groups[2].Value
    if ($script:lastQmpPointerX -ge 0 -and $script:lastQmpPointerY -ge 0) {
        $px = $script:lastQmpPointerX; $py = $script:lastQmpPointerY
    }
    $width = [int]$m.Groups[3].Value; $height = [int]$m.Groups[4].Value
    if ($width -lt 640 -or $height -lt 480) { throw 'Grid requires a larger display.' }
    Send-QmpShortcutChord $port 'spc'
    Start-Sleep -Milliseconds 500
    . (Join-Path $PSScriptRoot 'qemu-qmp-screenshot.ps1')
    Save-QemuDisplaySnapshot -Port $port -Path "$path.launcher-grid.ppm"
    Send-QmpKeyTap $port 'down' 'launcher-grid-first'
    Send-QmpKeyTap $port 'right' 'launcher-grid-second'
    Send-QmpKeyTap $port 'ret' 'launcher-grid-activate'
    Wait-SessionLockMarker $path 'Wayland Dock launched org.os.example.hello'
    Send-QmpDockLauncherSmoke $port $px $py $width $height 1
    Wait-SessionLockMarker $path 'Wayland Dock launched org.os.example.hello' 2
    Send-QmpShortcutChord $port 'spc'
    Start-Sleep -Milliseconds 300
    $position = Get-QmpLauncherItemPosition $width $height $appCatalogCount 1
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
        ($position.X + 52) ($position.Y - 35) 'launcher-grid-pin'
    Wait-SessionLockMarker $path 'Dock pin added entry='
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
        ($position.X + 52) ($position.Y - 35) 'launcher-grid-unpin'
    Wait-SessionLockMarker $path 'Dock pin removed entry='
    Send-QmpKeyTap $port 'esc' 'launcher-grid-close'
    Write-Output 'Desktop launcher grid keyboard, pointer and pin controls PASS.'
}
function Get-QmpLauncherLayout([string]$path) {
    $text = Read-SerialLog $path
    $matches = [regex]::Matches($text,
        'Dock launcher layout x=(\d+) y=(\d+) width=(\d+) height=(\d+) pinned_height=(\d+) recent_height=(\d+)')
    if (-not $matches.Count) { throw 'Launcher layout unavailable.' }
    $m = $matches[$matches.Count - 1]
    $x = [int]$m.Groups[1].Value; $y = [int]$m.Groups[2].Value
    $width = [int]$m.Groups[3].Value
    $pinnedHeight = [int]$m.Groups[5].Value
    $cellWidth = [int][Math]::Truncate(($width - 16) / 4)
    $sectionsTop = $y + 2 + 48
    return @{
        X = $x; Y = $y; CellWidth = $cellWidth
        PinnedX = $x + 8 + [int][Math]::Truncate($cellWidth / 2)
        PinnedY = $sectionsTop + 28 + 42
        RecentX = $x + 8 + [int][Math]::Truncate($cellWidth / 2)
        RecentY = $sectionsTop + $pinnedHeight + 28 + 42
    }
}
function Get-QmpLauncherScreenSize([string]$path) {
    $text = Read-SerialLog $path
    $matches = [regex]::Matches($text,
        'Wayland Dock windows ready: count=\d+ focused=-?\d+ pointer_x=-?\d+ pointer_y=-?\d+ width=(\d+) height=(\d+)')
    if (-not $matches.Count) { throw 'Launcher screen geometry unavailable.' }
    $m = $matches[$matches.Count - 1]
    $pointer = [regex]::Match($text,
        'Wayland Dock windows ready: count=\d+ focused=-?\d+ pointer_x=(-?\d+) pointer_y=(-?\d+)')
    if (-not $pointer.Success) { throw 'Launcher pointer geometry unavailable.' }
    return @{ Width = [int]$m.Groups[1].Value; Height = [int]$m.Groups[2].Value
              PointerX = [int]$pointer.Groups[1].Value
              PointerY = [int]$pointer.Groups[2].Value }
}
function Test-QmpLauncherStartMenu([int]$port, [string]$path, [bool]$resume) {
    $helloEntry = [uint64]0x70B39CE6B6A37CE7
    if ($resume) {
        Wait-SessionLockMarker $path 'Dock pins restored count=1'
        Wait-SessionLockMarker $path 'Launcher recent apps restored count=3'
        Wait-SessionLockMarker $path 'Launcher recent recorded entry=6 count=3'
    } else {
        Wait-SessionLockMarker $path 'Launcher recent recorded entry=6 count=1'
    }
    Wait-SessionLockMarker $path 'File Manager: keyboard focus entered'
    $screen = Get-QmpLauncherScreenSize $path
    $width = $screen.Width; $height = $screen.Height
    # The QEMU profile starts without default Dock pins. Cell coordinates come
    # from the compositor's own launcher layout line for each open. Relative
    # motion can lose a large first step while a just-launched app is still
    # starting, so each click re-homes to the top-left and moves slowly.
    if ($resume) {
        # Restored pinned: Clock. Restored recent: File Manager, Hello (Clock is
        # omitted from Recent while it is pinned).
        Send-QmpShortcutChord $port 'spc'
        Wait-SessionLockMarker $path 'Dock launcher opened pinned=1 recent=2' 2
        $layout = Get-QmpLauncherLayout $path
        Send-QmpPointerHome $port $width $height 'start-menu-resume-home-one'
        Send-QmpSlowCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
            $layout.RecentX $layout.RecentY 'start-menu-resume-recent-first'
        Wait-SessionLockMarker $path 'Wayland Dock launched org.os.system.file-manager' 2
        Start-Sleep -Milliseconds 1500
        Send-QmpShortcutChord $port 'spc'
        Wait-SessionLockMarker $path 'Dock launcher opened pinned=1 recent=2' 3
        $layout = Get-QmpLauncherLayout $path
        Send-QmpPointerHome $port $width $height 'start-menu-resume-home-two'
        Send-QmpSlowCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
            ($layout.RecentX + $layout.CellWidth) $layout.RecentY `
            'start-menu-resume-recent-second'
        Wait-SessionLockMarker $path 'Wayland Dock launched org.os.example.hello'
        Write-Output 'Start menu pinned/recent apps restored after reboot PASS.'
        return
    }
    # Pin Clock through the existing launcher search and F2 Dock-pin control.
    Send-QmpShortcutChord $port 'spc'
    Wait-SessionLockMarker $path 'Dock launcher opened pinned=0 recent=1'
    foreach ($key in @('c', 'l', 'o', 'c', 'k')) {
        Send-QmpKeyTap $port $key 'start-menu-pin-search'
    }
    Send-QmpKeyTap $port 'f2' 'start-menu-pin-toggle'
    Wait-SessionLockMarker $path 'Dock pin added entry=7'
    Send-QmpKeyTap $port 'esc' 'start-menu-pin-close'
    Wait-SessionLockMarker $path 'Wayland Dock keyboard dismissal handled'
    # The pinned section now holds the real persisted Clock pin.
    Send-QmpShortcutChord $port 'spc'
    Wait-SessionLockMarker $path 'Dock launcher opened pinned=1 recent=1'
    $layout = Get-QmpLauncherLayout $path
    Send-QmpPointerHome $port $width $height 'start-menu-pinned-home'
    Send-QmpSlowCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
        $layout.PinnedX $layout.PinnedY 'start-menu-pinned-first'
    Wait-SessionLockMarker $path 'Wayland Dock launched org.os.system.clock'
    Wait-SessionLockMarker $path '(Clock) bounds'
    Wait-SessionLockMarker $path 'Launcher recent recorded entry=7 count=2'
    Start-Sleep -Milliseconds 1500
    Send-QmpShortcutChord $port 'spc'
    Wait-SessionLockMarker $path 'Dock launcher opened pinned=1 recent=1' 2
    $layout = Get-QmpLauncherLayout $path
    Send-QmpPointerHome $port $width $height 'start-menu-recent-home'
    Send-QmpSlowCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
        $layout.RecentX $layout.RecentY 'start-menu-recent-first'
    Wait-SessionLockMarker $path 'Wayland Dock launched org.os.system.file-manager' 2
    Wait-SessionLockMarker $path '(File Manager) bounds' 2
    Start-Sleep -Milliseconds 1500
    Send-QmpShortcutChord $port 'spc'
    Wait-SessionLockMarker $path 'Dock launcher opened pinned=1 recent=1' 3
    Send-QmpKeyTap $port 'down' 'start-menu-apps-first'
    Send-QmpKeyTap $port 'right' 'start-menu-apps-second'
    Send-QmpKeyTap $port 'ret' 'start-menu-apps-launch'
    Wait-SessionLockMarker $path 'Wayland Dock launched org.os.example.hello'
    Wait-SessionLockMarker $path "Launcher recent recorded entry=$helloEntry count=3"
    Start-Sleep -Milliseconds 1500
    Send-QmpShortcutChord $port 'spc'
    Wait-SessionLockMarker $path 'Dock launcher opened pinned=1 recent=2'
    $layout = Get-QmpLauncherLayout $path
    Send-QmpPointerHome $port $width $height 'start-menu-recent-second-home'
    Send-QmpSlowCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
        ($layout.RecentX + $layout.CellWidth) $layout.RecentY `
        'start-menu-recent-second'
    Wait-SessionLockMarker $path 'Wayland Dock launched org.os.system.file-manager' 3
    Write-Output 'Start menu pinned section, recent section, search and persistence write PASS.'
}
function Get-QmpWindowsStartLayout([string]$path) {
    $text = Read-SerialLog $path
    $matches = [regex]::Matches($text,
        'Windows Start menu layout x=(\d+) y=(\d+) width=(\d+) height=(\d+) search_x=(\d+) search_y=(\d+) search_width=(\d+) search_height=(\d+) pin_columns=(\d+) pinned_top=(\d+) recommended_top=(\d+) list_top=(\d+) list_rows=(\d+) footer_y=(\d+) all_apps_x=(\d+) all_apps_y=(\d+) all_apps_width=(\d+) lock_x=(\d+) lock_width=(\d+) pin_heading=(\d+) pinned_cell_height=(\d+) recommended_cell_height=(\d+)')
    if (-not $matches.Count) { throw 'Windows Start menu layout unavailable.' }
    $m = $matches[$matches.Count - 1]
    return @{
        X = [int]$m.Groups[1].Value; Y = [int]$m.Groups[2].Value
        Width = [int]$m.Groups[3].Value; Height = [int]$m.Groups[4].Value
        SearchX = [int]$m.Groups[5].Value; SearchY = [int]$m.Groups[6].Value
        SearchWidth = [int]$m.Groups[7].Value; SearchHeight = [int]$m.Groups[8].Value
        PinColumns = [int]$m.Groups[9].Value; PinnedTop = [int]$m.Groups[10].Value
        RecommendedTop = [int]$m.Groups[11].Value; ListTop = [int]$m.Groups[12].Value
        ListRows = [int]$m.Groups[13].Value; FooterY = [int]$m.Groups[14].Value
        AllAppsX = [int]$m.Groups[15].Value; AllAppsY = [int]$m.Groups[16].Value
        AllAppsWidth = [int]$m.Groups[17].Value
        LockX = [int]$m.Groups[18].Value; LockWidth = [int]$m.Groups[19].Value
        PinHeading = [int]$m.Groups[20].Value
        PinnedCellHeight = [int]$m.Groups[21].Value
        RecommendedCellHeight = [int]$m.Groups[22].Value
    }
}
function Test-QmpWindowsStartMenu([int]$port, [string]$path) {
    $serial = Read-SerialLog $path
    $screen = [regex]::Match($serial,
        'Wayland compositor service ready at /os-wayland-0 width=(\d+) height=(\d+) pointer_x=(-?\d+) pointer_y=(-?\d+)')
    if (-not $screen.Success) { throw 'Desktop geometry unavailable for the Windows Start menu.' }
    $width = [int]$screen.Groups[1].Value
    $height = [int]$screen.Groups[2].Value
    if ($width -lt 640 -or $height -lt 480) {
        throw 'The Windows Start menu acceptance requires a 640x480 or larger display.'
    }
    if ($script:lastQmpPointerX -lt 0 -or $script:lastQmpPointerY -lt 0) {
        $script:lastQmpPointerX = [int]$screen.Groups[3].Value
        $script:lastQmpPointerY = [int]$screen.Groups[4].Value
    }
    $startX = 32
    $startY = $height - 24
    . (Join-Path $PSScriptRoot 'qemu-qmp-screenshot.ps1')

    # Bare Windows key opens the same Start panel; Escape closes it again.
    Send-QmpMetaTap $port 'windows-start-key-open'
    Wait-SessionLockMarker $path 'Windows Start menu opened page=home'
    Wait-SessionLockMarker $path 'Windows Start menu Acrylic applied'
    Save-QemuDisplaySnapshot -Port $port -Path "$path.windows-start-home.ppm"
    Send-QmpKeyTap $port 'esc' 'windows-start-escape'
    Wait-SessionLockMarker $path 'Wayland Dock keyboard dismissal handled'

    # Click the Start button, then launch the first pinned app by keyboard.
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
        $startX $startY 'windows-start-click-open-one'
    Wait-SessionLockMarker $path 'Windows Start menu opened page=home' 2
    Send-QmpKeyTap $port 'down' 'windows-start-pinned-select'
    Wait-SessionLockMarker $path 'Windows Start menu selection section=pinned app=org.os.system.file-manager'
    Send-QmpKeyTap $port 'ret' 'windows-start-pinned-launch'
    Wait-SessionLockMarker $path 'Wayland Dock launched org.os.system.file-manager'
    Wait-SessionLockMarker $path 'File Manager: keyboard focus entered'

    # Search filters the catalog and Enter launches the first result.
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
        $startX $startY 'windows-start-click-open-two'
    Wait-SessionLockMarker $path 'Windows Start menu opened page=home' 3
    foreach ($key in @('c', 'l', 'o', 'c', 'k')) {
        Send-QmpKeyTap $port $key 'windows-start-search-clock'
    }
    Save-QemuDisplaySnapshot -Port $port -Path "$path.windows-start-search.ppm"
    Send-QmpKeyTap $port 'ret' 'windows-start-search-launch'
    Wait-SessionLockMarker $path 'Wayland Dock launched org.os.system.clock'
    Wait-SessionLockMarker $path '(Clock) bounds'

    # All apps is a real page; its first row is the first catalog app.
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
        $startX $startY 'windows-start-click-open-three'
    Wait-SessionLockMarker $path 'Windows Start menu opened page=home' 4
    $layout = Get-QmpWindowsStartLayout $path
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
        ($layout.AllAppsX + [int][Math]::Truncate($layout.AllAppsWidth / 2)) `
        ($layout.AllAppsY + 24) 'windows-start-all-apps'
    Wait-SessionLockMarker $path 'Windows Start menu page=all-apps'
    Save-QemuDisplaySnapshot -Port $port -Path "$path.windows-start-all-apps.ppm"
    Send-QmpKeyTap $port 'down' 'windows-start-all-apps-select'
    Send-QmpKeyTap $port 'ret' 'windows-start-all-apps-launch'
    Wait-SessionLockMarker $path 'Wayland Dock launched org.os.system.welcome'

    # Up from an empty selection enters the Recommended grid.
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
        $startX $startY 'windows-start-click-open-four'
    Wait-SessionLockMarker $path 'Windows Start menu opened page=home' 5
    Send-QmpKeyTap $port 'up' 'windows-start-recommended-select'
    Wait-SessionLockMarker $path 'Windows Start menu selection section=recommended'
    Save-QemuDisplaySnapshot -Port $port -Path "$path.windows-start-recommended.ppm"
    Send-QmpKeyTap $port 'esc' 'windows-start-recommended-close'
    Wait-SessionLockMarker $path 'Wayland Dock keyboard dismissal handled' 2
    Write-Output 'Windows-style Start menu key, click, search, Pinned, All apps and Recommended PASS.'
}
function Test-QmpDesktopContext([int]$port, [string]$path) {
    $serial = Read-SerialLog $path
    $matches = [regex]::Matches($serial, 'Wayland Dock windows ready: count=\d+ focused=-?\d+ pointer_x=(-?\d+) pointer_y=(-?\d+) width=(\d+) height=(\d+)')
    if (-not $matches.Count) { throw 'Desktop context geometry unavailable.' }
    $m = $matches[$matches.Count - 1]
    $px = [int]$m.Groups[1].Value; $py = [int]$m.Groups[2].Value
    if ($script:lastQmpPointerX -ge 0 -and $script:lastQmpPointerY -ge 0) {
        $px = $script:lastQmpPointerX; $py = $script:lastQmpPointerY
    }
    Send-QmpCoordinateClick $port $px $py 80 140 'desktop-context-open' 'right'
    Wait-SessionLockMarker $path 'Desktop context opened'
    Send-QmpKeyTap $port 'down' 'desktop-context-refresh-select'
    Send-QmpKeyTap $port 'ret' 'desktop-context-refresh'
    Wait-SessionLockMarker $path 'Desktop context refreshed'
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY 80 140 'desktop-context-reopen' 'right'
    Wait-SessionLockMarker $path 'Desktop context opened' 2
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY 130 198 'desktop-context-settings'
    Wait-SessionLockMarker $path 'Wayland Dock launched org.os.system.settings'
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY 80 140 'desktop-context-reopen-file-manager' 'right'
    Wait-SessionLockMarker $path 'Desktop context opened' 3
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY 130 234 'desktop-context-file-manager'
    Wait-SessionLockMarker $path 'Wayland Dock launched org.os.system.file-manager' 2
    Write-Output 'Desktop context menu pointer, keyboard and application actions PASS.'
}
function Test-QmpDefaultHandlers([int]$port, [string]$path, [bool]$resume) {
    if ($resume) { Wait-SessionLockMarker $path 'Default handlers restored' }
    Send-QmpLaunchSearch $port $path 'settings' 'org.os.system.settings'
    Wait-SessionLockMarker $path 'Settings keyboard focus entered'
    Send-QmpKeyTap $port 'end' 'default-handler-last-category'
    foreach ($i in 1..11) { Send-QmpKeyTap $port 'up' 'default-handler-category' }
    Send-QmpKeyTap $port 'ret' 'default-handler-open'
    Send-QmpKeyTap $port 'ret' 'default-handler-controls'
    Wait-FileManagerMarker $path 'Settings default handler: loaded type=1 entry=5' 1 20
    if ($resume) {
        Send-QmpKeyTap $port 'd' 'default-handler-reset'
        Wait-SessionLockMarker $path 'Default handler saved type=1 entry=0'
        Wait-SessionLockMarker $path 'Settings default handler: reset type=1 entry=5'
    } else {
        Send-QmpKeyTap $port 'right' 'default-handler-select'
        Send-QmpKeyTap $port 'ret' 'default-handler-save'
        Wait-SessionLockMarker $path 'Default handler saved type=1 entry=5'
        Wait-SessionLockMarker $path 'Settings default handler: saved type=1 entry=5'
    }
    Send-QmpKeyTap $port 'down' 'default-handler-image-type'
    Wait-FileManagerMarker $path 'Settings default handler: loaded type=2 entry=11' 1 20
    Send-QmpKeyTap $port $(if ($resume) { 'd' } else { 'ret' }) 'default-handler-image-save'
    if ($resume) {
        Wait-SessionLockMarker $path 'Default handler saved type=2 entry=0'
        Wait-SessionLockMarker $path 'Settings default handler: reset type=2 entry=11'
        Write-Output 'Default handlers restored after reboot and reset PASS.'
    } else {
        Wait-SessionLockMarker $path 'Default handler saved type=2 entry=11'
        Write-Output 'Default handler selection and persistence write PASS.'
    }
}

function Test-QmpDockAutoHide([int]$port, [string]$path, [string]$phase) {
    if ($phase -eq 'off-resume') {
        Wait-SessionLockMarker $path 'Dock auto-hide restored disabled'
        Write-Output 'Dock auto-hide disabled state restored PASS.'
        return
    }
    if ($phase -eq 'resume') {
        Wait-SessionLockMarker $path 'Dock auto-hide restored enabled'
    }
    Send-QmpLaunchSearch $port $path 'settings' 'org.os.system.settings'
    Wait-SessionLockMarker $path 'Settings keyboard focus entered'
    Send-QmpKeyTap $port 'home' 'dock-settings-home'
    foreach ($i in 1..8) { Send-QmpKeyTap $port 'down' 'dock-settings-category' }
    Send-QmpKeyTap $port 'ret' 'dock-settings-open'
    Send-QmpKeyTap $port 'ret' 'dock-settings-controls'
    Send-QmpKeyTap $port 'a' 'dock-auto-hide-toggle'
    $expected = if ($phase -eq 'resume') { 'disabled' } else { 'enabled' }
    Wait-SessionLockMarker $path "Settings: Dock auto-hide $expected"
    if ($phase -eq 'resume') {
        Write-Output 'Dock auto-hide enabled state restored and disabled PASS.'
        return
    }
    $ready = [regex]::Match((Read-SerialLog $path),
        'Wayland compositor service ready at .* width=(\d+) height=(\d+) pointer_x=(-?\d+) pointer_y=(-?\d+)')
    if (-not $ready.Success) { throw 'Compositor geometry unavailable.' }
    $height = [int]$ready.Groups[2].Value
    $pointerY = [int]$ready.Groups[4].Value
    Send-QmpRelativeMove $port 0 ($height - 1 - $pointerY) 'dock-reveal-edge'
    Wait-SessionLockMarker $path 'Dock auto-hide revealed'
    Send-QmpCoordinateClick $port ([int]$ready.Groups[3].Value) ($height - 1) `
        32 ($height - 24) 'dock-revealed-launcher'
    foreach ($key in @('c', 'l', 'o', 'c', 'k', 'ret')) {
        Send-QmpKeyTap $port $key 'dock-revealed-launch-clock'
    }
    Wait-SessionLockMarker $path 'Wayland Dock launched org.os.system.clock'
    Send-QmpRelativeMove $port 0 (-($height - 24)) 'dock-hide-edge'
    Wait-SessionLockMarker $path 'Dock auto-hide hidden'
    Write-Output 'Dock auto-hide pointer reveal, launcher click and hide PASS.'
}
function Send-QmpLaunchSearch([int]$port, [string]$path,
                               [string]$query, [string]$applicationId) {
    Send-QmpShortcutChord $port 'spc'
    foreach ($character in $query.ToCharArray()) {
        $key = if ($character -eq ' ') { 'spc' } else { [string]$character }
        Send-QmpKeyTap $port $key 'notification-app-search'
    }
    Send-QmpKeyTap $port 'ret' 'notification-app-launch'
    Wait-SessionLockMarker $path "Wayland Dock launched $applicationId"
}
function Send-QmpInstalledSettings([int]$port, [string]$path) {
    Send-QmpLaunchSearch $port $path 'settings' 'org.os.system.settings'
    Wait-SessionLockMarker $path 'Settings keyboard focus entered'
    Send-QmpKeyTap $port 'home' 'installed-settings-home'
    foreach ($i in 1..37) { Send-QmpKeyTap $port 'down' 'installed-settings-category' }
    Send-QmpKeyTap $port 'ret' 'installed-settings-open'
    Send-QmpKeyTap $port 'ret' 'installed-settings-controls'
}
function Test-QmpInstalledCatalog([int]$port, [string]$path, [bool]$remove) {
    if ($remove) {
        Wait-SessionLockMarker $path 'Installed application catalog generation=1 count=1'
        Send-QmpInstalledSettings $port $path
        Send-QmpKeyTap $port 'delete' 'installed-remove-confirm'
        Send-QmpKeyTap $port 'delete' 'installed-remove'
        Wait-SessionLockMarker $path 'Settings: removed installed entry'
        Send-QmpShortcutChord $port 'spc'
        foreach ($key in 'catalogprobe'.ToCharArray()) {
            Send-QmpKeyTap $port ([string]$key) 'removed-app-search'
        }
        Send-QmpKeyTap $port 'ret' 'removed-app-check'
        Wait-SessionLockMarker $path 'Wayland launcher: no matching applications'
        Write-Output 'Installed catalog persistence and removal PASS.'
    } else {
        Send-QmpInstalledSettings $port $path
        Send-QmpKeyTap $port 'ret' 'installed-review'
        Send-QmpKeyTap $port 'ret' 'installed-confirm'
        Wait-SessionLockMarker $path 'Settings: installed org.example.catalogprobe'
        Send-QmpLaunchSearch $port $path 'catalogprobe' 'org.example.catalogprobe'
        Wait-SessionLockMarker $path 'Installed application catalog generation=2 count=1'
        Write-Output 'Installed catalog installation and launcher activation PASS.'
    }
}
function Test-QmpInstalledCatalogEmpty([int]$port, [string]$path) {
    Wait-SessionLockMarker $path 'Installed application catalog generation=1 count=0'
    Send-QmpShortcutChord $port 'spc'
    foreach ($key in 'catalogprobe'.ToCharArray()) {
        Send-QmpKeyTap $port ([string]$key) 'empty-app-search'
    }
    Send-QmpKeyTap $port 'ret' 'empty-app-check'
    Wait-SessionLockMarker $path 'Wayland launcher: no matching applications'
    Write-Output 'Installed catalog removal persisted after reboot PASS.'
}
function Test-QmpNotificationPost([int]$port, [string]$path) {
    Send-QmpLaunchSearch $port $path 'settings' 'org.os.system.settings'
    Wait-SessionLockMarker $path 'Settings keyboard focus entered'
    Send-QmpKeyTap $port 'home' 'notification-settings-home'
    foreach ($i in 1..9) { Send-QmpKeyTap $port 'down' 'notification-settings-category' }
    Send-QmpKeyTap $port 'ret' 'notification-settings-category-open'
    Send-QmpKeyTap $port 'ret' 'notification-settings-controls-open'
    for ($i = 0; $i -lt (2 + [int]$packageCountLine.Matches[0].Groups[1].Value); $i++) {
        Send-QmpKeyTap $port 'right' 'notification-permission-app-select'
    }
    Send-QmpKeyTap $port 'g' 'notification-permission-grant'
    Wait-SessionLockMarker $path 'Settings Permission Broker: org.os.example.clipboard notifications.send'
    Send-QmpLaunchSearch $port $path 'clipboard' 'org.os.example.clipboard'
    Start-Sleep -Milliseconds 500
    Send-QmpKeyTap $port 'n' 'notification-post'
    Wait-SessionLockMarker $path 'Notification history posted id='
    Send-QmpLaunchSearch $port $path 'notification' 'org.os.system.notification-center'
    Wait-SessionLockMarker $path 'Notification history snapshot count=1'
    Write-Output 'Notification permission, post and center snapshot PASS.'
}
function Test-QmpNotificationResume([int]$port, [string]$path, [bool]$clear) {
    $count = if ($clear) { 1 } else { 0 }
    Wait-SessionLockMarker $path "Notification history restored count=$count"
    Send-QmpLaunchSearch $port $path 'notification' 'org.os.system.notification-center'
    Wait-SessionLockMarker $path "Notification history snapshot count=$count"
    if ($clear) {
        Wait-SessionLockMarker $path 'Notification Center: keyboard focus entered'
        Send-QmpKeyTap $port 'c' 'notification-history-clear'
        Wait-SessionLockMarker $path 'Notification history cleared'
        Wait-SessionLockMarker $path 'Notification history snapshot count=0'
    }
    Write-Output "Notification history restored with count=$count PASS."
}
function Test-QmpNotificationDismiss([int]$port, [string]$path) {
    Wait-SessionLockMarker $path 'Notification history restored count=1'
    Send-QmpLaunchSearch $port $path 'notification' 'org.os.system.notification-center'
    Wait-SessionLockMarker $path 'Notification history snapshot count=1'
    Wait-SessionLockMarker $path '(Notification Center) bounds'
    $text = Read-SerialLog $path
    $windows = [regex]::Matches($text, 'Desktop Session: auto-activated instance \d+ window \d+ \(Notification Center\) bounds x=(\d+) y=(\d+) width=(\d+) height=(\d+)')
    $pointers = [regex]::Matches($text, 'Wayland Dock windows ready: count=\d+ focused=-?\d+ pointer_x=(-?\d+) pointer_y=(-?\d+) width=\d+ height=\d+')
    if (-not $windows.Count -or -not $pointers.Count) {
        throw 'Notification window bounds or pointer position unavailable.'
    }
    $window = $windows[$windows.Count - 1]
    $pointer = $pointers[$pointers.Count - 1]
    $x = [int]$window.Groups[1].Value + [int]([int]$window.Groups[3].Value * 65 / 320)
    $y = [int]$window.Groups[2].Value + [int]([int]$window.Groups[4].Value * 166 / 180)
    Send-QmpCoordinateClick $port ([int]$pointer.Groups[1].Value) `
        ([int]$pointer.Groups[2].Value) $x $y 'notification-dismiss-click'
    Wait-SessionLockMarker $path 'Notification history dismissed id='
    Wait-SessionLockMarker $path 'Notification history snapshot count=0'
    Write-Output 'Notification pointer dismissal PASS.'
}
function Send-QmpSessionPassword([int]$port, [string]$password = 'locktest9') {
    foreach ($key in $password.ToCharArray()) {
        Send-QmpKeyTap $port ([string]$key) 'session-password-key'
    }
    Send-QmpKeyTap $port 'ret' 'session-password-submit'
}
function Test-QmpSessionPassword([int]$port, [string]$path) {
    Send-QmpSessionLock $port
    Wait-SessionLockMarker $path 'Wayland session lock screen opened'
    Send-QmpSessionPassword $port
    Wait-SessionLockMarker $path 'Wayland session password confirmation requested'
    Send-QmpSessionPassword $port
    Wait-SessionLockMarker $path 'Wayland session password configured'
    Send-QmpSessionPassword $port
    Wait-SessionLockMarker $path 'Wayland session unlocked'
    Send-QmpLaunchSearch $port $path 'settings' 'org.os.system.settings'
    Wait-SessionLockMarker $path 'Settings keyboard focus entered'
    Send-QmpKeyTap $port 'end' 'password-settings-last'
    foreach ($i in 1..2) { Send-QmpKeyTap $port 'up' 'password-settings-category' }
    Send-QmpKeyTap $port 'ret' 'password-settings-open'
    Send-QmpKeyTap $port 'ret' 'password-settings-controls'
    Wait-SessionLockMarker $path 'Settings: session password state=2'
    Send-QmpKeyTap $port 'ret' 'password-settings-change'
    Wait-SessionLockMarker $path 'Wayland session password change requested'
    Send-QmpKeyTap $port 'x' 'password-change-wrong'
    Send-QmpKeyTap $port 'ret' 'password-change-wrong-submit'
    Wait-SessionLockMarker $path 'Wayland session lock authentication failed'
    Start-Sleep -Milliseconds 1200
    Send-QmpSessionPassword $port
    Wait-SessionLockMarker $path 'Wayland session current password verified'
    Send-QmpSessionPassword $port 'newpass9'
    Wait-SessionLockMarker $path 'Wayland session password confirmation requested' 2
    Send-QmpSessionPassword $port 'newpass9'
    Wait-SessionLockMarker $path 'Wayland session password changed'
    Write-Output 'Session password change and old-password verification PASS.'
}
function Test-QmpSessionPasswordResume([int]$port, [string]$path) {
    Wait-SessionLockMarker $path 'Wayland session restored locked'
    Send-QmpSessionPassword $port
    Wait-SessionLockMarker $path 'Wayland session lock authentication failed'
    Start-Sleep -Milliseconds 1200
    Send-QmpSessionPassword $port 'newpass9'
    Wait-SessionLockMarker $path 'Wayland session unlocked'
    Write-Output 'Changed session password restored after reboot PASS.'
}
function Test-QmpDailyLifecycleLoginPower([int]$port, [string]$path) {
    # A preseeded password account is on the login screen. Sign in, lock,
    # then use the sign-in power menu to power the machine off.
    Send-QmpSessionPassword $port
    Wait-SessionLockMarker $path 'Wayland session unlocked'
    Send-QmpSessionLock $port
    Wait-SessionLockMarker $path 'Wayland session lock screen opened'
    Send-QmpKeyTap $port 'esc' 'daily-lifecycle-power-menu'
    Wait-SessionLockMarker $path 'Wayland session power menu opened'
    Send-QmpKeyTap $port 'down' 'daily-lifecycle-power-restart-row'
    Send-QmpKeyTap $port 'down' 'daily-lifecycle-power-off-row'
    Send-QmpKeyTap $port 'ret' 'daily-lifecycle-power-accept' -PressOnly
    Wait-SessionLockMarker $path 'Wayland session power menu: power off selected'
    Write-Output 'Login, lock and sign-in power-menu power off PASS.'
}
function Test-QmpDailyLifecycleRecovery([int]$port, [string]$path,
                                         [switch]$SignIn) {
    # The recovery menu is already on screen; Enter picks "Continue to desktop".
    Send-QmpKeyTap $port 'ret' 'daily-lifecycle-recovery-continue'
    Wait-SessionLockMarker $path 'System recovery: continue selected'
    if ($SignIn) {
        # A password account returns to the sign-in screen after the
        # recovery choice; the boot is only successful after that sign-in.
        Send-QmpSessionPassword $port
        Wait-SessionLockMarker $path 'Wayland session unlocked'
    }
    Wait-SessionLockMarker $path 'System boot: desktop ready'
    Write-Output 'Recovery menu continue to desktop PASS.'
}
function Test-QmpDailyLifecycleRestart([int]$port, [string]$path) {
    # Sign in, lock, then restart through the sign-in power menu.  The test
    # then waits for the second boot, signs the same single account in again
    # (the lock screen marker) and powers off to let the harness finish.
    Send-QmpSessionPassword $port
    Wait-SessionLockMarker $path 'Wayland session unlocked'
    Send-QmpSessionLock $port
    Wait-SessionLockMarker $path 'Wayland session lock screen opened'
    Send-QmpKeyTap $port 'esc' 'daily-restart-power-menu'
    Wait-SessionLockMarker $path 'Wayland session power menu opened'
    Send-QmpKeyTap $port 'down' 'daily-restart-row'
    Send-QmpKeyTap $port 'ret' 'daily-restart-accept' -PressOnly
    Wait-SessionLockMarker $path 'Wayland session power menu: restart selected'
    Wait-SessionLockMarker $path 'Wayland compositor service ready at /os-wayland-0' 2
    Wait-SessionLockMarker $path 'Wayland session restored locked' 2
    Send-QmpKeyTap $port 'esc' 'daily-restart-second-power-menu'
    Wait-SessionLockMarker $path 'Wayland session power menu opened' 2
    Send-QmpKeyTap $port 'down' 'daily-restart-second-restart-row'
    Send-QmpKeyTap $port 'down' 'daily-restart-second-power-off-row'
    Send-QmpKeyTap $port 'ret' 'daily-restart-second-power-accept' -PressOnly
    Wait-SessionLockMarker $path 'Wayland session power menu: power off selected'
    Write-Output 'Lock, restart, second boot sign-in and power off PASS.'
}
function Test-QmpDailyLifecycleUpdateFail([int]$port, [string]$path) {
    # At the sign-in screen, do not sign in; power off through the power menu.
    # This deliberately leaves the pending update unverified for the next boot.
    Send-QmpKeyTap $port 'esc' 'daily-update-power-menu'
    Wait-SessionLockMarker $path 'Wayland session power menu opened'
    Send-QmpKeyTap $port 'down' 'daily-update-power-restart-row'
    Send-QmpKeyTap $port 'down' 'daily-update-power-off-row'
    Send-QmpKeyTap $port 'ret' 'daily-update-power-accept' -PressOnly
    Wait-SessionLockMarker $path 'Wayland session power menu: power off selected'
    Write-Output 'Update verification boot ended without sign-in PASS.'
}
function Test-QmpSessionLock([int]$port, [string]$path) {
    Send-QmpSessionLock $port
    Wait-SessionLockMarker $path 'Wayland session lock screen opened'
    Send-QmpSessionPassword $port
    Wait-SessionLockMarker $path 'Wayland session password confirmation requested'
    Send-QmpSessionPassword $port
    Wait-SessionLockMarker $path 'Wayland session password configured'
    Send-QmpKeyTap $port 'esc' 'session-lock-escape'
    Send-QmpKeyTap $port 'x' 'session-lock-wrong'
    Send-QmpKeyTap $port 'ret' 'session-lock-wrong-submit'
    Wait-SessionLockMarker $path 'Wayland session lock authentication failed'
    Send-QmpKeyTap $port 'ret' 'session-lock-early-retry'
    Wait-SessionLockMarker $path 'Wayland session lock retry delayed'
    Start-Sleep -Milliseconds 1200
    Send-QmpSessionPassword $port
    Wait-SessionLockMarker $path 'Wayland session unlocked'
    Send-QmpSessionLock $port
    Wait-SessionLockMarker $path 'Wayland session lock screen opened' 2
    Send-QmpSessionPassword $port
    Wait-SessionLockMarker $path 'Wayland session unlocked' 2
    Write-Output 'Wayland session lock setup, rejection, rate limit and unlock PASS.'
}
function Test-QmpSessionLockResume([int]$port, [string]$path) {
    Wait-SessionLockMarker $path 'Wayland session restored locked'
    Send-QmpKeyTap $port 'x' 'session-lock-wrong'
    Send-QmpKeyTap $port 'ret' 'session-lock-wrong-submit'
    Wait-SessionLockMarker $path 'Wayland session lock authentication failed'
    Send-QmpKeyTap $port 'ret' 'session-lock-early-retry'
    Wait-SessionLockMarker $path 'Wayland session lock retry delayed'
    Start-Sleep -Milliseconds 1200
    Send-QmpSessionPassword $port
    Wait-SessionLockMarker $path 'Wayland session unlocked'
    Write-Output 'Wayland session lock restored after reboot and authenticated PASS.'
}
function Send-QmpFileDrag([int]$port, [int]$fromX, [int]$fromY,
                          [int]$toX, [int]$toY, [string]$name) {
    Send-QmpPointerMove $port $script:lastQmpPointerX $script:lastQmpPointerY `
        $fromX $fromY "$name-hover"
    Send-QmpLeftButtonDown $port "$name-down"
    Start-Sleep -Milliseconds 250
    # A client-handled drag renders on every motion event.  Give the guest
    # time to drain the relative pointer queue so the drop really lands on
    # the requested desktop/window coordinate instead of a stale position.
    Send-QmpPointerMove $port $script:lastQmpPointerX $script:lastQmpPointerY `
        $toX $toY "$name-drag" -StepSize 40 -SleepMs 180 -SettleMs 900
    Start-Sleep -Milliseconds 500
    Send-QmpLeftButtonUp $port "$name-up"
}

# Desktop free-position persistence and real File Manager <-> desktop file
# drag-and-drop.  Phases reuse one fresh /data disk:
#   free-create  drag the Settings icon to a free position, persist it
#   free-resume  restart and right-click the saved position
#   dnd-create   File Manager item -> desktop, then desktop file -> folder
#   dnd-resume   restart and confirm the moved files and desktop state persisted
# Set OS_DESKTOP_FREE_STATE to a host file to carry the saved slot/x/y from
# free-create to free-resume.
function Test-QmpDesktopFileDnd([int]$port, [string]$path, [string]$phase) {
    . (Join-Path $PSScriptRoot 'qemu-qmp-screenshot.ps1')
    $serial = Read-SerialLog $path
    $screen = [regex]::Match($serial,
        'Wayland compositor service ready at /os-wayland-0 width=(\d+) height=(\d+) pointer_x=(-?\d+) pointer_y=(-?\d+)')
    if (-not $screen.Success -or [int]$screen.Groups[1].Value -lt 400) {
        throw 'Desktop free-position/file drag test geometry unavailable.'
    }
    $sw = [int]$screen.Groups[1].Value
    $sh = [int]$screen.Groups[2].Value
    $columns = [int][Math]::Floor(($sw - 16) / 88)
    if ($columns -lt 1) { throw 'Desktop icon grid is unavailable.' }
    $stateFile = $env:OS_DESKTOP_FREE_STATE

    if ($phase -eq 'free-create') {
        Wait-SessionLockMarker $path 'Desktop files refreshed volume=1 count=1' 1
        Wait-SessionLockMarker $path 'Desktop shortcut Settings default added slot=' 1
        $current = Read-SerialLog $path
        $settings = [regex]::Match($current,
            'Desktop shortcut Settings default added slot=(\d+)')
        if (-not $settings.Success) { throw 'Settings default slot was not logged.' }
        $settingsSlot = [int]$settings.Groups[1].Value
        $sx = 12 + ($settingsSlot % $columns) * 88
        $sy = 8 + [int][Math]::Floor($settingsSlot / $columns) * 96
        $targetX = $sw - 120
        $targetY = 260
        Send-QmpPointerHome $port $sw $sh 'desktop-free-home'
        Send-QmpFileDrag $port ($sx + 40) ($sy + 44) ($targetX + 40) ($targetY + 44) 'desktop-free-drag'
        Wait-SessionLockRegex $path ("Desktop shortcut moved slot=" + $settingsSlot +
            " to x=-?\d+ y=-?\d+") 1
        $after = Read-SerialLog $path
        $moved = [regex]::Match($after,
            ("Desktop shortcut moved slot=" + $settingsSlot +
             " to x=(-?\d+) y=(-?\d+)"))
        if (-not $moved.Success) { throw 'Free-position move marker was not found.' }
        $savedX = [int]$moved.Groups[1].Value
        $savedY = [int]$moved.Groups[2].Value
        if ($savedX -lt 0 -or $savedY -lt 0 -or
            $savedX + 80 -gt $sw -or $savedY + 88 -gt $sh) {
            throw "Free desktop position $savedX,$savedY is outside the output."
        }
        if ($stateFile) {
            Set-Content -LiteralPath $stateFile -Encoding ascii `
                -Value "$settingsSlot $savedX $savedY"
        }
        Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
            ($savedX + 40) ($savedY + 44) 'desktop-free-context' 'right'
        Wait-SessionLockMarker $path ("Desktop context opened icon=" + ($settingsSlot + 1)) 1
        Send-QmpKeyTap $port 'esc' 'desktop-free-context-close'
        Save-QemuDisplaySnapshot -Port $port -Path "$path.desktop-free-create.ppm"
        Write-Output "Desktop free-position create phase PASS: slot=$settingsSlot position=$savedX,$savedY"
        return
    }
    if ($phase -eq 'free-resume') {
        if (-not $stateFile -or -not (Test-Path -LiteralPath $stateFile -PathType Leaf)) {
            throw 'Desktop free-position state file is missing; run free-create first.'
        }
        $parts = (Get-Content -LiteralPath $stateFile -Raw).Trim().Split(' ')
        if ($parts.Count -ne 3) { throw 'Desktop free-position state file is malformed.' }
        $settingsSlot = [int]$parts[0]
        $savedX = [int]$parts[1]
        $savedY = [int]$parts[2]
        Wait-SessionLockMarker $path 'Desktop shortcuts restored generation=' 1
        Wait-SessionLockMarker $path ("Desktop icon position slot=" + $settingsSlot +
            " x=$savedX y=$savedY") 1
        Send-QmpPointerHome $port $sw $sh 'desktop-free-resume-home'
        Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
            ($savedX + 40) ($savedY + 44) 'desktop-free-resume-context' 'right'
        Wait-SessionLockMarker $path ("Desktop context opened icon=" + ($settingsSlot + 1)) 1
        Send-QmpKeyTap $port 'esc' 'desktop-free-resume-context-close'
        Save-QemuDisplaySnapshot -Port $port -Path "$path.desktop-free-resume.ppm"
        Write-Output "Desktop free-position resume phase PASS: slot=$settingsSlot position=$savedX,$savedY"
        return
    }
    if ($phase -eq 'dnd-create') {
        Wait-SessionLockMarker $path 'Desktop files refreshed volume=1 count=1' 1
        $shortcutBefore = ([regex]::Matches((Read-SerialLog $path),
            'Global shortcut File Manager launched')).Count
        $focusBefore = ([regex]::Matches((Read-SerialLog $path),
            'File Manager: keyboard focus entered')).Count
        $modernBefore = ([regex]::Matches((Read-SerialLog $path),
            'File Manager modern UI ready:')).Count
        $boundsBefore = ([regex]::Matches((Read-SerialLog $path),
            'Desktop Session: auto-activated instance \d+ window \d+ \(File Manager\) bounds')).Count
        Send-QmpShortcutChord $port 'e'
        Wait-SessionLockMarker $path 'Global shortcut File Manager launched' ($shortcutBefore + 1)
        Wait-SessionLockMarker $path 'File Manager: keyboard focus entered' ($focusBefore + 1)
        Wait-SessionLockMarker $path 'File Manager modern UI ready:' ($modernBefore + 1)
        Wait-SessionLockMarker $path 'File Manager modern first frame:' 1
        Wait-SessionLockRegex $path 'Desktop Session: auto-activated instance \d+ window \d+ \(File Manager\) bounds x=-?\d+ y=-?\d+ width=\d+ height=\d+' ($boundsBefore + 1)
        $bounds = Get-FileManagerWindowBounds $path
        # Home contains Desktop/, Archive/ and notes.txt in directory
        # enumeration order: the third card is notes.txt.  (The first failed
        # attempt selected the second card, which is Archive.)
        $itemTwoX = $bounds.X + 702
        $itemTwoY = $bounds.Y + 232
        # After notes.txt moves out, Home enumeration is Desktop/, Archive/:
        # Archive is the second card, not the first.
        $folderX = $bounds.X + 521
        $folderY = $bounds.Y + 232
        # File Manager -> desktop: third home card (notes.txt) to the desktop
        # strip just above the File Manager window.  Keep the x position the
        # same as the source card so the drag is a short vertical move and the
        # guest cannot lag behind a long diagonal pointer batch.
        $dropX = $itemTwoX
        $dropY = [Math]::Max(12, $bounds.Y - 60)
        if ($dropY -ge $bounds.Y) { throw 'Desktop drop strip above the window is unavailable.' }
        Send-QmpPointerHome $port $sw $sh 'dnd-fm-to-desktop-home'
        Send-QmpFileDrag $port $itemTwoX $itemTwoY $dropX $dropY 'dnd-fm-to-desktop'
        Wait-SessionLockMarker $path 'File Manager: selection index=2 name=notes.txt' 1
        Wait-SessionLockMarker $path 'File Manager: drag started count=1 path=/data/home/notes.txt' 1
        Wait-SessionLockMarker $path 'Desktop file drop: moved=1 copied=0 skipped=0 conflicts=0 failed=0 target=/data/home/Desktop' 1
        Wait-SessionLockMarker $path 'Desktop files refreshed volume=1 count=2' 1
        Save-QemuDisplaySnapshot -Port $port -Path "$path.dnd-fm-to-desktop.ppm"
        # Desktop -> File Manager: the outbox.txt icon (slot 1) into the
        # Archive folder card in the still-open File Manager window.
        Send-QmpPointerHome $port $sw $sh 'dnd-desktop-to-fm-home'
        Send-QmpFileDrag $port 104 12 $folderX $folderY 'dnd-desktop-to-fm'
        Wait-SessionLockMarker $path 'File Manager: drag drop requesting files target=/data/home/Archive' 1
        Wait-SessionLockMarker $path 'File Manager: drag decoded count=1 cut=1 target=/data/home/Archive' 1
        Wait-SessionLockMarker $path 'File Manager: transfer paste PASS' 1
        Wait-SessionLockMarker $path 'File Manager: transfer batch completed=1 failed=0' 1
        Wait-SessionLockMarker $path 'Desktop files refreshed volume=1 count=1' 1
        Save-QemuDisplaySnapshot -Port $port -Path "$path.dnd-desktop-to-fm.ppm"
        Write-Output 'Desktop <-> File Manager drag move create phase PASS'
        return
    }
    # dnd-resume
    Wait-SessionLockMarker $path 'Desktop shortcuts restored generation=' 1
    Wait-SessionLockMarker $path 'Desktop files refreshed volume=1 count=1' 1
    Send-QmpPointerHome $port $sw $sh 'dnd-resume-home'
    Save-QemuDisplaySnapshot -Port $port -Path "$path.dnd-resume.ppm"

    # Right-click menus on the resumed desktop.  The free-position state file
    # carries the Settings icon slot and saved x/y from the create phase.
    if (-not $stateFile -or -not (Test-Path -LiteralPath $stateFile -PathType Leaf)) {
        throw 'Desktop menu test state file is missing.'
    }
    $parts = (Get-Content -LiteralPath $stateFile -Raw).Trim().Split(' ')
    if ($parts.Count -ne 3) { throw 'Desktop menu state file is malformed.' }
    $settingsSlot = [int]$parts[0]
    $savedX = [int]$parts[1]
    $savedY = [int]$parts[2]
    Send-QmpPointerHome $port $sw $sh 'dnd-resume-desktop-background-menu-home'
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
        700 700 'dnd-resume-desktop-background-menu' 'right' -StepSize 40 -SleepMs 120 -SettleMs 600
    Wait-SessionLockMarker $path 'Desktop context opened icon=0' 1
    Start-Sleep -Milliseconds 600
    Save-QemuDisplaySnapshot -Port $port -Path "$path.desktop-background-menu.ppm"
    Send-QmpKeyTap $port 'esc' 'dnd-resume-desktop-background-menu-close'
    Start-Sleep -Milliseconds 300
    Send-QmpPointerHome $port $sw $sh 'dnd-resume-desktop-icon-menu-home'
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
        ($savedX + 40) ($savedY + 44) 'dnd-resume-desktop-icon-menu' 'right' -StepSize 40 -SleepMs 120 -SettleMs 600
    Wait-SessionLockMarker $path ("Desktop context opened icon=" + ($settingsSlot + 1)) 1
    Start-Sleep -Milliseconds 600
    Save-QemuDisplaySnapshot -Port $port -Path "$path.desktop-icon-menu.ppm"
    Send-QmpKeyTap $port 'esc' 'dnd-resume-desktop-icon-menu-close'
    Start-Sleep -Milliseconds 300

    $shortcutBefore = ([regex]::Matches((Read-SerialLog $path),
        'Global shortcut File Manager launched')).Count
    $focusBefore = ([regex]::Matches((Read-SerialLog $path),
        'File Manager: keyboard focus entered')).Count
    $modernBefore = ([regex]::Matches((Read-SerialLog $path),
        'File Manager modern UI ready:')).Count
    $modernFirstBefore = ([regex]::Matches((Read-SerialLog $path),
        'File Manager modern first frame:')).Count
    $boundsBefore = ([regex]::Matches((Read-SerialLog $path),
        'Desktop Session: auto-activated instance \d+ window \d+ \(File Manager\) bounds')).Count
    Send-QmpShortcutChord $port 'e'
    Wait-SessionLockMarker $path 'Global shortcut File Manager launched' ($shortcutBefore + 1)
    Wait-SessionLockMarker $path 'File Manager: keyboard focus entered' ($focusBefore + 1)
    Wait-SessionLockMarker $path 'File Manager modern UI ready:' ($modernBefore + 1)
    Wait-SessionLockMarker $path 'File Manager modern first frame:' ($modernFirstBefore + 1)
    Wait-SessionLockRegex $path 'Desktop Session: auto-activated instance \d+ window \d+ \(File Manager\) bounds x=-?\d+ y=-?\d+ width=\d+ height=\d+' ($boundsBefore + 1)
    $bounds = Get-FileManagerWindowBounds $path
    Send-QmpPointerHome $port $sw $sh 'dnd-resume-file-item-menu-home'
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
        ($bounds.X + 355) ($bounds.Y + 232) 'dnd-resume-file-item-menu' 'right' -StepSize 40 -SleepMs 120 -SettleMs 600
    Wait-SessionLockMarker $path 'File Manager: context menu opened' 1
    Start-Sleep -Milliseconds 600
    Save-QemuDisplaySnapshot -Port $port -Path "$path.file-item-menu.ppm"
    Send-QmpKeyTap $port 'r' 'dnd-resume-file-item-menu-refresh'
    Wait-SessionLockMarker $path 'File Manager: refreshed path=/data/home items=2' 1
    Send-QmpPointerHome $port $sw $sh 'dnd-resume-file-empty-menu-home'
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
        ($bounds.X + 800) ($bounds.Y + 500) 'dnd-resume-file-empty-menu' 'right' -StepSize 40 -SleepMs 120 -SettleMs 600
    Wait-SessionLockMarker $path 'File Manager: context menu opened' 2
    Start-Sleep -Milliseconds 600
    Save-QemuDisplaySnapshot -Port $port -Path "$path.file-empty-menu.ppm"
    Send-QmpKeyTap $port 'r' 'dnd-resume-file-empty-menu-refresh'
    Wait-SessionLockMarker $path 'File Manager: refreshed path=/data/home items=2' 2
    Send-QmpPointerHome $port $sw $sh 'dnd-resume-file-sidebar-menu-home'
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
        ($bounds.X + 76) ($bounds.Y + 125) 'dnd-resume-file-sidebar-menu' 'right' -StepSize 40 -SleepMs 120 -SettleMs 600
    Wait-SessionLockMarker $path 'File Manager: sidebar context menu opened' 1
    Start-Sleep -Milliseconds 600
    Save-QemuDisplaySnapshot -Port $port -Path "$path.file-sidebar-menu.ppm"
    Send-QmpKeyTap $port 'esc' 'dnd-resume-file-sidebar-menu-close'
    Wait-SessionLockMarker $path 'File Manager: context menu closed' 1

    # Dock/taskbar window item: defaults pin File Manager, Settings and
    # Terminal, and the open File Manager window merges into the first item.
    $dockSerial = Read-SerialLog $path
    if ($dockSerial -notmatch 'Dock (pins restored count=3|defaults initialized)') {
        throw 'Dock defaults/three pins were not present for the menu test.'
    }
    $dockLayout = Get-QmpDockLayout $sw $sh 3
    if ($dockLayout.Width -le 0) { throw 'Dock menu geometry unavailable.' }
    $dockX = $dockLayout.Start + [int][Math]::Truncate($dockLayout.Width / 2)
    $dockY = $sh - 24
    Send-QmpPointerHome $port $sw $sh 'dnd-resume-dock-window-menu-home'
    Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
        $dockX $dockY 'dnd-resume-dock-window-menu' 'right' -StepSize 40 -SleepMs 120 -SettleMs 600
    Wait-SessionLockRegex $path 'Dock context menu opened entry=6 window=\d+ count=1 pinned=1' 1
    Start-Sleep -Milliseconds 600
    Save-QemuDisplaySnapshot -Port $port -Path "$path.dock-window-menu.ppm"
    Send-QmpKeyTap $port 'down' 'dnd-resume-dock-window-menu-down'
    Send-QmpKeyTap $port 'ret' 'dnd-resume-dock-window-menu-activate'
    Wait-SessionLockMarker $path 'Dock context activated window id=' 1

    Write-Output 'Desktop <-> File Manager drag move and right-click menu resume phase PASS'
}

function Test-QmpDesktopIcons([int]$port, [string]$path, [string]$phase) {
    $serial = Read-SerialLog $path
    $screen = [regex]::Match($serial,
        'Wayland compositor service ready at /os-wayland-0 width=(\d+) height=(\d+) pointer_x=(-?\d+) pointer_y=(-?\d+)')
    if (-not $screen.Success -or [int]$screen.Groups[1].Value -lt 400) {
        throw 'Desktop icon test geometry unavailable.'
    }
    $px = [int]$screen.Groups[3].Value
    $py = [int]$screen.Groups[4].Value
    if ($phase -eq 'create') {
        Send-QmpCoordinateClick $port $px $py 300 140 'desktop-icons-menu' 'right'
        Wait-SessionLockMarker $path 'Desktop context opened icon=0'
        foreach ($i in 1..4) { Send-QmpKeyTap $port 'down' 'desktop-icons-add-select' }
        Send-QmpKeyTap $port 'ret' 'desktop-icons-add'
        Wait-SessionLockMarker $path 'Desktop shortcut picker opened'
        foreach ($key in @('n','o','t','i','f','i','c','a','t','i','o','n')) {
            Send-QmpKeyTap $port $key 'desktop-icons-search'
        }
        Send-QmpKeyTap $port 'ret' 'desktop-icons-pick'
        Wait-SessionLockMarker $path 'Desktop shortcut added entry=10'
        # File Manager (slot 0) and Settings (slot 1) are first-run defaults;
        # the picker therefore adds Notification Center at slot 2.
        Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
            228 52 'desktop-icons-to-notification-center'
        Wait-SessionLockMarker $path 'Desktop shortcut selected slot=2'
        Send-QmpLeftButtonDown $port 'desktop-icons-drag'
        Start-Sleep -Milliseconds 150
        Send-QmpRelativeMove $port 88 0 'desktop-icons-drag'
        Send-QmpLeftButtonUp $port 'desktop-icons-drag'
        Wait-SessionLockMarker $path 'Desktop shortcut moved 2 to 3'
        $script:lastQmpPointerX = 316; $script:lastQmpPointerY = 52
        for ($i = 0; $i -lt 2; ++$i) {
            Send-QmpLeftButtonDown $port 'desktop-icons-double'
            Start-Sleep -Milliseconds 40
            Send-QmpLeftButtonUp $port 'desktop-icons-double'
            Start-Sleep -Milliseconds 40
        }
        Wait-SessionLockMarker $path 'Desktop shortcut opened entry=10'
        Wait-SessionLockMarker $path 'Notification Center: keyboard focus entered'
        Send-QmpAltF4 $port
        Start-Sleep -Milliseconds 700
    } else {
        Wait-SessionLockMarker $path 'Desktop shortcuts restored generation='
        Send-QmpCoordinateClick $port $px $py 316 52 'desktop-icons-restored' 'right'
        if ($phase -eq 'remove') {
            Wait-SessionLockMarker $path 'Desktop context opened icon=4'
            foreach ($i in 1..2) { Send-QmpKeyTap $port 'down' 'desktop-icons-remove-select' }
            Send-QmpKeyTap $port 'ret' 'desktop-icons-remove'
            Wait-SessionLockMarker $path 'Desktop shortcut removed slot=3'
        } else {
            Wait-SessionLockMarker $path 'Desktop context opened icon=0'
            Send-QmpKeyTap $port 'esc' 'desktop-icons-menu-close'
        }
    }
    Write-Output "Desktop icon phase $phase PASS."
}

function Test-QmpDesktopFiles([int]$port, [string]$path, [string]$phase) {
    $serial = Read-SerialLog $path
    $screen = [regex]::Match($serial,
        'Wayland compositor service ready at /os-wayland-0 width=(\d+) height=(\d+) pointer_x=(-?\d+) pointer_y=(-?\d+)')
    if (-not $screen.Success -or [int]$screen.Groups[1].Value -lt 400) {
        throw 'Desktop file test geometry unavailable.'
    }
    $px = [int]$screen.Groups[3].Value; $py = [int]$screen.Groups[4].Value
    if ($phase -eq 'create') {
        Wait-SessionLockMarker $path 'Desktop files refreshed volume=1 count=2'
        Send-QmpCoordinateClick $port $px $py 140 52 'desktop-files-folder' 'right'
        Wait-SessionLockMarker $path 'Desktop context opened icon=2'
        Send-QmpKeyTap $port 'ret' 'desktop-files-open-folder'
        Wait-SessionLockMarker $path 'File Manager: desktop item action=1 name=Projects'
        Wait-SessionLockMarker $path 'File Manager: history visit path=/data/home/Desktop/Projects'
        Wait-SessionLockMarker $path 'File Manager: keyboard focus entered'
        Send-QmpAltF4 $port
        Start-Sleep -Milliseconds 700
        Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY 228 52 'desktop-files-select'
        Wait-SessionLockMarker $path 'Desktop shortcut selected slot=2'
        Send-QmpLeftButtonDown $port 'desktop-files-drag'
        Start-Sleep -Milliseconds 150
        Send-QmpRelativeMove $port 88 0 'desktop-files-drag'
        Send-QmpLeftButtonUp $port 'desktop-files-drag'
        Wait-SessionLockMarker $path 'Desktop shortcut moved 2 to 3'
    } elseif ($phase -eq 'resume') {
        Wait-SessionLockMarker $path 'Desktop files refreshed volume=1 count=2'
        Send-QmpCoordinateClick $port $px $py 316 52 'desktop-files-restored' 'right'
        Wait-SessionLockMarker $path 'Desktop context opened icon=4'
        foreach ($i in 1..2) { Send-QmpKeyTap $port 'down' 'desktop-files-select-action' }
        Send-QmpKeyTap $port 'ret' 'desktop-files-select-action'
        Wait-SessionLockMarker $path 'File Manager: desktop item action=2 name=notes.txt'
        Wait-SessionLockMarker $path 'File Manager: keyboard focus entered'
        Send-QmpAltF4 $port
        Start-Sleep -Milliseconds 700
        Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY 316 52 'desktop-files-trash' 'right'
        Wait-SessionLockMarker $path 'Desktop context opened icon=4' 2
        foreach ($i in 1..3) { Send-QmpKeyTap $port 'down' 'desktop-files-trash-action' }
        Send-QmpKeyTap $port 'ret' 'desktop-files-trash-action'
        Wait-SessionLockMarker $path 'File Manager: desktop item action=3 name=notes.txt'
        Wait-SessionLockMarker $path 'File Manager: keyboard focus entered' 2
        Send-QmpKeyTap $port 'ret' 'desktop-files-trash-confirm'
        Wait-SessionLockMarker $path 'File Manager: trash move PASS'
        Wait-SessionLockMarker $path 'Desktop files refreshed volume=1 count=1'
    } else {
        Wait-SessionLockMarker $path 'Desktop files refreshed volume=1 count=1'
        Send-QmpCoordinateClick $port $px $py 316 52 'desktop-files-removed' 'right'
        Wait-SessionLockMarker $path 'Desktop context opened icon=0'
        Send-QmpKeyTap $port 'esc' 'desktop-files-menu-close'
        Send-QmpCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY 140 52 'desktop-files-folder-restored' 'right'
        Wait-SessionLockMarker $path 'Desktop context opened icon=2'
        Send-QmpKeyTap $port 'esc' 'desktop-files-menu-close'
    }
    Write-Output "Desktop file phase $phase PASS."
}

function Test-QmpDesktopShellBoot([int]$port, [string]$path) {
    $serial = Read-SerialLog $path
    $screen = [regex]::Match($serial,
        'Wayland compositor service ready at /os-wayland-0 width=(\d+) height=(\d+) pointer_x=(-?\d+) pointer_y=(-?\d+)')
    if (-not $screen.Success -or $serial.Contains('Wayland welcome: separate client connected')) {
        throw 'Normal desktop startup did not reach a clean shell.'
    }
    $width = [int]$screen.Groups[1].Value; $height = [int]$screen.Groups[2].Value
    $layout = Get-QmpDockLayout $width $height 3
    if ($layout.Width -le 0) { throw 'Default taskbar geometry unavailable.' }
    . (Join-Path $PSScriptRoot 'qemu-qmp-screenshot.ps1')
    Save-QemuDisplaySnapshot -Port $port -Path "$path.desktop-boot.ppm"
    Send-QmpCoordinateClick $port ([int]$screen.Groups[3].Value) ([int]$screen.Groups[4].Value) `
        ($layout.Start + [int][Math]::Truncate($layout.Width / 2)) ($height - 24) 'desktop-default-files'
    Wait-FileManagerMarker $path 'Dock pinned launch entry=6'
    Wait-FileManagerMarker $path 'File Manager: ready path=/data/home items=0'
    Write-Output 'Clean desktop startup and default taskbar launch PASS.'
}
function Test-QmpFileManagerIconView([int]$port, [string]$path) {
    Wait-FileManagerMarker $path 'File Manager: ready path=/data/home items=0'
    Send-QmpKeyTap $port 'm' 'file-icons-menu'
    Send-QmpKeyTap $port '1' 'file-icons-new-folder'
    foreach ($key in @('g', 'r', 'i', 'd')) { Send-QmpKeyTap $port $key 'file-icons-name' }
    Send-QmpKeyTap $port 'ret' 'file-icons-create'
    Wait-FileManagerMarker $path 'File Manager: operation 2 PASS'
    $serial = Read-SerialLog $path
    $bounds = [regex]::Match($serial, '\(File Manager\) bounds x=(-?\d+) y=(-?\d+) width=(\d+) height=(\d+)')
    $pointer = [regex]::Match($serial, 'Wayland Dock windows ready: count=\d+ focused=-?\d+ pointer_x=(-?\d+) pointer_y=(-?\d+)')
    if (-not $bounds.Success -or -not $pointer.Success) { throw 'File Manager icon geometry unavailable.' }
    $x = [int]$bounds.Groups[1].Value + [int]([int]$bounds.Groups[3].Value * 135 / 320)
    $y = [int]$bounds.Groups[2].Value + [int]([int]$bounds.Groups[4].Value * 75 / 180)
    $px = [int]$pointer.Groups[1].Value; $py = [int]$pointer.Groups[2].Value
    if ($script:lastQmpPointerX -ge 0 -and $script:lastQmpPointerY -ge 0) {
        $px = $script:lastQmpPointerX; $py = $script:lastQmpPointerY
    }
    Send-QmpCoordinateClick $port $px $py $x $y 'file-icons-select'
    Wait-FileManagerMarker $path 'File Manager: selection index=0 name=grid'
    . (Join-Path $PSScriptRoot 'qemu-qmp-screenshot.ps1')
    Save-QemuDisplaySnapshot -Port $port -Path "$path.file-icons.ppm"
    foreach ($click in 1..2) {
        Send-QmpEvents $port @(@{ type = 'btn'; data = @{ down = $true; button = 'left' } }) "file-icons-down-$click"
        Start-Sleep -Milliseconds 50
        Send-QmpEvents $port @(@{ type = 'btn'; data = @{ down = $false; button = 'left' } }) "file-icons-up-$click"
        Start-Sleep -Milliseconds 50
    }
    Wait-FileManagerMarker $path 'File Manager: history visit path=/data/home/grid'
    Send-QmpFileHistoryChord $port 'left'
    Wait-FileManagerMarker $path 'File Manager: history back path=/data/home'
    Send-QmpControlChord $port '1'
    Wait-FileManagerMarker $path 'File Manager: view list'
    Send-QmpControlChord $port '2'
    Wait-FileManagerMarker $path 'File Manager: view icons'
    Send-QmpKeyTap $port 'home' 'file-icons-keyboard-select'
    Wait-FileManagerMarker $path 'File Manager: selection index=0 name=grid' 2
    Write-Output 'File Manager icon view selection, double click and view switching PASS.'
}
function Test-QmpFileManagerSearch([int]$port, [string]$path) {
    Wait-FileManagerMarker $path 'File Manager: ready path=/data/home items=0'
    Wait-FileManagerMarker $path 'File Manager: keyboard focus entered'
    $created = 0
    foreach ($name in @('alpha', 'beta')) {
        Send-QmpKeyTap $port 'm' "file-search-menu-$name"
        Send-QmpKeyTap $port '2' "file-search-new-file-$name"
        foreach ($ch in $name.ToCharArray()) {
            Send-QmpKeyTap $port ([string]$ch) "file-search-name-$name-$ch"
        }
        Send-QmpKeyTap $port 'ret' "file-search-create-$name"
        $created += 1
        Wait-FileManagerMarker $path 'File Manager: operation 3 PASS' $created
    }
    Send-QmpKeyTap $port 'm' 'file-search-menu-hidden'
    Send-QmpKeyTap $port '2' 'file-search-new-file-hidden'
    foreach ($key in @('dot', 'h', 'i', 'd', 'd', 'e', 'n')) {
        Send-QmpKeyTap $port $key "file-search-name-hidden-$key"
    }
    Send-QmpKeyTap $port 'ret' 'file-search-create-hidden'
    Wait-FileManagerMarker $path 'File Manager: operation 3 PASS' 3
    Send-QmpControlChord $port 'f'
    foreach ($ch in @('a', 'l', 'p', 'h', 'a')) {
        Send-QmpKeyTap $port $ch 'file-search-query'
    }
    Send-QmpKeyTap $port 'ret' 'file-search-apply'
    Wait-FileManagerMarker $path 'File Manager: search query=alpha path=/data/home matches=1'
    Send-QmpControlChord $port 'l'
    Send-QmpKeyTap $port 'ret' 'file-search-clear-navigate'
    Wait-FileManagerMarker $path 'File Manager: search cleared path=/data/home'
    Send-QmpControlShiftChord $port 's'
    Wait-FileManagerMarker $path 'File Manager: sort mode=name_asc path=/data/home entries=2 first=alpha last=beta'
    Send-QmpControlShiftChord $port 's'
    Wait-FileManagerMarker $path 'File Manager: sort mode=name_desc path=/data/home entries=2 first=beta last=alpha'
    Send-QmpControlChord $port 'h'
    Wait-FileManagerMarker $path 'File Manager: hidden mode=shown path=/data/home entries=3 first=beta last=.hidden'
    Send-QmpControlChord $port 'h'
    Wait-FileManagerMarker $path 'File Manager: hidden mode=hidden path=/data/home entries=2 first=beta last=alpha'
    Send-QmpControlChord $port 'l'
    foreach ($key in @('slash', 'd', 'a', 't', 'a', 'slash', 'dot',
                       'f', 'i', 'x', 't', 'u', 'r', 'e', 's', 'ret')) {
        Send-QmpKeyTap $port $key 'file-search-fixtures-location'
    }
    Wait-FileManagerMarker $path 'File Manager: history visit path=/data/.fixtures'
    Send-QmpControlShiftChord $port 's'
    Wait-FileManagerMarker $path 'File Manager: sort mode=size_asc path=/data/.fixtures entries=3 first=small-10.txt last=large-30.bin'
    Send-QmpControlShiftChord $port 's'
    Wait-FileManagerMarker $path 'File Manager: sort mode=size_desc path=/data/.fixtures entries=3 first=large-30.bin last=small-10.txt'
    Send-QmpControlShiftChord $port 's'
    Wait-FileManagerMarker $path 'File Manager: sort mode=ext_asc path=/data/.fixtures entries=3 first=large-30.bin last=small-10.txt'
    Send-QmpControlShiftChord $port 's'
    Wait-FileManagerMarker $path 'File Manager: sort mode=ext_desc path=/data/.fixtures entries=3 first=small-10.txt last=large-30.bin'
    Send-QmpControlShiftChord $port 's'
    Wait-FileManagerMarker $path 'File Manager: sort mode=date_asc path=/data/.fixtures entries=3 first=small-10.txt last=large-30.bin'
    Send-QmpControlShiftChord $port 's'
    Wait-FileManagerMarker $path 'File Manager: sort mode=date_desc path=/data/.fixtures entries=3 first=large-30.bin last=small-10.txt'
    Send-QmpKeyTap $port 'home' 'file-properties-select'
    Wait-FileManagerMarker $path 'File Manager: selection index=0 name=large-30.bin'
    Send-QmpKeyTap $port 'm' 'file-properties-menu'
    Send-QmpKeyTap $port 'p' 'file-properties-open'
    Wait-FileManagerMarker $path 'File Manager: properties name=large-30.bin type=File size=30 B modified=2001-09-09 01:50 UTC attributes=Visible, Writable'
    Wait-FileManagerMarker $path 'File Manager: properties path=/data/.fixtures/large-30.bin'
    . (Join-Path $PSScriptRoot 'qemu-qmp-screenshot.ps1')
    Save-QemuDisplaySnapshot -Port $port -Path "$path.file-properties.ppm"
    Send-QmpKeyTap $port 'ret' 'file-properties-close-enter'
    Wait-FileManagerMarker $path 'File Manager: properties closed'
    Send-QmpKeyTap $port 'm' 'file-properties-menu-reopen'
    Send-QmpKeyTap $port 'p' 'file-properties-open-escape'
    Wait-FileManagerMarker $path 'File Manager: properties name=large-30.bin type=File size=30 B modified=2001-09-09 01:50 UTC attributes=Visible, Writable' 2
    Send-QmpKeyTap $port 'esc' 'file-properties-close-escape'
    Wait-FileManagerMarker $path 'File Manager: properties closed' 2
    $serial = Read-SerialLog $path
    $bounds = [regex]::Match($serial,
        '\(File Manager\) bounds x=(-?\d+) y=(-?\d+) width=(\d+) height=(\d+)')
    $pointer = [regex]::Match($serial,
        'Wayland Dock windows ready: count=\d+ focused=-?\d+ pointer_x=(-?\d+) pointer_y=(-?\d+)')
    if (-not $bounds.Success -or -not $pointer.Success) {
        throw 'File Manager properties geometry unavailable.'
    }
    $targetX = [int]$bounds.Groups[1].Value + [int]([int]$bounds.Groups[3].Value * 200 / 320)
    $targetY = [int]$bounds.Groups[2].Value + [int]([int]$bounds.Groups[4].Value * 160 / 180)
    $px = [int]$pointer.Groups[1].Value
    $py = [int]$pointer.Groups[2].Value
    if ($script:lastQmpPointerX -ge 0 -and $script:lastQmpPointerY -ge 0) {
        $px = $script:lastQmpPointerX
        $py = $script:lastQmpPointerY
    }
    Send-QmpKeyTap $port 'm' 'file-properties-pointer-menu'
    Send-QmpCoordinateClick $port $px $py $targetX $targetY 'file-properties-pointer-open'
    Wait-FileManagerMarker $path 'File Manager: properties name=large-30.bin type=File size=30 B modified=2001-09-09 01:50 UTC attributes=Visible, Writable' 3
    Send-QmpCoordinateClick $port $targetX $targetY $targetX $targetY 'file-properties-pointer-close'
    Wait-FileManagerMarker $path 'File Manager: properties closed' 3
    Write-Output 'File Manager search, sorting, hidden-files and properties QMP acceptance passed.'
}

function Test-QmpFileManagerOperations([int]$port, [string]$path) {
    # The acceptance disk must have an empty home directory.
    $homeRoot = if ($DataDisk) { '/data/home' } else { '/ext/home' }
    Wait-FileManagerMarker $path "File Manager: ready path=$homeRoot items=0"
    Wait-FileManagerMarker $path 'File Manager: keyboard focus entered'
    $serial = Read-SerialLog $path
    $bounds = [regex]::Match($serial,
        '\(File Manager\) bounds x=(-?\d+) y=(-?\d+) width=(\d+) height=(\d+)')
    $pointer = [regex]::Match($serial,
        'Wayland Dock windows ready: count=\d+ focused=-?\d+ pointer_x=(-?\d+) pointer_y=(-?\d+)')
    if (-not $bounds.Success -or -not $pointer.Success) {
        throw 'File Manager context-menu geometry unavailable.'
    }
    $targetX = [int]$bounds.Groups[1].Value +
        [int]([int]$bounds.Groups[3].Value * 200 / 320)
    $targetY = [int]$bounds.Groups[2].Value +
        [int]([int]$bounds.Groups[4].Value * 100 / 180)
    $px = [int]$pointer.Groups[1].Value
    $py = [int]$pointer.Groups[2].Value
    if ($script:lastQmpPointerX -ge 0 -and $script:lastQmpPointerY -ge 0) {
        $px = $script:lastQmpPointerX
        $py = $script:lastQmpPointerY
    }
    Send-QmpCoordinateClick $port $px $py $targetX $targetY `
        'file-manager-context-open' 'right'
    Wait-FileManagerMarker $path 'File Manager: context menu opened'
    . (Join-Path $PSScriptRoot 'qemu-qmp-screenshot.ps1')
    Save-QemuDisplaySnapshot -Port $port -Path "$path.file-manager-context.ppm"
    Send-QmpKeyTap $port 'esc' 'file-manager-context-close'
    Wait-FileManagerMarker $path 'File Manager: context menu closed'
    Send-QmpKeyTap $port 'm' 'file-manager-menu'
    Send-QmpKeyTap $port '2' 'file-manager-new-file'
    foreach ($key in @('s','a','m','p','l','e')) {
        Send-QmpKeyTap $port $key "file-manager-name-$key"
    }
    Send-QmpKeyTap $port 'ret' 'file-manager-create'
    Wait-FileManagerMarker $path 'File Manager: operation 3 PASS'
    Send-QmpKeyTap $port 'down' 'file-manager-select'
    Send-QmpKeyTap $port 'f2' 'file-manager-rename'
    Send-QmpKeyTap $port 'backspace' 'file-manager-name-backspace'
    Send-QmpKeyTap $port 'x' 'file-manager-name-x'
    Send-QmpKeyTap $port 'ret' 'file-manager-rename-confirm'
    Wait-FileManagerMarker $path 'File Manager: operation 4 PASS'
    Send-QmpKeyTap $port 'down' 'file-manager-reselect'
    Send-QmpKeyTap $port 'delete' 'file-manager-delete'
    Send-QmpKeyTap $port 'ret' 'file-manager-delete-confirm'
    Wait-FileManagerMarker $path 'File Manager: trash move PASS'
    Send-QmpKeyTap $port 'm' 'file-manager-trash-menu'
    Send-QmpKeyTap $port '8' 'file-manager-open-trash'
    Wait-FileManagerMarker $path "File Manager: history visit path=$homeRoot/.os-trash"
    Send-QmpKeyTap $port 'down' 'file-manager-trash-select'
    Send-QmpKeyTap $port 'ret' 'file-manager-restore'
    Send-QmpKeyTap $port 'ret' 'file-manager-restore-confirm'
    Wait-FileManagerMarker $path 'File Manager: trash restore PASS'
    Send-QmpFileHistoryChord $port 'left'
    Wait-FileManagerMarker $path "File Manager: history back path=$homeRoot"
    Send-QmpKeyTap $port 'down' 'file-manager-restored-select'
    Send-QmpKeyTap $port 'delete' 'file-manager-retrash'
    Send-QmpKeyTap $port 'ret' 'file-manager-retrash-confirm'
    Wait-FileManagerMarker $path 'File Manager: trash move PASS' 2
    Send-QmpKeyTap $port 'm' 'file-manager-trash-reopen-menu'
    Send-QmpKeyTap $port '8' 'file-manager-trash-reopen'
    Wait-FileManagerMarker $path "File Manager: history visit path=$homeRoot/.os-trash" 2
    Send-QmpKeyTap $port 'down' 'file-manager-trash-purge-select'
    Send-QmpKeyTap $port 'delete' 'file-manager-trash-purge'
    Send-QmpKeyTap $port 'ret' 'file-manager-trash-purge-confirm'
    Wait-FileManagerMarker $path 'File Manager: trash purge PASS'
    Send-QmpFileHistoryChord $port 'left'
    Wait-FileManagerMarker $path "File Manager: history back path=$homeRoot" 2
    Send-QmpKeyTap $port 'm' 'file-manager-folder-menu'
    Send-QmpKeyTap $port '1' 'file-manager-new-folder'
    foreach ($key in @('t','e','s','t')) {
        Send-QmpKeyTap $port $key "file-manager-folder-name-$key"
    }
    Send-QmpKeyTap $port 'ret' 'file-manager-folder-create'
    Wait-FileManagerMarker $path 'File Manager: operation 2 PASS'
    Send-QmpKeyTap $port 'down' 'file-manager-folder-select'
    Send-QmpKeyTap $port 'ret' 'file-manager-folder-open'
    Wait-FileManagerMarker $path "File Manager: history visit path=$homeRoot/test"
    Send-QmpKeyTap $port 'm' 'file-manager-child-menu'
    Send-QmpKeyTap $port '2' 'file-manager-child-new'
    foreach ($key in @('c','h','i','l','d')) { Send-QmpKeyTap $port $key "file-manager-child-$key" }
    Send-QmpKeyTap $port 'ret' 'file-manager-child-create'
    Wait-FileManagerMarker $path 'File Manager: operation 3 PASS' 2
    Send-QmpFileHistoryChord $port 'left'
    Wait-FileManagerMarker $path "File Manager: history back path=$homeRoot" 3
    Send-QmpKeyTap $port 'down' 'file-manager-folder-reselect'
    Send-QmpKeyTap $port 'delete' 'file-manager-folder-delete'
    Send-QmpKeyTap $port 'ret' 'file-manager-folder-delete-confirm'
    Wait-FileManagerMarker $path 'File Manager: trash move PASS' 3
    Send-QmpKeyTap $port 'm' 'file-manager-folder-trash-menu'
    Send-QmpKeyTap $port '8' 'file-manager-folder-trash-open'
    Wait-FileManagerMarker $path "File Manager: history visit path=$homeRoot/.os-trash" 3
    Send-QmpKeyTap $port 'down' 'file-manager-folder-trash-select'
    Send-QmpKeyTap $port 'delete' 'file-manager-folder-purge'
    Send-QmpKeyTap $port 'ret' 'file-manager-folder-purge-confirm'
    Wait-FileManagerMarker $path 'File Manager: trash purge PASS' 2
    Send-QmpFileHistoryChord $port 'left'
    Wait-FileManagerMarker $path "File Manager: history back path=$homeRoot" 4
    Write-Output 'File Manager trash move, restore and permanent deletion PASS.'
}
function Send-QmpFileHistoryChord([int]$port, [string]$key) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'alt' } } }
    ) 'file-history-alt-down'
    Start-Sleep -Milliseconds 100
    Send-QmpKeyTap $port $key "file-history-$key"
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'alt' } } }
    ) 'file-history-alt-up'
}
function Test-QmpFileHistory([int]$port, [string]$path) {
    $homeRoot = '/data/home'
    Send-QmpKeyTap $port 'm' 'history-new-menu'
    Send-QmpKeyTap $port '1' 'history-new-folder'
    foreach ($key in @('t','e','s','t')) { Send-QmpKeyTap $port $key "history-name-$key" }
    Send-QmpKeyTap $port 'ret' 'history-create'
    Wait-FileManagerMarker $path 'File Manager: operation 2 PASS'
    Send-QmpKeyTap $port 'down' 'history-select'
    Send-QmpKeyTap $port 'ret' 'history-open'
    Wait-FileManagerMarker $path "File Manager: history visit path=$homeRoot/test"
    $text = Read-SerialLog $path
    $window = [regex]::Match($text, '\(File Manager\) bounds x=(-?\d+) y=(-?\d+) width=(\d+) height=(\d+)')
    $screen = [regex]::Match($text, 'Wayland Dock windows ready: count=2 focused=-?\d+ pointer_x=(-?\d+) pointer_y=(-?\d+)')
    if (-not $window.Success -or -not $screen.Success) { throw 'File Manager geometry unavailable.' }
    $x = [int]$window.Groups[1].Value
    $y = [int]$window.Groups[2].Value
    $w = [int]$window.Groups[3].Value
    $h = [int]$window.Groups[4].Value
    Send-QmpSlowCoordinateClick $port ([int]$screen.Groups[1].Value) ([int]$screen.Groups[2].Value) `
        ($x + [int]($w * 33 / 320)) ($y + [int]($h * 30 / 180)) 'history-back-button'
    Wait-FileManagerMarker $path "File Manager: history back path=$homeRoot"
    Send-QmpFileHistoryChord $port 'right'
    Wait-FileManagerMarker $path "File Manager: history forward path=$homeRoot/test"
    Send-QmpFileHistoryChord $port 'left'
    Wait-FileManagerMarker $path "File Manager: history back path=$homeRoot" 2
    Send-QmpSlowCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
        ($x + [int]($w * 60 / 320)) ($y + [int]($h * 30 / 180)) 'history-forward-button'
    Wait-FileManagerMarker $path "File Manager: history forward path=$homeRoot/test" 2
    Send-QmpFileHistoryChord $port 'left'
    Wait-FileManagerMarker $path "File Manager: history back path=$homeRoot" 3
    Send-QmpKeyTap $port 'down' 'history-cleanup-select'
    Send-QmpKeyTap $port 'delete' 'history-cleanup-delete'
    Send-QmpKeyTap $port 'ret' 'history-cleanup-confirm'
    Wait-FileManagerMarker $path 'File Manager: trash move PASS' 4
    Write-Output 'File Manager pointer and keyboard history PASS.'
    $text = Read-SerialLog $path
    $window = [regex]::Match($text, '\(File Manager\) bounds x=(-?\d+) y=(-?\d+) width=(\d+) height=(\d+)')
    if (-not $window.Success) { throw 'File Manager place geometry unavailable.' }
    $x = [int]$window.Groups[1].Value; $y = [int]$window.Groups[2].Value
    $w = [int]$window.Groups[3].Value; $h = [int]$window.Groups[4].Value
    foreach ($place in @(@{ row = 132; id = 1; path = '/data' },
                         @{ row = 151; id = 2; path = '/ext' },
                         @{ row = 83; id = 0; path = '/data/home' })) {
        Send-QmpSlowCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
            ($x + [int]($w * 40 / 320)) ($y + [int]($h * $place.row / 180)) 'file-place'
        Wait-FileManagerMarker $path "File Manager: place selected=$($place.id) path=$($place.path)"
    }
    . (Join-Path $PSScriptRoot 'qemu-qmp-screenshot.ps1')
    Save-QemuDisplaySnapshot -Port $port -Path "$path.file-places.ppm"
    Write-Output 'File Manager Places navigation PASS.'
}
function Send-QmpControlChord([int]$port, [string]$key) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'ctrl' } } }
    ) 'file-transfer-ctrl-down'
    Start-Sleep -Milliseconds 100
    Send-QmpKeyTap $port $key "file-transfer-$key"
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'ctrl' } } }
    ) 'file-transfer-ctrl-up'
}
function Send-QmpControlShiftChord([int]$port, [string]$key) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'ctrl' } } }
    ) 'file-sort-ctrl-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'shift' } } }
    ) 'file-sort-shift-down'
    Start-Sleep -Milliseconds 100
    Send-QmpKeyTap $port $key 'file-sort-key'
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'shift' } } }
    ) 'file-sort-shift-up'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'ctrl' } } }
    ) 'file-sort-ctrl-up'
}
function Select-QmpFileTransferItem([int]$port, [string]$path, [string]$name) {
    for ($i = 0; $i -lt 32; ++$i) {
        $text = Read-SerialLog $path
        $count = [regex]::Matches($text, 'File Manager: selection index=').Count
        $key = if ($i -eq 0) { 'home' } else { 'down' }
        Send-QmpKeyTap $port $key 'file-transfer-select'
        Wait-FileManagerMarker $path 'File Manager: selection index=' ($count + 1)
        $text = Read-SerialLog $path
        $matches = [regex]::Matches($text, '(?m)File Manager: selection index=\d+ name=([^\r\n]+)')
        if ($matches.Count -and $matches[$matches.Count - 1].Groups[1].Value -eq $name) { return }
    }
    throw "Could not select $name in File Manager."
}
function Test-QmpFileMultiSelect([int]$port, [string]$path) {
    Wait-FileManagerMarker $path 'File Manager: ready path=/data/home items=2'
    Select-QmpFileTransferItem $port $path 'source'
    Send-QmpKeyTap $port 'ret' 'multi-open-source'
    Wait-FileManagerMarker $path 'File Manager: history visit path=/data/home/source'
    Send-QmpControlChord $port '2'
    Wait-FileManagerMarker $path 'File Manager: view icons'
    $serial = Read-SerialLog $path
    $bounds = [regex]::Match($serial, '\(File Manager\) bounds x=(-?\d+) y=(-?\d+) width=(\d+) height=(\d+)')
    $pointer = [regex]::Match($serial, 'Wayland Dock windows ready: count=\d+ focused=-?\d+ pointer_x=(-?\d+) pointer_y=(-?\d+)')
    if (-not $bounds.Success -or -not $pointer.Success) { throw 'Multi-select geometry unavailable.' }
    $x = [int]$bounds.Groups[1].Value; $y = [int]$bounds.Groups[2].Value
    $w = [int]$bounds.Groups[3].Value; $h = [int]$bounds.Groups[4].Value
    $px = [int]$pointer.Groups[1].Value; $py = [int]$pointer.Groups[2].Value
    if ($script:lastQmpPointerX -ge 0) { $px = $script:lastQmpPointerX; $py = $script:lastQmpPointerY }
    $firstX = $x + [int]($w * 126 / 320); $secondX = $x + [int]($w * 179 / 320)
    $rowY = $y + [int]($h * 75 / 180)
    Send-QmpCoordinateClick $port $px $py $firstX $rowY 'multi-pointer-first'
    Send-QmpEvents $port @(@{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'ctrl' } } }) 'multi-pointer-ctrl-down'
    Send-QmpCoordinateClick $port $firstX $rowY $secondX $rowY 'multi-pointer-second'
    Send-QmpEvents $port @(@{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'ctrl' } } }) 'multi-pointer-ctrl-up'
    Wait-FileManagerMarker $path 'File Manager: selection count=2'
    Send-QmpControlChord $port '1'
    Send-QmpKeyTap $port 'home' 'multi-select-first'
    Send-QmpEvents $port @(@{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'shift' } } }) 'multi-shift-down'
    Start-Sleep -Milliseconds 100
    Send-QmpKeyTap $port 'down' 'multi-extend-selection'
    Send-QmpEvents $port @(@{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'shift' } } }) 'multi-shift-up'
    Wait-FileManagerMarker $path 'File Manager: selection count=2' 2
    Send-QmpControlChord $port 'x'
    Wait-FileManagerMarker $path 'File Manager: transfer cut ready path=/data/home/source/'
    Send-QmpFileHistoryChord $port 'left'
    Wait-FileManagerMarker $path 'File Manager: history back path=/data/home'
    Select-QmpFileTransferItem $port $path 'dest'
    Send-QmpKeyTap $port 'ret' 'multi-open-dest'
    Wait-FileManagerMarker $path 'File Manager: history visit path=/data/home/dest'
    Send-QmpControlChord $port 'v'
    Wait-FileManagerMarker $path 'File Manager: transfer batch completed=2 failed=0'
    Send-QmpControlChord $port 'a'
    Wait-FileManagerMarker $path 'File Manager: selected all 2'
    Send-QmpControlChord $port 'c'
    Wait-FileManagerMarker $path 'File Manager: transfer copy ready path=/data/home/dest/'
    Send-QmpFileHistoryChord $port 'left'
    Select-QmpFileTransferItem $port $path 'source'
    Send-QmpKeyTap $port 'ret' 'multi-reopen-source'
    Wait-FileManagerMarker $path 'File Manager: history visit path=/data/home/source' 2
    Send-QmpControlChord $port 'v'
    Wait-FileManagerMarker $path 'File Manager: transfer batch completed=2 failed=0' 2
    Send-QmpControlChord $port 'a'
    Send-QmpKeyTap $port 'delete' 'multi-trash'
    Send-QmpKeyTap $port 'ret' 'multi-trash-confirm'
    Wait-FileManagerMarker $path 'File Manager: batch trash action=5 completed=2 failed=0'
    Send-QmpKeyTap $port 'm' 'multi-trash-menu'
    Send-QmpKeyTap $port '8' 'multi-open-trash'
    Wait-FileManagerMarker $path 'File Manager: history visit path=/data/home/.os-trash'
    Send-QmpControlChord $port 'a'
    Send-QmpKeyTap $port 'm' 'multi-restore-menu'
    Send-QmpKeyTap $port '1' 'multi-restore-select'
    Send-QmpKeyTap $port 'ret' 'multi-restore-confirm'
    Wait-FileManagerMarker $path 'File Manager: batch trash action=10 completed=2 failed=0'
    Send-QmpFileHistoryChord $port 'left'
    Send-QmpControlChord $port 'a'
    Send-QmpControlChord $port 'c'
    Wait-FileManagerMarker $path 'File Manager: transfer copy ready path=/data/home/source/'
    Send-QmpFileManagerLaunch $port
    Wait-FileManagerMarker $path 'File Manager: ready path=/data/home items=' 2
    Wait-FileManagerMarker $path 'File Manager: keyboard focus entered' 2
    Send-QmpControlChord $port '1'
    Send-QmpKeyTap $port 'm' 'multi-target-menu'
    Send-QmpKeyTap $port '1' 'multi-target-new-folder'
    foreach ($key in @('t', 'a', 'r', 'g', 'e', 't')) { Send-QmpKeyTap $port $key 'multi-target-name' }
    Send-QmpKeyTap $port 'ret' 'multi-target-create'
    Wait-FileManagerMarker $path 'File Manager: operation 2 PASS'
    Select-QmpFileTransferItem $port $path 'target'
    Send-QmpKeyTap $port 'ret' 'multi-target-open'
    Wait-FileManagerMarker $path 'File Manager: history visit path=/data/home/target'
    Send-QmpControlChord $port 'v'
    Wait-FileManagerMarker $path 'File Manager: clipboard decoded count=2 cut=0'
    Wait-FileManagerMarker $path 'File Manager: transfer batch completed=2 failed=0' 3
    Send-QmpControlChord $port 'l'
    foreach ($key in @('slash', 'b', 'a', 'd', 'ret')) { Send-QmpKeyTap $port $key 'location-invalid' }
    Wait-FileManagerMarker $path 'File Manager: location invalid'
    Send-QmpControlChord $port 'l'
    foreach ($key in @('slash', 'd', 'a', 't', 'a', 'slash', 'h', 'o', 'm', 'e',
                        'slash', 's', 'o', 'u', 'r', 'c', 'e', 'ret')) {
        Send-QmpKeyTap $port $key 'location-source'
    }
    Wait-FileManagerMarker $path 'File Manager: history visit path=/data/home/source' 3
    Write-Output 'File Manager multi-select, batch operations, cross-window paste and address navigation PASS.'
}
function Test-QmpFileTransfer([int]$port, [string]$path) {
    Wait-FileManagerMarker $path 'File Manager: ready path=/data/home items=2'
    Select-QmpFileTransferItem $port $path 'source'
    Send-QmpControlChord $port 'c'
    Wait-FileManagerMarker $path 'File Manager: transfer copy ready path=/data/home/source'
    Select-QmpFileTransferItem $port $path 'dest'
    Send-QmpKeyTap $port 'ret' 'file-transfer-open-dest'
    Wait-FileManagerMarker $path 'File Manager: history visit path=/data/home/dest'
    Send-QmpControlChord $port 'v'
    Wait-FileManagerMarker $path 'File Manager: transfer paste PASS'
    Send-QmpControlChord $port 'v'
    Wait-FileManagerMarker $path 'File Manager: transfer paste FAIL (errno=17 cleanup=0)'
    Select-QmpFileTransferItem $port $path 'source'
    Send-QmpKeyTap $port 'ret' 'file-transfer-open-copy'
    Wait-FileManagerMarker $path 'File Manager: history visit path=/data/home/dest/source'
    Select-QmpFileTransferItem $port $path 'nested'
    Send-QmpKeyTap $port 'ret' 'file-transfer-open-nested'
    Wait-FileManagerMarker $path 'File Manager: history visit path=/data/home/dest/source/nested'
    Select-QmpFileTransferItem $port $path 'sample.bmp'
    Send-QmpKeyTap $port 'ret' 'file-transfer-preview'
    Wait-FileManagerMarker $path 'File Manager: BMP preview rendered 2x2'
    Start-Sleep -Milliseconds 500
    . (Join-Path $PSScriptRoot 'qemu-qmp-screenshot.ps1')
    $snapshot = "$path.file-transfer.ppm"
    Save-QemuDisplaySnapshot -Port $port -Path $snapshot
    & python (Join-Path $PSScriptRoot '../tests/bmp_preview_fixture.py') check $snapshot
    if ($LASTEXITCODE) { throw 'Copied image contents failed verification.' }
    Send-QmpKeyTap $port 'esc' 'file-transfer-close-preview'
    Select-QmpFileTransferItem $port $path 'sample.bmp'
    Send-QmpControlChord $port 'x'
    Wait-FileManagerMarker $path 'File Manager: transfer cut ready path=/data/home/dest/source/nested/sample.bmp'
    $homeVisits = [regex]::Matches((Read-SerialLog $path),
        'File Manager: history visit path=/data/home').Count
    Send-QmpFileHistoryChord $port 'home'
    Wait-FileManagerMarker $path 'File Manager: history visit path=/data/home' ($homeVisits + 1)
    Send-QmpControlChord $port 'v'
    Wait-FileManagerMarker $path 'File Manager: transfer paste PASS' 2 20 $true
    Select-QmpFileTransferItem $port $path 'sample.bmp'
    Send-QmpKeyTap $port 'ret' 'file-transfer-moved-preview'
    Wait-FileManagerMarker $path 'File Manager: BMP preview rendered 2x2' 2
    Send-QmpKeyTap $port 'esc' 'file-transfer-close-moved-preview'
    Select-QmpFileTransferItem $port $path 'sample.bmp'
    Send-QmpControlChord $port 'x'
    Wait-FileManagerMarker $path 'File Manager: transfer cut ready path=/data/home/sample.bmp'
    $window = [regex]::Match((Read-SerialLog $path),
        '\(File Manager\) bounds x=(-?\d+) y=(-?\d+) width=(\d+) height=(\d+)')
    if (-not $window.Success) { throw 'File Manager place geometry unavailable.' }
    $x = [int]$window.Groups[1].Value; $y = [int]$window.Groups[2].Value
    $w = [int]$window.Groups[3].Value; $h = [int]$window.Groups[4].Value
    Send-QmpSlowCoordinateClick $port $script:lastQmpPointerX $script:lastQmpPointerY `
        ($x + [int]($w * 40 / 320)) ($y + [int]($h * 151 / 180)) 'file-transfer-local-volume'
    Wait-FileManagerMarker $path 'File Manager: place selected=2 path=/ext'
    Select-QmpFileTransferItem $port $path 'home'
    Send-QmpKeyTap $port 'ret' 'file-transfer-local-home'
    Wait-FileManagerMarker $path 'File Manager: history visit path=/ext/home'
    Send-QmpControlChord $port 'v'
    Wait-FileManagerMarker $path 'File Manager: transfer paste PASS' 3 30 $true
    Select-QmpFileTransferItem $port $path 'sample.bmp'
    Send-QmpKeyTap $port 'ret' 'file-transfer-cross-volume-preview'
    Wait-FileManagerMarker $path 'File Manager: BMP preview rendered 2x2' 3
    Write-Output 'File Manager recursive copy, collision and cross-volume move PASS.'
}
function Test-QmpZipExtract([int]$port, [string]$path) {
    Wait-FileManagerMarker $path 'File Manager: ready path=/data/home items=2'
    Select-QmpFileTransferItem $port $path 'good.zip'
    Send-QmpKeyTap $port 'ret' 'zip-open-good'
    Wait-FileManagerMarker $path 'File Manager: archive open PASS'
    Send-QmpKeyTap $port 'e' 'zip-extract-request'
    Send-QmpKeyTap $port 'ret' 'zip-extract-confirm'
    Wait-FileManagerMarker $path 'File Manager: archive extract started'
    Send-QmpKeyTap $port 'esc' 'zip-cancel'
    Wait-FileManagerMarker $path 'File Manager: archive extract FAIL (errno=125 cleanup=0)' 1 180
    Send-QmpKeyTap $port 'e' 'zip-retry-request'
    Send-QmpKeyTap $port 'ret' 'zip-retry-confirm'
    Wait-FileManagerMarker $path 'File Manager: archive extract PASS (errno=0 cleanup=0)' 1 180
    Select-QmpFileTransferItem $port $path 'good.zip'
    Send-QmpKeyTap $port 'ret' 'zip-reopen-good'
    Wait-FileManagerMarker $path 'File Manager: archive open PASS' 2
    Send-QmpKeyTap $port 'e' 'zip-collision-request'
    Send-QmpKeyTap $port 'ret' 'zip-collision-confirm'
    Wait-FileManagerMarker $path 'File Manager: archive extract FAIL (errno=17 cleanup=0)'
    Send-QmpKeyTap $port 'esc' 'zip-close-good'
    Select-QmpFileTransferItem $port $path 'bad.zip'
    Send-QmpKeyTap $port 'ret' 'zip-open-bad'
    Wait-FileManagerMarker $path 'File Manager: archive open PASS' 3
    Send-QmpKeyTap $port 'e' 'zip-bad-request'
    Send-QmpKeyTap $port 'ret' 'zip-bad-confirm'
    Wait-FileManagerMarker $path 'File Manager: archive extract FAIL (errno=22 cleanup=0)'
    Send-QmpKeyTap $port 'esc' 'zip-close-bad'
    Select-QmpFileTransferItem $port $path 'good.zip.extracted'
    Send-QmpKeyTap $port 'm' 'zip-create-menu'
    Send-QmpKeyTap $port '9' 'zip-create-selected'
    Wait-FileManagerMarker $path 'File Manager: archive create PASS (errno=0 cleanup=0)' 1 180
    Select-QmpFileTransferItem $port $path 'good.zip.extracted'
    Send-QmpKeyTap $port 'm' 'zip-create-collision-menu'
    Send-QmpKeyTap $port '9' 'zip-create-collision'
    Wait-FileManagerMarker $path 'File Manager: archive create FAIL (errno=17 cleanup=0)'
    Select-QmpFileTransferItem $port $path 'good.zip.extracted.zip'
    Send-QmpKeyTap $port 'ret' 'zip-open-created'
    Wait-FileManagerMarker $path 'File Manager: archive open PASS' 4
    Send-QmpKeyTap $port 'e' 'zip-extract-created-request'
    Send-QmpKeyTap $port 'ret' 'zip-extract-created-confirm'
    Wait-FileManagerMarker $path 'File Manager: archive extract PASS (errno=0 cleanup=0)' 2 180
    Select-QmpFileTransferItem $port $path 'good.zip.extracted.zip.extracted'
    Send-QmpKeyTap $port 'ret' 'zip-open-created-result'
    Wait-FileManagerMarker $path 'File Manager: history visit path=/data/home/good.zip.extracted.zip.extracted'
    Select-QmpFileTransferItem $port $path 'good.zip.extracted'
    Send-QmpKeyTap $port 'ret' 'zip-open-created-root'
    Wait-FileManagerMarker $path 'File Manager: history visit path=/data/home/good.zip.extracted.zip.extracted/good.zip.extracted'
    Select-QmpFileTransferItem $port $path 'nested'
    Send-QmpKeyTap $port 'ret' 'zip-open-created-nested'
    Wait-FileManagerMarker $path 'File Manager: history visit path=/data/home/good.zip.extracted.zip.extracted/good.zip.extracted/nested'
    Select-QmpFileTransferItem $port $path 'payload.txt'
    Send-QmpFileHistoryChord $port 'home'
    Wait-FileManagerMarker $path 'File Manager: history visit path=/data/home' 2
    Select-QmpFileTransferItem $port $path 'good.zip.extracted'
    Send-QmpKeyTap $port 'ret' 'zip-open-result'
    Wait-FileManagerMarker $path 'File Manager: history visit path=/data/home/good.zip.extracted'
    Select-QmpFileTransferItem $port $path 'nested'
    Send-QmpKeyTap $port 'ret' 'zip-open-nested'
    Wait-FileManagerMarker $path 'File Manager: history visit path=/data/home/good.zip.extracted/nested'
    Select-QmpFileTransferItem $port $path 'payload.txt'
    Send-QmpKeyTap $port 'ret' 'zip-open-payload'
    Write-Output 'ZIP creation, extraction, collision, corrupt payload and nested navigation PASS.'
}
function Test-QmpFileClipboard([int]$port, [string]$path) {
    Wait-FileManagerMarker $path 'File Manager: ready path=/data/home items='
    Wait-FileManagerMarker $path 'File Manager: keyboard focus entered'
    Select-QmpFileTransferItem $port $path 'source'
    Send-QmpControlChord $port 'c'
    Wait-FileManagerMarker $path 'File Manager: transfer copy ready path=/data/home/source'
    Send-QmpFileManagerLaunch $port
    Wait-FileManagerMarker $path 'File Manager: ready path=/data/home items=' 2
    Wait-FileManagerMarker $path 'File Manager: keyboard focus entered' 2
    Send-QmpControlChord $port '1'
    Wait-FileManagerMarker $path 'File Manager: view list' 2
    Select-QmpFileTransferItem $port $path 'dest'
    Send-QmpKeyTap $port 'ret' 'clipboard-open-dest'
    Wait-FileManagerMarker $path 'File Manager: history visit path=/data/home/dest'
    Send-QmpControlChord $port 'v'
    Wait-FileManagerMarker $path 'File Manager: requesting external file clipboard'
    Wait-FileManagerMarker $path 'File Manager: clipboard source sent file URI'
    Wait-FileManagerMarker $path 'File Manager: transfer paste PASS'
    Select-QmpFileTransferItem $port $path 'source'
    Send-QmpKeyTap $port 'ret' 'clipboard-open-source'
    Wait-FileManagerMarker $path 'File Manager: history visit path=/data/home/dest/source'
    Select-QmpFileTransferItem $port $path 'nested'
    Send-QmpKeyTap $port 'ret' 'clipboard-open-nested'
    Wait-FileManagerMarker $path 'File Manager: history visit path=/data/home/dest/source/nested'
    Select-QmpFileTransferItem $port $path 'sample.bmp'
    Send-QmpControlChord $port 'x'
    Wait-FileManagerMarker $path 'File Manager: transfer cut ready path=/data/home/dest/source/nested/sample.bmp'
    Send-QmpAltTab $port 1
    Start-Sleep -Milliseconds 400
    Send-QmpControlChord $port 'v'
    Wait-FileManagerMarker $path 'File Manager: requesting external file clipboard' 2
    Wait-FileManagerMarker $path 'File Manager: transfer paste PASS' 2
    Select-QmpFileTransferItem $port $path 'sample.bmp'
    Send-QmpKeyTap $port 'ret' 'clipboard-preview-moved'
    Wait-FileManagerMarker $path 'File Manager: BMP preview rendered 2x2'
    Write-Output 'Cross-window Wayland file copy and cut PASS.'
}
function Test-QmpBmpPreview([int]$port, [string]$path) {
    Wait-FileManagerMarker $path 'File Manager: ready path=/data/home items=1'
    Send-QmpKeyTap $port 'down' 'bmp-preview-select'
    Send-QmpKeyTap $port 'ret' 'bmp-preview-open'
    Wait-FileManagerMarker $path 'File Manager: BMP preview rendered 2x2'
    Start-Sleep -Milliseconds 1000
    . (Join-Path $PSScriptRoot 'qemu-qmp-screenshot.ps1')
    $snapshot = "$path.bmp-preview.ppm"
    Save-QemuDisplaySnapshot -Port $port -Path $snapshot
    & python (Join-Path $PSScriptRoot '../tests/bmp_preview_fixture.py') check $snapshot
    if ($LASTEXITCODE) { throw "BMP preview colors missing from $snapshot" }
    Send-QmpKeyTap $port 'ret' 'bmp-wallpaper-import'
    Wait-FileManagerMarker $path 'File Manager: wallpaper import PASS'
    Start-Sleep -Milliseconds 1000
    $wallpaper = "$path.bmp-wallpaper.ppm"
    Save-QemuDisplaySnapshot -Port $port -Path $wallpaper
    & python (Join-Path $PSScriptRoot '../tests/bmp_preview_fixture.py') check $wallpaper 30000
    if ($LASTEXITCODE) { throw "Imported wallpaper colors missing from $wallpaper" }
    Send-QmpKeyTap $port 'esc' 'bmp-preview-back'
    Write-Output 'File Manager BMP preview QEMU acceptance PASS.'
}
function Test-QmpImageViewer([int]$port, [string]$path) {
    Wait-FileManagerMarker $path 'File Manager: ready path=/data/home items=2'
    Send-QmpKeyTap $port 'down' 'image-viewer-select'
    Send-QmpKeyTap $port 'ret' 'image-viewer-preview'
    Wait-FileManagerMarker $path 'File Manager: BMP preview rendered 128x64'
    Send-QmpKeyTap $port 'o' 'image-viewer-open'
    Wait-FileManagerMarker $path 'app-manager: launched org.os.system.image-viewer'
    Wait-FileManagerMarker $path 'Image Viewer: BMP rendered 128x64'
    Start-Sleep -Milliseconds 1000
    . (Join-Path $PSScriptRoot 'qemu-qmp-screenshot.ps1')
    $snapshot = "$path.image-viewer.ppm"
    Save-QemuDisplaySnapshot -Port $port -Path $snapshot
    & python (Join-Path $PSScriptRoot '../tests/bmp_preview_fixture.py') check $snapshot
    if ($LASTEXITCODE) { throw "Image Viewer colors missing from $snapshot" }
    Send-QmpKeyTap $port 'equal' 'image-viewer-zoom-in'
    Send-QmpKeyTap $port 'equal' 'image-viewer-zoom-in'
    Wait-FileManagerMarker $path 'Image Viewer: zoom 4'
    foreach ($i in 1..10) { Send-QmpKeyTap $port 'right' 'image-viewer-pan-right' }
    Wait-FileManagerMarker $path 'Image Viewer: pan' 10
    Start-Sleep -Milliseconds 500
    $panned = "$path.image-viewer-panned.ppm"
    Save-QemuDisplaySnapshot -Port $port -Path $panned
    $bounds = [regex]::Match((Read-SerialLog $path),
        '\(Image Viewer\) bounds x=(\d+) y=(\d+) width=(\d+) height=(\d+)')
    if (-not $bounds.Success) { throw 'Image Viewer bounds unavailable.' }
    $x = [int]$bounds.Groups[1].Value; $y = [int]$bounds.Groups[2].Value
    $w = [int]$bounds.Groups[3].Value; $h = [int]$bounds.Groups[4].Value
    $left = $x + [int][Math]::Floor($w * 12 / 320)
    $top = $y + [int][Math]::Floor($h * 30 / 180)
    $width = [int][Math]::Floor($w * 308 / 320) - ($left - $x)
    $height = [int][Math]::Floor($h * 150 / 180) - ($top - $y)
    & python (Join-Path $PSScriptRoot '../tests/bmp_preview_fixture.py') check-right `
        $panned $left $top $width $height
    if ($LASTEXITCODE) { throw "Image Viewer pan did not display the right side of $panned" }
    Send-QmpKeyTap $port '0' 'image-viewer-fit'
    Wait-FileManagerMarker $path 'Image Viewer: zoom 1'
    Send-QmpAltF4 $port
    Wait-FileManagerMarker $path 'Wayland welcome: toplevel close received'
    Wait-FileManagerMarker $path 'File Manager: keyboard focus entered' 2
    if ((Read-SerialLog $path).Contains('error in client communication')) {
        throw 'Wayland client communication failed during viewer focus changes.'
    }
    Send-QmpKeyTap $port 'esc' 'image-viewer-back-to-files'
    Send-QmpKeyTap $port 'down' 'text-viewer-select'
    Send-QmpKeyTap $port 'ret' 'text-viewer-preview'
    Send-QmpKeyTap $port 'ret' 'text-viewer-open'
    Wait-FileManagerMarker $path 'app-manager: launched org.os.system.text-viewer'
    Wait-FileManagerMarker $path 'Text Viewer: loaded'
    Write-Output 'Image and Text Viewer handoff QEMU acceptance PASS.'
}
function Send-QmpKeyboardLockSmoke([int]$port) {
    Send-QmpKeyTap $port 'num_lock' 'keypad-num-lock-on'
    Send-QmpKeyTap $port 'kp_7' 'keypad-num-lock-seven'
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'shift' } } }
    ) 'keypad-shift-down'
    Start-Sleep -Milliseconds 100
    Send-QmpKeyTap $port 'kp_7' 'keypad-shift-seven'
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'shift' } } }
    ) 'keypad-shift-up'
    Start-Sleep -Milliseconds 100
    Send-QmpKeyTap $port 'num_lock' 'keypad-num-lock-off'
    Send-QmpKeyTap $port 'kp_7' 'keypad-navigation-seven'
    Send-QmpKeyTap $port 'scroll_lock' 'keypad-scroll-lock-on'
    Send-QmpKeyTap $port 'scroll_lock' 'keypad-scroll-lock-off'
    Write-Output 'QMP injected Num Lock, Scroll Lock, KP7, and Shift+KP7 transitions.'
}
function Send-QmpAltF4([int]$port) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'alt' } } }
    ) 'alt-f4-alt-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'f4' } } }
    ) 'alt-f4-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'f4' } } },
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'alt' } } }
    ) 'alt-f4-up'
    Write-Output 'QMP injected Alt+F4.'
}
function Send-QmpAltTab([int]$port, [int]$cycles = 3) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'alt' } } }
    ) 'alt-tab-alt-down'
    Start-Sleep -Milliseconds 150
    for ($cycle = 0; $cycle -lt $cycles; $cycle++) {
        Send-QmpEvents $port @(
            @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'tab' } } }
        ) "alt-tab-cycle-$cycle-down"
        Start-Sleep -Milliseconds 120
        Send-QmpEvents $port @(
            @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'tab' } } }
        ) "alt-tab-cycle-$cycle-up"
        Start-Sleep -Milliseconds 300
    }
    Start-Sleep -Milliseconds 500
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'alt' } } }
    ) 'alt-tab-alt-up'
    Write-Output "QMP cycled $cycles times with Alt+Tab and released Alt."
}
function Send-QmpMetaTab([int]$port, [int]$cycles = 1) {
    Start-Sleep -Milliseconds 400
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'meta_l' } } }
    ) 'meta-tab-meta-down'
    Start-Sleep -Milliseconds 150
    for ($cycle = 0; $cycle -lt $cycles; $cycle++) {
        Send-QmpEvents $port @(
            @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'tab' } } }
        ) "meta-tab-cycle-$cycle-down"
        Start-Sleep -Milliseconds 120
        Send-QmpEvents $port @(
            @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'tab' } } }
        ) "meta-tab-cycle-$cycle-up"
        Start-Sleep -Milliseconds 300
    }
    Start-Sleep -Milliseconds 500
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'meta_l' } } }
    ) 'meta-tab-meta-up'
    Write-Output "QMP cycled $cycles times with Meta+Tab and released Meta."
}
function Send-QmpAltF10([int]$port) {
    foreach ($toggle in 1..2) {
        Send-QmpEvents $port @(
            @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'alt' } } },
            @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'f10' } } }
        ) "alt-f10-$toggle-down"
        Start-Sleep -Milliseconds 150
        Send-QmpEvents $port @(
            @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'f10' } } },
            @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'alt' } } }
        ) "alt-f10-$toggle-up"
        Start-Sleep -Milliseconds 500
    }
    Write-Output 'QMP toggled the OS window manager maximize shortcut twice.'
}
function Send-QmpAltF8([int]$port) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'alt' } } }
    ) 'welcome-resize-alt-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'f8' } } }
    ) 'welcome-resize-f8-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'f8' } } },
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'alt' } } }
    ) 'welcome-resize-hotkey-up'
    Start-Sleep -Milliseconds 100
}
function Send-QmpWelcomeResize([int]$port) {
    Send-QmpAltF8 $port
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'right' } } }
    ) 'welcome-resize-right-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'right' } } }
    ) 'welcome-resize-right-up'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'ret' } } }
    ) 'welcome-resize-enter-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'ret' } } }
    ) 'welcome-resize-enter-up'
    Write-Output 'QMP requested a keyboard resize of the Welcome window.'
}
function Send-QmpWelcomeWindowMenuAction([int]$port, [int]$menuRow = 0) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'alt' } } }
    ) 'welcome-window-menu-alt-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'f3' } } }
    ) 'welcome-window-menu-f3-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'f3' } } },
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'alt' } } }
    ) 'welcome-window-menu-hotkey-up'
    Start-Sleep -Milliseconds 100
    for ($index = 0; $index -le $menuRow; $index++) {
        Send-QmpEvents $port @(
            @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'down' } } }
        ) "welcome-window-menu-down-$index-down"
        Start-Sleep -Milliseconds 100
        Send-QmpEvents $port @(
            @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'down' } } }
        ) "welcome-window-menu-down-$index-up"
        Start-Sleep -Milliseconds 100
    }
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'ret' } } }
    ) 'welcome-window-menu-enter-down'
    Start-Sleep -Milliseconds 100
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'ret' } } }
    ) 'welcome-window-menu-enter-up'
    Write-Output "QMP opened the OS window menu and selected row $menuRow."
}
function Send-QmpMinimizedDockRestore([int]$port, [int]$pointerX,
                                     [int]$pointerY, [int]$screenWidth,
                                     [int]$screenHeight) {
    if ($screenWidth -le 0 -or $screenHeight -le 0) {
        throw 'Minimized-window Dock restore requires a nonempty output.'
    }
    $layout = Get-QmpDockLayout $screenWidth $screenHeight 1
    if ($layout.Width -le 0) {
        throw 'Minimized-window Dock restore has no available button area.'
    }
    $targetX = $layout.Start + [int][Math]::Truncate($layout.Width / 2)
    $barHeight = if ($screenHeight -lt 120) {
        if ($screenHeight -lt 32) { $screenHeight } else { 28 }
    } elseif ($screenHeight -lt 240) { 36 } else { 48 }
    $targetY = $screenHeight - [int][Math]::Truncate($barHeight / 2)
    Send-QmpCoordinateClick $port $pointerX $pointerY $targetX $targetY `
        'minimized-window-dock-restore'
    Write-Output "QMP clicked the minimized Welcome Dock item at $targetX,$targetY."
}
function Send-QmpKeyboardMoveSmoke([int]$port) {
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'alt' } } },
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'f7' } } }
    ) 'keyboard-move-cancel-hotkey-down'
    Start-Sleep -Milliseconds 120
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'f7' } } },
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'alt' } } }
    ) 'keyboard-move-cancel-hotkey-up'
    Start-Sleep -Milliseconds 120
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'right' } } }
    ) 'keyboard-move-cancel-right-down'
    Start-Sleep -Milliseconds 120
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'right' } } }
    ) 'keyboard-move-cancel-right-up'
    Start-Sleep -Milliseconds 160
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'esc' } } }
    ) 'keyboard-move-cancel-escape-down'
    Start-Sleep -Milliseconds 120
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'esc' } } }
    ) 'keyboard-move-cancel-escape-up'
    Start-Sleep -Milliseconds 250

    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'alt' } } },
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'f7' } } }
    ) 'keyboard-move-commit-hotkey-down'
    Start-Sleep -Milliseconds 120
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'f7' } } },
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'alt' } } }
    ) 'keyboard-move-commit-hotkey-up'
    Start-Sleep -Milliseconds 120
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'down' } } }
    ) 'keyboard-move-commit-down-down'
    Start-Sleep -Milliseconds 120
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'down' } } }
    ) 'keyboard-move-commit-down-up'
    Start-Sleep -Milliseconds 160
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'ret' } } }
    ) 'keyboard-move-commit-enter-down'
    Start-Sleep -Milliseconds 120
    Send-QmpEvents $port @(
        @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'ret' } } }
    ) 'keyboard-move-commit-enter-up'
    Write-Output 'QMP canceled and committed OS keyboard window moves.'
}
try {
    $deadline = [DateTime]::UtcNow.AddSeconds($WaitSeconds)
    if ($DesktopSession) {
        while ([DateTime]::UtcNow -lt $deadline) {
            $desktopSerial = Read-SerialLog $log
            if ($desktopSerial.Contains('KERNEL PANIC') -or $desktopSerial.Contains('kernel panic')) {
                throw "Desktop startup panicked. Inspect $log"
            }
            if ($desktopSerial.Contains('Wayland desktop frame presented') -and
                $desktopSerial.Contains('Wayland compositor service ready at /os-wayland-0')) {
                Write-Output "Desktop session ready. Serial log: $log"
                if ($ShowDisplay) { $process.WaitForExit() }
                elseif ($PostPassSeconds -gt 0) { Start-Sleep -Seconds $PostPassSeconds }
                return
            }
            if ($process.HasExited) { throw "QEMU exited during desktop startup. Inspect $log" }
            Start-Sleep -Milliseconds 250
        }
        throw "Desktop startup timed out. Inspect $log"
    }
    $waylandPassed = $false
    $dailyLifecyclePassed = $false
$sdlPassed = $false
    $mesaPassed = $false
    $dpdkEalPassed = $false
    $cherryUsbPosixPassed = $false
    $cherryUsbHidPassed = $false
    $virtioInputPassed = $false
    $cherryUsbInputInjected = $false
    $cherryUsbMouseInjected = $false
    $pointerInjected = $false
    $pointerAxisInjected = $false
    $pointerExplorerInjected = $false
    $clipboardSourceInjected = $false
    $clipboardFocusInjected = $false
    $clipboardFocusClickInjected = $false
    $clipboardRestoreInjected = $false
    $primarySelectionMoveInjected = $false
    $primarySelectionFocusInjected = $false
    $primarySelectionRestoreMoveInjected = $false
    $primarySelectionRestoreInjected = $false
    $dragDropInjected = $false
    $moveInjected = $false
    $resizeInjected = $false
    $subsurfacePointerInjected = $false
    $decorationCloseInjected = $false
    $decorationClosePassed = $false
    $popupPressInjected = $false
    $popupDismissInjected = $false
    $keyboardInjected = $false
    $composeInjected = $false
    $desktopInputComposeInjected = $false
    $desktopInputWelcomeClickInjected = $false
    $desktopInputApostropheInjected = $false
    $desktopInputEInjected = $false
    $desktopInputPopupRendered = $false
    $desktopInputPreeditPassed = $false
    $desktopInputCommitPassed = $false
    $desktopInputPopupHidden = $false
    $desktopInputPassed = $false
    $keyboardLockInjected = $false
    $fileManagerLaunchInjected = $false
    $fileManagerTestPassed = $false
    $settingsModernPassed = $false
    $inputLanguagePassed = $false
    $fileManagerModernPassed = $false
    $windowsStartMenuPassed = $false
    $sessionLockResumePassed = $false
    $dockClickInjected = $false
    $dockClickPassed = $false
    $dockFocusPassed = $false
    $dockLauncherClickInjected = $false
    $dockLauncherPassed = $false
    $dockLauncherKeyboardInjected = $false
    $dockLauncherKeyboardPassed = $false
    $dockLauncherEscapeInjected = $false
    $dockLauncherEscapePassed = $false
    $altF4Injected = $false
    $altF4Passed = $false
    $altTabInjected = $false
    $altTabPassed = $false
    $altTabFocusEntriesBefore = 0
    $altF10Injected = $false
    $altF10MaximizePassed = $false
    $altF10RestorePassed = $false
    $altF10Passed = $false
    $welcomeResizeInjected = $false
    $welcomeResizePassed = $false
    $windowMenuInjected = $false
    $windowMenuMaximizePassed = $false
    $windowMenuRestoreInjected = $false
    $windowMenuMinimizeInjected = $false
    $windowMenuDockRestoreInjected = $false
    $windowMenuDockRestorePassed = $false
    $windowMenuPassed = $false
    $keyboardMoveInjected = $false
    $keyboardMoveCancelPassed = $false
    $keyboardMoveCommitPassed = $false
    $keyboardMovePassed = $false
    $appLaunchPassed = $false
    $workspaceInjected = $false
    $workspacePassed = $false
    $settingsClipboardPassed = $false
    $settingsKeyboardLayoutPassed = $false
    $settingsPointerSpeedPassed = $false
    $settingsPointerSpeedInjected = $false
    $settingsCrossClientPassed = $false
    $clipboardProviderClickInjected = $false
    $clipboardProviderClickAttemptCount = 0
    $settingsClipboardTestInjected = $false
    $clipboardDockLaunchInjected = $false
    $clipboardDockActivationPassed = $false
    $clipboardDockLaunchCountBefore = 0
    $clipboardDockWithheldCountBefore = 0
    $forceQuitInjected = $false
    $forceQuitInstanceId = ''
    $forceQuitAccepted = $false
    $forceQuitDisconnectedClientCount = 0
    $forceQuitClientDisconnected = $false
    $forceQuitSurfaceReclaimed = $false
    $forceQuitPassed = $false
    $script:lastQmpPointerX = -1
    $script:lastQmpPointerY = -1
    $dockTargetIndex = -1
    $kernelFailed = $false
    $portIoSandboxPassed = $false
    $smpProgressPassed = $false
    $dpdkEalFailed = $false
    $virtioGpuInitPassed = $false
    $virtioGpuProviderPassed = $false
    $virtioGpuPresentPassed = $false
    $virtioGpu3DPassed = -not $VirtioGpu3D
    $virtioGpu3DCleanupPassed = -not $VirtioGpu3D
    $drmSmokePassed = -not $VirtioGpuDrmSmoke
    $virtioGpuHotplugPassed = -not $SimulateGpuHotplug
    while ([DateTime]::UtcNow -lt $deadline) {
        Start-Sleep -Milliseconds 500
        if (Test-Path -LiteralPath $log) {
            $text = Read-SerialLog $log
            $smpProgressPassed = $text.Contains('smp pinned progress PASS: 4 CPUs')
            if ($VirtioGpu) {
                $virtioGpuInitPassed = $text.Contains(
                    'virtio-gpu: 2D control queue ready')
                $virtioGpuProviderPassed = $text.Contains(
                    'Wayland compositor service: GPU output endpoint active')
                $virtioGpuPresentPassed = $text.Contains(
                    'virtio-gpu: first frame presented')
                if ($VirtioGpu3D) {
                    $virtioGpu3DPassed = $text.Contains(
                        'virtio-gpu: 3D draw verify passed') -and
                        $text.Contains('virtio-gpu: 3D capset blob bytes') -and
                        $text.Contains('virtio-gpu: 3D capset blob checksum') -and
                        $text.Contains('virtio-gpu: 3D capset blob retained') -and
                        $text.Contains('virtio-gpu: 3D capset 2 blob bytes') -and
                        $text.Contains('virtio-gpu: 3D capset 2 blob checksum') -and
                        $text.Contains('virtio-gpu: 3D capset 2 blob retained') -and
                        $text.Contains('virtio-gpu: 3D query ABI selftest = 1') -and
                        $text.Contains('virtio-gpu: 3D capset blob selftest = 1') -and
                        $text.Contains('virtio-gpu: 3D extended command bytes = 2080') -and
                        $text.Contains('virtio-gpu: 3D extended command PASS') -and
                        $text.Contains('gpu-render: provider count=1')
                    if (-not $SkipGpu3DClient -and -not $MesaVirglSmoke) {
                        $virtioGpu3DPassed = $virtioGpu3DPassed -and
                            $text.Contains('virtio-gpu 3D client: capset blob PASS') -and
                            $text.Contains('virtio-gpu 3D client: context ABI PASS') -and
                            $text.Contains('virtio-gpu 3D client: resource ABI PASS') -and
                            $text.Contains('virtio-gpu 3D client: execbuffer ABI PASS') -and
                            $text.Contains('virtio-gpu 3D client: shared backing mapping PASS') -and
                            $text.Contains('virtio-gpu 3D client: transfer ABI PASS') -and
                            $text.Contains('virtio-gpu 3D client: resource capacity 40 PASS') -and
                            $text.Contains('virtio-gpu 3D client: query ABI PASS')
                    }
                    $virtioGpu3DCleanupPassed = $text.Contains(
                        'virtio-gpu: 3D context cleanup passed')
                }
                if ($SimulateGpuHotplug) {
                    $virtioGpuHotplugPassed = Test-VirtioGpuHotplug $text
                }
            }
            if ($VirtioGpuDrmSmoke) {
                $drmSmokePassed = $text.Contains('DRM virtgpu smoke: PASS')
            }
            $settingsClipboardPassed = $text.Contains(
                'Settings Clipboard: cleared regular and primary selections without serial PASS') -and
                $text.Contains('Wayland ext_data_control_v1 regular/primary source transfer/receive/clear PASS')
            $settingsCrossClientPassed = $text.Contains(
                'Wayland ext_data_control_v1 Settings received ordinary clipboard data from an unprivileged Linux app PASS')
            $settingsClipboardPassed = $settingsClipboardPassed -and
                $settingsCrossClientPassed
            $settingsKeyboardLayoutPassed =
                $text.Contains('Settings Wayland XKB keymap received: US PASS (event=1)') -and
                $text.Contains('Wayland keyboard layout changed to English (US, Dvorak)') -and
                [regex]::IsMatch($text,
                    'Settings Wayland XKB keymap received: US-Dvorak PASS \(event=([2-9]|[1-9][0-9]+)\)')
            $settingsPointerSpeedPassed = $text.Contains(
                'Wayland pointer speed changed to 125%') -and $text.Contains(
                'Wayland pointer scroll speed changed to 125%') -and $text.Contains(
                'Wayland primary pointer button changed to right') -and $text.Contains(
                'Wayland double-click time changed to 750 ms') -and $text.Contains(
                'Wayland pointer style changed to inverted') -and $text.Contains(
                'Settings: DWM window theme changed to fluent2') -and $text.Contains(
                'Fluent 2 Mica caption backdrop applied') -and $text.Contains(
                'Fluent 2 Acrylic scene blur applied') -and $text.Contains(
                'Fluent 2 Dock Acrylic applied') -and $text.Contains(
                'Fluent 2 Dock launcher Acrylic applied') -and $text.Contains(
                'Fluent 2 Dock light palette applied') -and $text.Contains(
                'Fluent 2 Dock launcher light palette applied') -and
                $text.Contains(
                'Wayland app: light palette active (Settings)') -and $text.Contains(
                'Wayland app: light palette active (File Manager)') -and
                $text.Contains(
                'Wayland app: light palette active (Clock)') -and
                $text.Contains(
                'Wayland app: light palette active (Clipboard Example)') -and
                $text.Contains('Settings: context menu opened') -and
                $text.Contains('Settings: context menu closed') -and
                $text.Contains(
                'Wayland cursor damage matches full composition PASS')
            if ($text.Contains('KERNEL PANIC') -or
                $text.Contains('kernel panic')) {
                $kernelFailed = $true
                break
            }
            if ($VirtioInput -and
                ($text.Contains('virtio-input: initialization rejected') -or
                 $text.Contains('virtio-input: DMA quiescence failed') -or
                 $text.Contains('virtio-input: device fault; resetting') -or
                 $text.Contains('boot launch failed for virtio-input-pointer'))) {
                break
            }
            if ($text.Contains('USER FAULT') -and
                $text.Contains('after linux-wayland-framebuffer')) {
                break
            }
            if ($SessionLockResumeTest -and -not $sessionLockResumePassed -and
                $text.Contains('Wayland session restored locked') -and
                $text.Contains('Wayland compositor service ready at /os-wayland-0')) {
                Test-QmpSessionLockResume $qmpPort $log
                $sessionLockResumePassed = $true
            }
            if ($SessionPasswordResumeTest -and -not $sessionLockResumePassed -and
                $text.Contains('Wayland session restored locked') -and
                $text.Contains('Wayland compositor service ready at /os-wayland-0')) {
                Test-QmpSessionPasswordResume $qmpPort $log
                $sessionLockResumePassed = $true
            }
            if ($DailyLifecycleLoginPowerTest -and -not $dailyLifecyclePassed -and
                $text.Contains('Wayland session restored locked') -and
                $text.Contains('Wayland compositor service ready at /os-wayland-0')) {
                Test-QmpDailyLifecycleLoginPower $qmpPort $log
                $dailyLifecyclePassed = $true
                $waylandPassed = $true
            }
            if ($DailyLifecycleRecoveryTest -and -not $dailyLifecyclePassed -and
                $text.Contains('System recovery:') -and
                $text.Contains('Wayland compositor service ready at /os-wayland-0')) {
                Test-QmpDailyLifecycleRecovery $qmpPort $log
                $dailyLifecyclePassed = $true
                $waylandPassed = $true
            }
            if ($DailyLifecycleRecoverySignInTest -and -not $dailyLifecyclePassed -and
                $text.Contains('System recovery:') -and
                $text.Contains('Wayland compositor service ready at /os-wayland-0')) {
                Test-QmpDailyLifecycleRecovery $qmpPort $log -SignIn
                $dailyLifecyclePassed = $true
                $waylandPassed = $true
            }
            if ($DailyLifecycleUpdateFailTest -and -not $dailyLifecyclePassed -and
                $text.Contains('Wayland session restored locked') -and
                $text.Contains('Wayland compositor service ready at /os-wayland-0')) {
                Test-QmpDailyLifecycleUpdateFail $qmpPort $log
                $dailyLifecyclePassed = $true
                $waylandPassed = $true
            }
            if ($DailyLifecycleRestartTest -and -not $dailyLifecyclePassed -and
                $text.Contains('Wayland session restored locked') -and
                $text.Contains('Wayland compositor service ready at /os-wayland-0')) {
                Test-QmpDailyLifecycleRestart $qmpPort $log
                $dailyLifecyclePassed = $true
                $waylandPassed = $true
            }
            if ($FileManagerOnly -and
                -not $DailyLifecycleLoginPowerTest -and
                -not $DailyLifecycleRecoveryTest -and
                -not $DailyLifecycleRecoverySignInTest -and
                -not $DailyLifecycleRestartTest -and
                -not $DailyLifecycleUpdateFailTest -and
                (-not ($SessionLockResumeTest -or $SessionPasswordResumeTest) -or $sessionLockResumePassed) -and
                -not $fileManagerLaunchInjected -and
                $text.Contains('Wayland compositor service ready at /os-wayland-0') -and
                (($DesktopShellBootTest -and $text.Contains('Wayland desktop frame presented') -and
                  ($text.Contains('Dock defaults initialized') -or
                   $text.Contains('Dock pins restored count='))) -or
                 ((-not $DesktopShellBootTest) -and $text.Contains('Welcome: desktop catalog returned')))) {
                if ($DesktopShellBootTest -and $text.Contains('Wayland welcome: separate client connected')) {
                    throw 'Normal desktop startup unexpectedly launched the Welcome window.'
                }
                if ($DesktopIconFreeTest -or $DesktopIconFreeResumeTest -or
                    $DesktopFileDndTest -or $DesktopFileDndResumeTest) {
                    $phase = if ($DesktopIconFreeTest) { 'free-create' } elseif
                        ($DesktopIconFreeResumeTest) { 'free-resume' } elseif
                        ($DesktopFileDndTest) { 'dnd-create' } else { 'dnd-resume' }
                    Test-QmpDesktopFileDnd $qmpPort $log $phase
                    $fileManagerTestPassed = $true
                    $waylandPassed = $true
                } elseif ($DesktopFilesTest -or $DesktopFilesResumeTest -or $DesktopFilesRemovedTest) {
                    $phase = if ($DesktopFilesTest) { 'create' } elseif ($DesktopFilesResumeTest) {
                        'resume'
                    } else { 'removed' }
                    Test-QmpDesktopFiles $qmpPort $log $phase
                    $fileManagerTestPassed = $true
                    $waylandPassed = $true
                } elseif ($DesktopIconsTest -or $DesktopIconsResumeTest -or $DesktopIconsRemovedTest) {
                    $phase = if ($DesktopIconsTest) { 'create' } elseif ($DesktopIconsResumeTest) {
                        'remove'
                    } else { 'removed' }
                    Test-QmpDesktopIcons $qmpPort $log $phase
                    $fileManagerTestPassed = $true
                    $waylandPassed = $true
                } elseif ($InputMethodCompleteTest) {
                    Test-QmpInputMethodComplete $qmpPort $log
                    $inputLanguagePassed = $true
                    $fileManagerTestPassed = $true
                    $waylandPassed = $true
                } elseif ($InputMethodCompleteResumeTest) {
                    Test-QmpInputMethodCompleteResume $qmpPort $log
                    $inputLanguagePassed = $true
                    $fileManagerTestPassed = $true
                    $waylandPassed = $true
                } elseif ($InputLanguageTest) {
                    Test-QmpInputLanguage $qmpPort $log
                    $inputLanguagePassed = $true
                    $fileManagerTestPassed = $true
                    $waylandPassed = $true
                } elseif ($SettingsModernTest) {
                    Test-QmpSettingsModern $qmpPort $log
                    $settingsModernPassed = $true
                    $fileManagerTestPassed = $true
                    $waylandPassed = $true
                } elseif ($FileManagerModernTest) {
                    Test-QmpFileManagerModern $qmpPort $log
                    $fileManagerModernPassed = $true
                    $fileManagerTestPassed = $true
                    $waylandPassed = $true
                } elseif ($WindowsStartMenuTest) {
                    Test-QmpWindowsStartMenu $qmpPort $log
                    $windowsStartMenuPassed = $true
                    $fileManagerTestPassed = $true
                    $waylandPassed = $true
                } elseif ($DesktopShellBootTest) { Test-QmpDesktopShellBoot $qmpPort $log }
                elseif ($FileManagerShortcutTest) {
                    Send-QmpShortcutChord $qmpPort 'e'
                    Wait-SessionLockMarker $log 'Global shortcut File Manager launched'
                } else { Send-QmpFileManagerLaunch $qmpPort }
                $fileManagerLaunchInjected = $true
            }
            if ($ShowDesktopTest -and $FileManagerOnly -and
                $fileManagerLaunchInjected -and -not $fileManagerTestPassed -and
                $text.Contains('File Manager: keyboard focus entered')) {
                Test-QmpShowDesktop $qmpPort $log
                $fileManagerTestPassed = $true
                $waylandPassed = $true
            }
            if ($TitlebarDoubleClickTest -and $FileManagerOnly -and
                $fileManagerLaunchInjected -and -not $fileManagerTestPassed -and
                $text.Contains('File Manager: keyboard focus entered')) {
                Test-QmpTitlebarDoubleClick $qmpPort $log
                $fileManagerTestPassed = $true
                $waylandPassed = $true
            }
            if ($WindowsKeyTest -and $FileManagerOnly -and
                $fileManagerLaunchInjected -and -not $fileManagerTestPassed -and
                $text.Contains('File Manager: keyboard focus entered')) {
                Test-QmpWindowsKeyLauncher $qmpPort $log
                $fileManagerTestPassed = $true
                $waylandPassed = $true
            }
            if ($SettingsShortcutTest -and $FileManagerOnly -and
                $fileManagerLaunchInjected -and -not $fileManagerTestPassed -and
                $text.Contains('File Manager: keyboard focus entered')) {
                Test-QmpSettingsShortcut $qmpPort $log
                $fileManagerTestPassed = $true
                $waylandPassed = $true
            }
            if ($NotificationShortcutTest -and $FileManagerOnly -and
                $fileManagerLaunchInjected -and -not $fileManagerTestPassed -and
                $text.Contains('File Manager: keyboard focus entered')) {
                Test-QmpNotificationShortcut $qmpPort $log
                $fileManagerTestPassed = $true
                $waylandPassed = $true
            }
            if ($FileManagerSearchTest -and $FileManagerOnly -and
                $fileManagerLaunchInjected -and -not $fileManagerTestPassed -and
                $text.Contains('File Manager: keyboard focus entered')) {
                Test-QmpFileManagerSearch $qmpPort $log
                $fileManagerTestPassed = $true
                $waylandPassed = $true
            }
            if ($FileManagerOnly -and $fileManagerLaunchInjected -and
                -not $ShowDesktopTest -and -not $TitlebarDoubleClickTest -and
                -not $WindowsKeyTest -and -not $SettingsShortcutTest -and
                -not $NotificationShortcutTest -and -not $FileManagerSearchTest -and
                -not $fileManagerTestPassed -and
                $text.Contains('File Manager: keyboard focus entered')) {
                if (-not $FileManagerIconViewTest) {
                    Send-QmpControlChord $qmpPort '1'
                    Wait-FileManagerMarker $log 'File Manager: view list'
                }
                if ($FileMultiSelectTest) { Test-QmpFileMultiSelect $qmpPort $log }
                elseif ($FileManagerIconViewTest) { Test-QmpFileManagerIconView $qmpPort $log }
                elseif ($ZipExtractTest) { Test-QmpZipExtract $qmpPort $log }
                elseif ($FileClipboardTest) { Test-QmpFileClipboard $qmpPort $log }
                elseif ($FileTransferTest) { Test-QmpFileTransfer $qmpPort $log }
                elseif ($BmpPreviewTest) { Test-QmpBmpPreview $qmpPort $log }
                elseif ($ImageViewerTest) { Test-QmpImageViewer $qmpPort $log }
                else { Test-QmpFileManagerOperations $qmpPort $log }
                if ($FileHistoryTest) { Test-QmpFileHistory $qmpPort $log }
                if ($SessionLockTest) { Test-QmpSessionLock $qmpPort $log }
                if ($SessionPasswordTest) { Test-QmpSessionPassword $qmpPort $log }
                if ($ShortcutEditorTest) { Test-QmpShortcutEditor $qmpPort $log }
                if ($ShortcutEditorResumeTest) { Test-QmpShortcutResume $qmpPort $log }
                if ($LauncherSearchTest) { Test-QmpLauncherSearch $qmpPort $log }
                if ($InstalledCatalogTest) { Test-QmpInstalledCatalog $qmpPort $log $false }
                if ($InstalledCatalogRemoveTest) { Test-QmpInstalledCatalog $qmpPort $log $true }
                if ($InstalledCatalogEmptyTest) { Test-QmpInstalledCatalogEmpty $qmpPort $log }
                if ($DockPinsTest) { Test-QmpDockPins $qmpPort $log $false }
                if ($DockPinsResumeTest) { Test-QmpDockPins $qmpPort $log $true }
                if ($DockPinsEmptyTest) { Wait-SessionLockMarker $log 'Dock pins restored count=0' }
                if ($DockGroupTest) { Test-QmpDockGroup $qmpPort $log }
                if ($NativeWindowControlsTest) { Test-QmpNativeWindowControls $qmpPort $log }
                if ($SnapPickerTest) { Test-QmpSnapPicker $qmpPort $log }
                if ($SplitResizeTest) { Test-QmpSplitResize $qmpPort $log }
                if ($WindowSnapTest) { Test-QmpWindowSnap $qmpPort $log }
                if ($WindowSnapSettingsTest) { Test-QmpWindowSnapSettings $qmpPort $log $false }
                if ($WindowSnapSettingsResumeTest) { Test-QmpWindowSnapSettings $qmpPort $log $true }
                if ($AccentTest) { Test-QmpDesktopAccent $qmpPort $log $false }
                if ($AccentResumeTest) { Test-QmpDesktopAccent $qmpPort $log $true }
                if ($LauncherGridTest) { Test-QmpDesktopLauncherGrid $qmpPort $log }
                if ($LauncherStartMenuTest) { Test-QmpLauncherStartMenu $qmpPort $log $false }
                if ($LauncherStartMenuResumeTest) { Test-QmpLauncherStartMenu $qmpPort $log $true }
                if ($DesktopContextTest) { Test-QmpDesktopContext $qmpPort $log }
                if ($DefaultHandlersTest) { Test-QmpDefaultHandlers $qmpPort $log $false }
                if ($DefaultHandlersResumeTest) { Test-QmpDefaultHandlers $qmpPort $log $true }
                if ($DockAutoHideTest) { Test-QmpDockAutoHide $qmpPort $log 'enable' }
                if ($DockAutoHideResumeTest) { Test-QmpDockAutoHide $qmpPort $log 'resume' }
                if ($DockAutoHideOffResumeTest) { Test-QmpDockAutoHide $qmpPort $log 'off-resume' }
                if ($NotificationPostTest) { Test-QmpNotificationPost $qmpPort $log }
                if ($NotificationClearTest) { Test-QmpNotificationResume $qmpPort $log $true }
                if ($NotificationDismissTest) { Test-QmpNotificationDismiss $qmpPort $log }
                if ($NotificationEmptyTest) { Test-QmpNotificationResume $qmpPort $log $false }
                $fileManagerTestPassed = $true
                $waylandPassed = $true
            }
            if (($DockOnly -or $AltF4Only) -and -not $dockClickInjected -and
                $text -match 'Wayland Dock windows ready: count=2 focused=(-?\d+) pointer_x=(-?\d+) pointer_y=(-?\d+) width=(\d+) height=(\d+)') {
                $focusedIndex = [int]$Matches[1]
                if ($AltF4Only) {
                    $dockTargetIndex = 1
                    # Observe the latest focus event. The ready message can
                    # precede the first focus event on either client.
                    $focusReady = $false
                    for ($attempt = 0; $attempt -lt 4; $attempt++) {
                        $focusLog = Read-SerialLog $log
                        $primary = $focusLog.LastIndexOf('Wayland task switcher client focus enter: role=primary')
                        $secondary = $focusLog.LastIndexOf('Wayland task switcher client focus enter: role=secondary')
                        if ($primary -ge 0 -and $secondary -gt $primary) {
                            $focusReady = $true
                            break
                        }
                        Send-QmpAltTab $qmpPort 1
                        Start-Sleep -Milliseconds 400
                    }
                    if (-not $focusReady) { throw 'Could not focus the secondary window for Alt+F4.' }
                } else {
                    $dockTargetIndex = if ($focusedIndex -eq 0) { 1 } else { 0 }
                    Send-QmpDockClick $qmpPort ([int]$Matches[2]) `
                        ([int]$Matches[3]) ([int]$Matches[4]) `
                        ([int]$Matches[5]) 2 $focusedIndex
                }
                $dockClickInjected = $true
            }
            if ($PointerSpeedOnly -and $script:lastQmpPointerX -lt 0 -and
                $text -match 'Wayland compositor service ready at /os-wayland-0 width=(\d+) height=(\d+) pointer_x=(-?\d+) pointer_y=(-?\d+)') {
                $script:lastQmpPointerX = [int]$Matches[3]
                $script:lastQmpPointerY = [int]$Matches[4]
            }
            if (($AppLaunchOnly -or $TextInputOnly) -and $script:lastQmpPointerX -lt 0 -and
                $text -match 'Wayland compositor service ready at /os-wayland-0 width=(\d+) height=(\d+) pointer_x=(-?\d+) pointer_y=(-?\d+)') {
                $script:lastQmpPointerX = [int]$Matches[3]
                $script:lastQmpPointerY = [int]$Matches[4]
            }
            if (($AppLaunchOnly -or $TextInputOnly) -and -not $desktopInputWelcomeClickInjected -and
                $script:lastQmpPointerX -ge 0 -and
                $text.Contains('Wayland input method service activated')) {
                $welcomeBounds = [regex]::Match($text,
                    'Desktop Session: auto-activated instance \d+ window \d+ \(Welcome to your OS\) bounds x=(-?\d+) y=(-?\d+) width=(\d+) height=(\d+)')
                if ($welcomeBounds.Success) {
                    $welcomeX = [int]$welcomeBounds.Groups[1].Value
                    $welcomeY = [int]$welcomeBounds.Groups[2].Value
                    Send-QmpCoordinateClick $qmpPort $script:lastQmpPointerX `
                        $script:lastQmpPointerY ($welcomeX + 12) `
                        ($welcomeY + 12) 'welcome-window-raise'
                    Send-QmpCoordinateClick $qmpPort $script:lastQmpPointerX `
                        $script:lastQmpPointerY ($welcomeX + 50) `
                        ($welcomeY + 124) 'welcome-text-input-focus'
                    $desktopInputWelcomeClickInjected = $true
                    Write-Output 'QMP focused the Welcome text-input line.'
                }
            }
            if ($AppLaunchOnly -and $desktopInputPassed -and
                -not $dockLauncherClickInjected -and
                $text -match 'Wayland compositor service ready at /os-wayland-0 width=(\d+) height=(\d+) pointer_x=(-?\d+) pointer_y=(-?\d+)') {
                if ($script:lastQmpPointerX -lt 0 -or
                    $script:lastQmpPointerY -lt 0) {
                    $script:lastQmpPointerX = [int]$Matches[3]
                    $script:lastQmpPointerY = [int]$Matches[4]
                }
                Send-QmpDockLauncherSmoke $qmpPort `
                    $script:lastQmpPointerX $script:lastQmpPointerY `
                    ([int]$Matches[1]) ([int]$Matches[2])
                $dockLauncherClickInjected = $true
            }
            $clipboardProviderSelectionPublished = $text.Contains(
                'Clipboard Example: standard wl_data_device selection offered after user input')
            if ($AppLaunchOnly -and $desktopInputPassed -and
                -not $clipboardProviderSelectionPublished -and
                $clipboardProviderClickAttemptCount -lt 3 -and
                $script:lastQmpPointerX -ge 0 -and
                $text -match 'Desktop Session: auto-activated instance \d+ window \d+ \(Clipboard Example\) bounds x=(-?\d+) y=(-?\d+) width=(\d+) height=(\d+)') {
                $providerX = [int]$Matches[1]
                $providerY = [int]$Matches[2]
                $clickX = $providerX + 160
                $clickY = $providerY + 90
                Send-QmpCoordinateClick $qmpPort $script:lastQmpPointerX `
                    $script:lastQmpPointerY ($providerX + 296) `
                    ($providerY + 10) 'clipboard-example-exposed-focus'
                Send-QmpCoordinateClick $qmpPort $script:lastQmpPointerX `
                    $script:lastQmpPointerY $clickX $clickY `
                    'clipboard-example-centered-source'
                $clipboardProviderClickAttemptCount++
                $clipboardProviderClickInjected = $true
                Write-Output "QMP raised Clipboard Example through its exposed client area and requested a selection at ($clickX,$clickY), attempt $clipboardProviderClickAttemptCount."
            }
            if ($WelcomeResizeOnly -and -not $welcomeResizeInjected -and
                $text.Contains('Wayland welcome: separate client connected')) {
                Send-QmpWelcomeResize $qmpPort
                $welcomeResizeInjected = $true
            }
            if ($WindowMenuOnly -and -not $windowMenuInjected -and
                $text.Contains('Wayland welcome: separate client connected')) {
                Send-QmpWelcomeWindowMenuAction $qmpPort
                $windowMenuInjected = $true
            }
            if ($KeyboardMoveOnly -and -not $keyboardMoveInjected -and
                $text.Contains('Wayland Dock windows ready: count=2')) {
                Send-QmpKeyboardMoveSmoke $qmpPort
                $keyboardMoveInjected = $true
            }
            if ($RequireDpdkEal -and
                ($text.Contains('DPDK EAL init failed:') -or
                 $text.Contains('DPDK runtime directory creation failed:') -or
                 ($text.Contains('USER FAULT invalid opcode') -and
                  $text.Contains('after linux-dpdk-eal')))) {
                $dpdkEalFailed = $true
                break
            }
            if ($RequireCherryUsbPosix -and
                ($text.Contains('CherryUSB POSIX OSAL smoke failed:') -or
                 $text.Contains('CherryUSB POSIX waiter did not start:'))) {
                break
            }
            if ($CherryUsbHid -and
                ($text.Contains('CherryUSB service exit detail =') -or
                 $text.Contains('boot launch failed for cherryusb-host'))) {
                throw "CherryUSB EHCI host failed to start; inspect $log"
            }
            if ($text.Contains('USER FAULT general protection') -and
                $text.Contains('after driver-portio-deny-selftest') -and
                $text.Contains('rip=400006') -and
                $text.Contains('driver isolation unauthorized port-I/O group teardown PASS')) {
                $portIoSandboxPassed = $true
            }
        if (-not $PointerSpeedOnly -and -not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $pointerInjected -and
                $text.Contains('Wayland pointer smoke ready') -and
                (-not $VirtioInput -or $text.Contains('virtio-input: pointer ready'))) {
                Send-QmpPointerSmoke $qmpPort
                $pointerInjected = $true
            }
            if (-not $PointerSpeedOnly -and -not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $pointerAxisInjected -and
                $text.Contains('Wayland pointer axis wheel smoke ready') -and
                (-not $VirtioInput -or $text.Contains('virtio-input: pointer ready'))) {
                Send-QmpWheelSmoke $qmpPort
                $pointerAxisInjected = $true
            }
            if (-not $PointerSpeedOnly -and -not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $VirtioInput -and -not $pointerExplorerInjected -and
                $text.Contains('Wayland Explorer pointer smoke ready')) {
                Send-QmpExplorerSmoke $qmpPort
                $pointerExplorerInjected = $true
            }
            if (-not $PointerSpeedOnly -and -not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $clipboardSourceInjected) {
                $clipboardSourceReady = [regex]::Match($text,
                    'Wayland clipboard serial source ready dx=(-?\d+) dy=(-?\d+)')
                if ($clipboardSourceReady.Success) {
                    Send-QmpClipboardSourceFocus $qmpPort `
                        ([int]$clipboardSourceReady.Groups[1].Value) `
                        ([int]$clipboardSourceReady.Groups[2].Value)
                    $clipboardSourceInjected = $true
                }
            }
            if (-not $PointerSpeedOnly -and -not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $clipboardFocusInjected) {
                $clipboardReady = [regex]::Match($text,
                    'Wayland clipboard consumer focus smoke ready dx=(-?\d+) dy=(-?\d+)')
                if ($clipboardReady.Success) {
                    Send-QmpRelativeMove $qmpPort `
                        ([int]$clipboardReady.Groups[1].Value) `
                        ([int]$clipboardReady.Groups[2].Value) 'clipboard-consumer'
                    $clipboardFocusInjected = $true
                }
            }
            if ($clipboardFocusInjected -and -not $clipboardFocusClickInjected -and
                $text.Contains('Wayland clipboard receiver pointer arrived')) {
                Send-QmpClipboardFocusClick $qmpPort
                $clipboardFocusClickInjected = $true
            }
            if (-not $PointerSpeedOnly -and -not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $clipboardRestoreInjected) {
                $clipboardRestore = [regex]::Match($text,
                    'Wayland clipboard source focus restore ready dx=(-?\d+) dy=(-?\d+)')
                if ($clipboardRestore.Success) {
                    Send-QmpClipboardRestore $qmpPort `
                        ([int]$clipboardRestore.Groups[1].Value) `
                        ([int]$clipboardRestore.Groups[2].Value)
                    $clipboardRestoreInjected = $true
                }
            }
            if (-not $PointerSpeedOnly -and -not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $primarySelectionMoveInjected) {
                $primaryFocus = [regex]::Match($text,
                    'Wayland primary-selection pointer ready dx=(-?\d+) dy=(-?\d+)')
                if ($primaryFocus.Success) {
                    Send-QmpRelativeMove $qmpPort `
                        ([int]$primaryFocus.Groups[1].Value) `
                        ([int]$primaryFocus.Groups[2].Value) `
                        'primary-selection-receiver'
                    $primarySelectionMoveInjected = $true
                    Write-Output 'QMP moved to the primary-selection receiver.'
                }
            }
            if (-not $PointerSpeedOnly -and -not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and
                $primarySelectionMoveInjected -and -not $primarySelectionFocusInjected -and
                $text.Contains('Wayland primary-selection click ready')) {
                Send-QmpLeftClick $qmpPort 'primary-selection-receiver'
                $primarySelectionFocusInjected = $true
                Write-Output 'QMP clicked the pointer-focused primary-selection receiver.'
            }
            if (-not $PointerSpeedOnly -and -not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $primarySelectionRestoreMoveInjected) {
                $primaryRestore = [regex]::Match($text,
                    'Wayland primary-selection restore pointer ready dx=(-?\d+) dy=(-?\d+)')
                if ($primaryRestore.Success) {
                    Send-QmpRelativeMove $qmpPort `
                        ([int]$primaryRestore.Groups[1].Value) `
                        ([int]$primaryRestore.Groups[2].Value) `
                        'primary-selection-source-restore'
                    $primarySelectionRestoreMoveInjected = $true
                    Write-Output 'QMP moved the pointer back to the primary-selection source.'
                }
            }
            if (-not $PointerSpeedOnly -and -not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and
                $primarySelectionRestoreMoveInjected -and -not $primarySelectionRestoreInjected -and
                $text.Contains('Wayland primary-selection restore click ready')) {
                Send-QmpLeftClick $qmpPort 'primary-selection-source-restore'
                $primarySelectionRestoreInjected = $true
                Write-Output 'QMP restored keyboard focus to the primary-selection source.'
            }
            if (-not $PointerSpeedOnly -and -not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $dragDropInjected -and
                $text -match 'Wayland DnD QMP ready start_dx=(-?\d+) start_dy=(-?\d+) target_dx=(-?\d+) target_dy=(-?\d+)') {
                Send-QmpDragDropSmoke $qmpPort ([int]$Matches[1]) ([int]$Matches[2]) ([int]$Matches[3]) ([int]$Matches[4]) $log
                $dragDropInjected = $true
            }
            if (-not $PointerSpeedOnly -and -not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $moveInjected -and
                $text.Contains('Wayland interactive move smoke ready')) {
                Send-QmpMoveSmoke $qmpPort
                $moveInjected = $true
            }
            if (-not $PointerSpeedOnly -and -not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $resizeInjected -and
                $text.Contains('Wayland interactive resize smoke ready')) {
                Send-QmpResizeSmoke $qmpPort
                $resizeInjected = $true
            }
            if (-not $PointerSpeedOnly -and -not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $subsurfacePointerInjected -and
                $text -match 'Wayland subsurface pointer smoke ready pointer_x=(-?\d+) pointer_y=(-?\d+) target_x=(-?\d+) target_y=(-?\d+)') {
                Send-QmpSubsurfacePointerSmoke $qmpPort `
                    ([int]$Matches[1]) ([int]$Matches[2]) `
                    ([int]$Matches[3]) ([int]$Matches[4])
                $subsurfacePointerInjected = $true
            }
            if (-not $PointerSpeedOnly -and -not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $decorationCloseInjected -and
                $text -match 'Wayland decoration close QMP ready pointer_x=(-?\d+) pointer_y=(-?\d+) target_x=(-?\d+) target_y=(-?\d+)') {
                Send-QmpDecorationCloseSmoke $qmpPort `
                    ([int]$Matches[1]) ([int]$Matches[2]) `
                    ([int]$Matches[3]) ([int]$Matches[4])
                $decorationCloseInjected = $true
            }
            if ($text.Contains('Wayland decoration close button delivered xdg_toplevel.close PASS')) {
                $decorationClosePassed = $true
            }
            if (-not $PointerSpeedOnly -and -not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and
                -not $popupPressInjected -and
                $text.Contains('Wayland popup input serial ready')) {
                Send-QmpLeftButtonDown $qmpPort 'wayland-popup-grab-serial'
                $popupPressInjected = $true
                Write-Output 'QMP held a fresh pointer press for the popup grab request.'
            }
            if (-not $PointerSpeedOnly -and -not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and
                -not $popupDismissInjected -and
                $text.Contains('Wayland popup grab ready')) {
                if ($popupPressInjected) {
                    Send-QmpLeftButtonUp $qmpPort 'wayland-popup-grab-serial'
                    Start-Sleep -Milliseconds 120
                }
                Send-QmpPopupDismiss $qmpPort
                $popupDismissInjected = $true
            }
            if (-not $PointerSpeedOnly -and -not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $keyboardInjected -and
                $text.Contains('Wayland keyboard smoke ready')) {
                Send-QmpKeyboardSmoke $qmpPort
                $keyboardInjected = $true
            }
            if (($AppLaunchOnly -or $TextInputOnly) -and $desktopInputWelcomeClickInjected -and
                -not $desktopInputComposeInjected -and
                $text.Contains('Welcome text-input v3 focus entered') -and
                $text.Contains('Wayland input method service activated')) {
                Start-Sleep -Milliseconds 200
                Send-QmpKeyTap $qmpPort 'compose' 'desktop-text-compose-start'
                $desktopInputComposeInjected = $true
                Write-Output 'QMP injected Compose into the focused Welcome text field.'
            }
            if (($AppLaunchOnly -or $TextInputOnly) -and $desktopInputComposeInjected -and
                -not $desktopInputApostropheInjected -and
                $text.Contains('Wayland input-method popup cursor-anchored render PASS')) {
                $desktopInputPopupRendered = $true
                Send-QmpKeyTap $qmpPort 'apostrophe' 'desktop-text-compose-acute'
                $desktopInputApostropheInjected = $true
            }
            if (($AppLaunchOnly -or $TextInputOnly) -and $desktopInputApostropheInjected -and
                -not $desktopInputEInjected -and
                $text.Contains('Welcome text-input Compose first-key preedit PASS')) {
                $desktopInputPreeditPassed = $true
                Send-QmpKeyTap $qmpPort 'e' 'desktop-text-compose-e'
                $desktopInputEInjected = $true
            }
            if ($AppLaunchOnly -or $TextInputOnly) {
                $desktopInputPopupRendered = $desktopInputPopupRendered -or
                    $text.Contains('Wayland input-method popup cursor-anchored render PASS')
                $desktopInputPreeditPassed = $desktopInputPreeditPassed -or
                    $text.Contains('Welcome text-input Compose first-key preedit PASS')
                $desktopInputCommitPassed = $text.Contains(
                    'Welcome text-input committed UTF-8 acute-e PASS')
                $desktopInputPopupHidden = $text.Contains(
                    'Wayland input-method popup hide after commit PASS')
                $desktopInputPassed = $desktopInputComposeInjected -and
                    $desktopInputApostropheInjected -and $desktopInputEInjected -and
                    $desktopInputPopupRendered -and $desktopInputPreeditPassed -and
                    $desktopInputCommitPassed -and $desktopInputPopupHidden
            }
            if (-not $PointerSpeedOnly -and -not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and
                -not $composeInjected -and
                $text.Contains('Wayland Compose text-input smoke ready')) {
                Send-QmpComposeSmoke $qmpPort
                $composeInjected = $true
            }
            if (-not $PointerSpeedOnly -and -not $MesaOnly -and -not $SdlOnly -and -not $CherryUsbOnly -and -not $keyboardLockInjected -and
                $text.Contains('Wayland keyboard lock/keypad smoke ready')) {
                Send-QmpKeyboardLockSmoke $qmpPort
                $keyboardLockInjected = $true
            }
            if ($text.Contains('Wayland compositor/client PASS:') -and
                $text.Contains('Wayland xdg_wm_base ping/pong and unresponsive timeout PASS') -and
                $text.Contains('Wayland xdg v7 constrained edges + suspended PASS') -and
                $text.Contains('Wayland xdg v5 version-gated states PASS') -and
                $text.Contains('Wayland xdg v6 version-gated states PASS') -and
                $text.Contains('Wayland wl_data_device clipboard selection/SCM_RIGHTS transfer/clear PASS') -and
                $text.Contains('Wayland primary selection serial authorization/SCM_RIGHTS transfer/clear PASS') -and
                $text.Contains('Wayland wl_data_device drag-and-drop COPY receive/finish PASS') -and
                $text.Contains('Wayland xdg_activation app_id mismatch rejection PASS') -and
                $text.Contains('Wayland xdg_activation delayed map and focus transfer PASS') -and
                $text.Contains('Wayland xdg_activation single-use token replay rejection PASS') -and
                $text.Contains('Wayland multi-surface composition/removal and opaque-region commit/blend PASS') -and
                $text.Contains('Wayland wp_viewporter crop/scale/commit PASS') -and
                $text.Contains('Wayland concurrent surface capacity PASS: 24 surfaces') -and
                $text.Contains('Wayland subsurface sync/stack/position PASS') -and
                $text.Contains('Wayland subsurface-derived geometry/hit-test/origin PASS') -and
                $text.Contains('Wayland multi-frame callback order/commit PASS') -and
                $text.Contains('Wayland surface transforms/scales/offsets/output membership PASS') -and
                $text.Contains('Wayland xdg window geometry commit/origin PASS') -and
                $text.Contains('Wayland xdg-decoration negotiation/render/hit-test/commit-destroy PASS') -and
                $text.Contains('Wayland touch decoration close release/cancel PASS') -and
                $text.Contains('Wayland touch decoration move/resize configure PASS') -and
                $text.Contains('Wayland touch Dock launcher/workspace shell PASS') -and
                $text.Contains('Wayland touch Dock launcher row select PASS') -and
                $text.Contains('Wayland touch window-menu maximize/restore PASS') -and
                $text.Contains('Wayland xdg parent grouping/stacking/unmap/destroy PASS') -and
                $text.Contains('Wayland xdg_wm_dialog modal focus/pointer/unset/destroy PASS') -and
                $text.Contains('Wayland xdg_foreign_v2 handle/revoke/cross-client/destroy PASS') -and
                $text.Contains('Wayland ext_data_control_v1 unregistered-client global filter PASS') -and
                $text.Contains('Wayland wp_cursor_shape_v1 runtime acceptance PASS') -and
                $text.Contains('Wayland wl_data_device_manager per-client source/device quota and slot-reuse PASS') -and
                $text.Contains('Wayland wp_fractional_scale_v1 preferred_scale=120/lifecycle PASS') -and
                $text.Contains('Wayland xdg minimized hide/focus/Alt+Tab-cycle restore PASS') -and
                $text.Contains('Wayland pointer constraints lock/unlock hint warp/no-relative-motion PASS') -and
                $decorationClosePassed -and
                $text.Contains('Wayland subsurface pointer focus PASS') -and
                $text.Contains('Wayland pointer cursor role/serial/render/hide PASS') -and
                $text.Contains('Wayland pointer enter and button delivery PASS') -and
                $text.Contains('Wayland legacy v5 axis_discrete order PASS') -and
                $text.Contains('Wayland pointer axis wheel/value120/frame PASS') -and
                $text.Contains('Wayland legacy v5 Explorer buttons/horizontal discrete PASS') -and
                $text.Contains('Wayland Explorer side buttons and horizontal wheel PASS') -and
                $text.Contains('Wayland input region hit-test PASS') -and
                $text.Contains('Wayland popup grab/outside-click dismissal PASS') -and
                $text.Contains('Wayland xdg_toplevel interactive move PASS') -and
                $text.Contains('Wayland xdg_toplevel interactive resize PASS') -and
                $text.Contains('Wayland late keyboard resource focus resync PASS') -and
                $text.Contains('Wayland XKB keymap, focus, key press/release PASS') -and
                $text.Contains('Wayland text-input v3 keyboard commit_string/done PASS') -and
                $text.Contains('Wayland text-input v3 Compose acute-e and preedit lifecycle PASS')) {
                if (-not $keyboardLockInjected -or
                    -not $text.Contains('Wayland XKB lock modifiers and Num Lock/Shift keypad text PASS')) {
                    throw 'Wayland Num Lock/Scroll Lock keypad input acceptance did not pass.'
                }
                $waylandPassed = $true
            }
            if ($DockOnly -and $text.Contains('Wayland dock activation handled')) {
                $dockClickPassed = $true
            }
            if (($DockOnly -or $AltF4Only) -and $dockTargetIndex -eq 1 -and
                $text.Contains('Wayland Dock secondary keyboard focus PASS')) {
                $dockFocusPassed = $true
            } elseif ($DockOnly -and $dockTargetIndex -eq 0 -and
                $text.Contains('Wayland Dock primary keyboard focus PASS')) {
                $dockFocusPassed = $true
            }
            if ($DockOnly -and $dockClickPassed -and $dockFocusPassed) {
                $waylandPassed = $true
            }
            if ($AltF4Only -and $dockFocusPassed -and -not $altF4Injected) {
                Send-QmpAltF4 $qmpPort
                $altF4Injected = $true
            }
            if ($AltF4Only -and
                $text.Contains('Wayland Dock secondary received close request') -and
                $text.Contains('Wayland Alt+F4 close and focus restore PASS')) {
                $altF4Passed = $true
                $waylandPassed = $true
            }
            if ($AltTabOnly -and -not $altTabInjected -and
                $text.Contains('Wayland Dock windows ready: count=2')) {
                $altTabFocusEntriesBefore = [regex]::Matches(
                    $text, 'Wayland task switcher client focus enter: role=(?:primary|secondary) count=\d+').Count
                Send-QmpAltTab $qmpPort
                Send-QmpMetaTab $qmpPort
                $altTabInjected = $true
            }
            if ($AltF10Only -and -not $altF10Injected -and
                $text.Contains('Wayland Dock windows ready: count=2')) {
                Send-QmpAltF10 $qmpPort
                $altF10Injected = $true
            }
            if ($AltF10Only -and $altF10Injected -and
                $text.Contains('Wayland welcome: window maximized') -and
                $text.Contains('Wayland welcome: resized SHM buffer to 1280x752') -and
                $text.Contains('Wayland welcome: retired SHM buffer reclaimed 320x180')) {
                $altF10MaximizePassed = $true
            }
            if ($AltF10Only -and $altF10Injected -and
                $text.Contains('Wayland welcome: window restored') -and
                $text.Contains('Wayland welcome: resized SHM buffer to 320x180') -and
                $text.Contains('Wayland welcome: retired SHM buffer reclaimed 1280x752') -and
                $altF10MaximizePassed) {
                $altF10RestorePassed = $true
                $altF10Passed = $true
                $waylandPassed = $true
            }
            if ($AltTabOnly -and $altTabInjected) {
                $cycles = [regex]::Matches(
                    $text, 'Wayland task switcher focus cycle PASS').Count
                $focusEntries = [regex]::Matches(
                    $text, 'Wayland task switcher client focus enter: role=(?:primary|secondary) count=\d+').Count
                $dismissals = [regex]::Matches(
                    $text, 'Wayland task switcher dismissed on Alt release').Count
                $metaCycles = [regex]::Matches(
                    $text, 'Wayland Meta\+Tab task switcher cycle').Count
                $metaDismissals = [regex]::Matches(
                    $text, 'Wayland task switcher dismissed on Meta release').Count
                if ($cycles -ge 4 -and
                    $focusEntries -ge $altTabFocusEntriesBefore + 4 -and
                    $dismissals -ge 1 -and
                    $metaCycles -ge 1 -and
                    $metaDismissals -ge 1) {
                    $altTabPassed = $true
                    $waylandPassed = $true
                }
            }
            if ($KeyboardMoveOnly -and $keyboardMoveInjected) {
                $moveStarts = [regex]::Matches(
                    $text, 'Wayland keyboard move mode entered x=(-?\d+) y=(-?\d+)')
                $moveCancels = [regex]::Matches(
                    $text, 'Wayland keyboard move mode cancelled x=(-?\d+) y=(-?\d+)')
                $moveCommits = [regex]::Matches(
                    $text, 'Wayland keyboard move mode committed x=(-?\d+) y=(-?\d+)')
                if ($moveStarts.Count -ge 2 -and $moveCancels.Count -ge 1 -and
                    $moveCommits.Count -ge 1) {
                    $firstX = [int]$moveStarts[0].Groups[1].Value
                    $firstY = [int]$moveStarts[0].Groups[2].Value
                    $secondX = [int]$moveStarts[1].Groups[1].Value
                    $secondY = [int]$moveStarts[1].Groups[2].Value
                    $cancelX = [int]$moveCancels[0].Groups[1].Value
                    $cancelY = [int]$moveCancels[0].Groups[2].Value
                    $commitX = [int]$moveCommits[0].Groups[1].Value
                    $commitY = [int]$moveCommits[0].Groups[2].Value
                    $keyboardMoveCancelPassed = $firstX -eq $cancelX -and
                        $firstY -eq $cancelY -and $firstX -eq $secondX -and
                        $firstY -eq $secondY
                    $keyboardMoveCommitPassed = $commitX -eq $secondX -and
                        $commitY -eq ($secondY + 16)
                    if ($keyboardMoveCancelPassed -and $keyboardMoveCommitPassed) {
                        $keyboardMovePassed = $true
                        $waylandPassed = $true
                    }
                }
            }
            if ($AppLaunchOnly -and $text.Contains('Wayland Dock launched org.os.example.hello')) {
                $dockLauncherPassed = $true
            }
            if ($AppLaunchOnly -and $dockLauncherPassed -and
                -not $dockLauncherKeyboardInjected) {
                Send-QmpDockLauncherKeyboardSmoke $qmpPort
                $dockLauncherKeyboardInjected = $true
            }
            if ($AppLaunchOnly -and
                $text.Contains('Wayland Dock keyboard activation handled')) {
                $dockLauncherKeyboardPassed = $true
            }
            if ($AppLaunchOnly -and $dockLauncherKeyboardPassed -and
                -not $dockLauncherEscapeInjected) {
                Send-QmpDockLauncherEscapeSmoke $qmpPort
                $dockLauncherEscapeInjected = $true
            }
            if ($AppLaunchOnly -and
                $text.Contains('Wayland Dock keyboard dismissal handled')) {
                $dockLauncherEscapePassed = $true
            }
            if ($AppLaunchOnly -and $dockLauncherEscapePassed -and
                -not $workspaceInjected -and
                $text.Contains('Settings Desktop: selected window') -and
                $text -match 'Wayland compositor service ready at /os-wayland-0 width=(\d+) height=(\d+)') {
                $screenWidth = [int]$Matches[1]
                $screenHeight = [int]$Matches[2]
                $settingsBounds = [regex]::Match($text,
                    'Desktop Session: auto-activated instance \d+ window \d+ \(System Settings\) bounds x=(-?\d+) y=(-?\d+) width=(\d+) height=(\d+)')
                if (-not $settingsBounds.Success) {
                    continue
                }
                $settingsX = [int]$settingsBounds.Groups[1].Value
                $settingsY = [int]$settingsBounds.Groups[2].Value
                $position = Get-QmpLauncherItemPosition $screenWidth $screenHeight $appCatalogCount 1
                $pointerX = $position.X; $pointerY = $position.Y
                Send-QmpWorkspaceControlSmoke $qmpPort $pointerX `
                    $pointerY $settingsX $settingsY $log
                $workspaceInjected = $true
            }
            if ($AppLaunchOnly -and $workspaceInjected) {
                $movedWindow = [regex]::Match(
                    $text, 'Desktop Session: moved window (\d+) from workspace 1 to 2')
                if ($movedWindow.Success) {
                    $movedWindowId = $movedWindow.Groups[1].Value
                    foreach ($selection in [regex]::Matches(
                        $text, 'Settings Desktop: selected window (\d+) workspace 2')) {
                        if ($selection.Groups[1].Value -eq $movedWindowId) {
                            $workspacePassed = $true
                            break
                        }
                    }
                }
            }
            if ($AppLaunchOnly -and $workspaceInjected -and
                $settingsCrossClientPassed -and
                -not $settingsClipboardTestInjected) {
                if ($text -match 'Desktop Session: auto-activated instance \d+ window \d+ \(System Settings\) bounds x=(-?\d+) y=(-?\d+) width=(\d+) height=(\d+)') {
                    $settingsX = [int]$Matches[1]
                    $settingsY = [int]$Matches[2]
                    Send-QmpSettingsClipboardTest $qmpPort `
                        $settingsX $settingsY $log
                    $settingsClipboardTestInjected = $true
                }
            }
            if ($AppLaunchOnly -and $workspacePassed -and
                $settingsClipboardPassed -and
                -not $clipboardDockLaunchInjected -and
                $script:lastQmpPointerX -ge 0 -and
                $text -match 'Wayland compositor service ready at /os-wayland-0 width=(\d+) height=(\d+)') {
                $clipboardDockLaunchCountBefore = [regex]::Matches(
                    $text, 'Wayland Dock launched org.os.example.clipboard instance (\d+)').Count
                $clipboardDockWithheldCountBefore = [regex]::Matches(
                    $text, 'Clipboard Example: privileged clipboard-control global withheld PASS').Count
                Send-QmpDockLauncherSmoke $qmpPort $script:lastQmpPointerX `
                    $script:lastQmpPointerY ([int]$Matches[1]) `
                    ([int]$Matches[2]) 3
                $clipboardDockLaunchInjected = $true
            }
            if ($AppLaunchOnly -and $clipboardDockLaunchInjected) {
                $dockClipboardLaunches = [regex]::Matches(
                    $text, 'Wayland Dock launched org.os.example.clipboard instance (\d+)')
                $dockClipboardWithheldCount = [regex]::Matches(
                    $text, 'Clipboard Example: privileged clipboard-control global withheld PASS').Count
                if ($dockClipboardLaunches.Count -gt $clipboardDockLaunchCountBefore) {
                    $instanceId = $dockClipboardLaunches[
                        $dockClipboardLaunches.Count - 1].Groups[1].Value
                    $activationPattern = "Desktop Session: auto-activated instance $instanceId window \d+ \(Clipboard Example\)"
                    $clipboardDockActivationPassed =
                        [regex]::IsMatch($text, $activationPattern) -and
                        $dockClipboardWithheldCount -gt $clipboardDockWithheldCountBefore
                }
            }
            if ($AppLaunchOnly -and $clipboardDockActivationPassed -and
                -not $forceQuitInjected) {
                $dockClipboardLaunches = [regex]::Matches(
                    $text, 'Wayland Dock launched org.os.example.clipboard instance (\d+)')
                if ($dockClipboardLaunches.Count -gt $clipboardDockLaunchCountBefore) {
                    $forceQuitInstanceId = $dockClipboardLaunches[
                        $dockClipboardLaunches.Count - 1].Groups[1].Value
                    Send-QmpWelcomeWindowMenuAction $qmpPort 3
                    $forceQuitInjected = $true
                }
            }
            if ($forceQuitInjected -and $forceQuitInstanceId) {
                $forceQuitAccepted = $text.Contains(
                    "Wayland OS force-quit accepted for app instance $forceQuitInstanceId")
                $forceQuitClientMatch = [regex]::Match(
                    $text, ("Wayland OS force-quit disconnected (\d+) client\(s\) for app instance {0}" -f
                        [regex]::Escape($forceQuitInstanceId)))
                if ($forceQuitClientMatch.Success) {
                    $forceQuitDisconnectedClientCount =
                        [uint32]$forceQuitClientMatch.Groups[1].Value
                }
                $forceQuitClientDisconnected =
                    $forceQuitDisconnectedClientCount -ge 2
                $forceQuitSurfaceReclaimed = $text.Contains(
                    "Wayland app window surface resource reclaimed instance=$forceQuitInstanceId")
                $forceQuitPassed = $forceQuitAccepted -and
                    $forceQuitClientDisconnected -and $forceQuitSurfaceReclaimed
            }
            if ($PointerSpeedOnly -and -not $settingsPointerSpeedInjected -and
                $script:lastQmpPointerX -ge 0) {
                $settingsBounds = [regex]::Match($text,
                    'Wayland pointer settings window mapped: x=(-?\d+) y=(-?\d+)')
                if ($settingsBounds.Success -and
                    $text.Contains('Welcome: Settings input smoke launch rc=0') -and
                    $text.Contains('Wayland Dock windows ready: count=2 ')) {
                    Send-QmpPointerSpeedSmoke $qmpPort `
                        ([int]$settingsBounds.Groups[1].Value) `
                        ([int]$settingsBounds.Groups[2].Value) `
                        $log
                    $settingsPointerSpeedInjected = $true
                }
            }
            if ($AppLaunchOnly -and
                $text.Contains("Welcome: desktop catalog returned $appCatalogCount entries") -and
                $text.Contains('Welcome: application launch smoke PASS') -and
                $text.Contains('Wayland ext_data_control_v1 Settings catalog capability bind/source/device/selection lifecycle PASS') -and
                $text.Contains('Clipboard Example: privileged clipboard-control global withheld PASS') -and
                $text.Contains('app-manager: launched org.os.system.welcome instance') -and
                $text.Contains('app-manager: launched org.os.example.hello instance') -and
                $text.Contains('app-manager: launched org.os.example.clipboard instance') -and
                $desktopInputPassed -and
                ($text -match 'Desktop Session: auto-activated instance \d+ window \d+ \(System Settings\)') -and
                $dockLauncherPassed -and $dockLauncherKeyboardPassed -and
                $dockLauncherEscapePassed) {
                $appLaunchPassed = $true
                $waylandPassed = $true
            }
            if ($WelcomeResizeOnly -and
                $text.Contains('Wayland welcome: resized SHM buffer to 336x180') -and
                $text.Contains('Wayland welcome: retired SHM buffer reclaimed 320x180')) {
                $welcomeResizePassed = $true
            }
            if ($WindowMenuOnly -and
                $text.Contains('Wayland welcome: window maximized')) {
                $windowMenuMaximizePassed = $true
            }
            if ($WindowMenuOnly -and $windowMenuMaximizePassed -and
                -not $windowMenuRestoreInjected) {
                Send-QmpWelcomeWindowMenuAction $qmpPort
                $windowMenuRestoreInjected = $true
            }
            if ($WindowMenuOnly -and $windowMenuRestoreInjected -and
                $text.Contains('Wayland welcome: window restored') -and
                $text.Contains('Wayland welcome: resized SHM buffer to 1280x752') -and
                $text.Contains('Wayland welcome: resized SHM buffer to 320x180') -and
                [regex]::Matches($text,
                    'Wayland OS window actions menu opened').Count -ge 2) {
                if (-not $windowMenuMinimizeInjected) {
                    Send-QmpWelcomeWindowMenuAction $qmpPort 1
                    $windowMenuMinimizeInjected = $true
                }
            }
            if ($WindowMenuOnly -and $windowMenuMinimizeInjected -and
                $text.Contains('Wayland OS window actions menu minimized window') -and
                -not $windowMenuDockRestoreInjected -and
                $text -match 'Wayland compositor service ready at /os-wayland-0 width=(\d+) height=(\d+) pointer_x=(-?\d+) pointer_y=(-?\d+)') {
                Send-QmpMinimizedDockRestore $qmpPort ([int]$Matches[3]) `
                    ([int]$Matches[4]) ([int]$Matches[1]) ([int]$Matches[2])
                $windowMenuDockRestoreInjected = $true
            }
            if ($WindowMenuOnly -and $windowMenuDockRestoreInjected -and
                $text.Contains('Wayland Dock restored minimized window and focus')) {
                $windowMenuDockRestorePassed = $true
            }
            if ($WindowMenuOnly -and $windowMenuDockRestorePassed -and
                $text.Contains('Wayland welcome: window restored') -and
                $text.Contains('Wayland welcome: resized SHM buffer to 1280x752') -and
                $text.Contains('Wayland welcome: resized SHM buffer to 320x180') -and
                [regex]::Matches($text,
                    'Wayland OS window actions menu opened').Count -ge 3) {
                $windowMenuPassed = $true
            }
            if ($MesaVirglSmoke) {
                if ($text.Contains('Mesa EGL') -and
                    $text.Contains('virgl rendered and presented')) {
                    $mesaPassed = $true
                }
            } elseif ($text.Contains('Mesa EGL 1.5 softpipe rendered and presented') -or
                      ($text.Contains('Mesa EGL') -and
                       $text.Contains('virgl rendered and presented'))) {
                $mesaPassed = $true
            }
            if ($text.Contains('SDL3 framebuffer drawing and presentation PASS')) {
                $sdlPassed = $true
            }
            if ($text.Contains('DPDK EAL init/lcore/worker/cleanup PASS')) {
                $dpdkEalPassed = $true
            }
            if ($text.Contains('CherryUSB POSIX OSAL thread/semaphore/mutex/mq/timer PASS')) {
                $cherryUsbPosixPassed = $true
            }
            if ($CherryUsbHid -and -not $cherryUsbInputInjected -and
                $text.Contains('CherryUSB OSAL child started') -and
                $text.Contains('CherryUSB EHCI service started') -and
                $text.Contains('CherryUSB HID keyboard interface ready') -and
                $text.Contains('CherryUSB HID mouse interface ready')) {
                # The USB keyboard is routed to the video0 console, so the
                # device field is what selects it instead of the PS/2 keyboard.
                Send-QmpEvents $qmpPort @(
                    @{ type = 'key'; data = @{ down = $true; key = @{ type = 'qcode'; data = 'a' } } }
                ) 'cherry-usb-key-down' 'video0'
                Start-Sleep -Milliseconds 2200
                Send-QmpEvents $qmpPort @(
                    @{ type = 'key'; data = @{ down = $false; key = @{ type = 'qcode'; data = 'a' } } }
                ) 'cherry-usb-key-up' 'video0'
                $cherryUsbInputInjected = $true
            }
            if ($CherryUsbHid -and -not $cherryUsbMouseInjected -and
                $text.Contains('CherryUSB HID mouse interface ready') -and
                $text.Contains('Wayland x86_64 USB mouse smoke ready')) {
                Send-QmpUsbHidMouseSmoke $qmpPort
                $cherryUsbMouseInjected = $true
            }
            if ($CherryUsbHid -and $cherryUsbInputInjected -and
                $cherryUsbMouseInjected -and
                $text.Contains('CherryUSB HID keyboard input event delivered') -and
                $text.Contains('CherryUSB HID mouse input event delivered') -and
                $text.Contains('Wayland x86_64 USB mouse enter/motion/click PASS') -and
                $text.Contains('Wayland x86_64 USB mouse 5-button/vertical-wheel PASS')) {
                $cherryUsbHidPassed = $true
            }
            if ($VirtioInput -and
                $text.Contains('virtio-input: pointer ready') -and
                $text.Contains('virtio-input: pointer motion delivered') -and
                $text.Contains('virtio-input: pointer button delivered') -and
                $text.Contains('virtio-input: pointer wheel delivered') -and
                $text.Contains('Wayland pointer axis wheel/value120/frame PASS')) {
                $virtioInputPassed = $true
            }
            $profilePassed = if ($VirtioGpu) {
                $virtioGpuInitPassed -and
                    ($MesaOnly -or ($virtioGpuProviderPassed -and
                     $virtioGpuPresentPassed)) -and
                    $virtioGpuHotplugPassed
            } elseif ($WelcomeResizeOnly) {
                $welcomeResizePassed
            } elseif ($WindowMenuOnly) {
                $windowMenuPassed
            } elseif ($KeyboardMoveOnly) {
                $keyboardMovePassed
            } elseif ($AltF10Only) {
                $altF10Passed
            } elseif ($AppLaunchOnly) {
                $appLaunchPassed -and $workspacePassed -and
                    $settingsClipboardPassed -and $settingsKeyboardLayoutPassed -and
                    $clipboardDockActivationPassed -and
                    $forceQuitInjected -and $forceQuitPassed
            } elseif ($TextInputOnly) {
                $desktopInputPassed
            } elseif ($PointerSpeedOnly) {
                $settingsPointerSpeedInjected -and $settingsPointerSpeedPassed
            } elseif ($VirtioInput) {
                $virtioInputPassed
            } else {
                $MesaOnly -or $SdlOnly -or $CherryUsbOnly -or $waylandPassed
            }
            if ($profilePassed -and $portIoSandboxPassed -and $smpProgressPassed -and
                 (-not $VirtioGpu -or ($virtioGpuInitPassed -and
                    ($MesaOnly -or ($virtioGpuProviderPassed -and
                     $virtioGpuPresentPassed)))) -and
                 (-not $VirtioGpu3D -or $MesaVirglSmoke -or
                    ($virtioGpu3DPassed -and $virtioGpu3DCleanupPassed)) -and
                 (-not $VirtioGpuDrmSmoke -or $drmSmokePassed) -and
                 (-not $SdlOnly -or $sdlPassed) -and
                 (-not $RequireMesa -or $mesaPassed) -and
                 (-not $RequireDpdkEal -or $dpdkEalPassed) -and
                 (-not $RequireCherryUsbPosix -or $cherryUsbPosixPassed) -and
                 (-not $VirtioInput -or $virtioInputPassed) -and
                 (-not $CherryUsbHid -or $cherryUsbHidPassed)) { break }
            if ($VirtioGpuDrmSmoke -and
                $text.Contains('DRM virtgpu smoke: FAIL')) { break }
            if ($VirtioGpu3D -and
                $text.Contains('virtio-gpu 3D client: FAIL')) { break }
            if ($text.Contains('Wayland compositor/client FAIL') -or
                $text.Contains('Wayland pointer constraint hint smoke failed') -or
                $text.Contains('Wayland locked-pointer hint warp failed:') -or
                $text.Contains('Wayland pointer axis wheel delivery failed:') -or
                $text.Contains('Wayland Explorer side-button/horizontal-wheel delivery failed:') -or
                $text.Contains('Wayland wp_viewporter crop/scale failed:') -or
                $text.Contains('Wayland wp_viewporter crop/scale cleanup failed:') -or
                $text.Contains('Wayland subsurface synchronization/stacking failed') -or
                $text.Contains('Wayland subsurface-derived geometry/hit-test failed:') -or
                $text.Contains('Wayland subsurface implicit geometry teardown failed:') -or
                $text.Contains('Wayland xdg window geometry') -and $text.Contains('failed:') -or
                $text.Contains('Wayland xdg parent smoke failed:') -or
                $text.Contains('Wayland xdg parent grouping/stacking failed:') -or
                $text.Contains('Wayland xdg parent unmap reparent failed:') -or
                $text.Contains('Wayland xdg parent destroy reparent failed:') -or
            $text.Contains('Wayland xdg dialog smoke failed:') -or
            $text.Contains('Wayland xdg dialog modal activation failed:') -or
            $text.Contains('Wayland xdg foreign cross-client parent attach failed:') -or
            $text.Contains('Wayland xdg foreign export revocation failed:') -or
            $text.Contains('Wayland xdg foreign exported-surface teardown failed:') -or
            $text.Contains('Wayland xdg foreign smoke failed:') -or
                $text.Contains('Wayland cursor shape smoke failed:') -or
                $text.Contains('Wayland data quota smoke failed:') -or
                $text.Contains('Wayland fractional scale smoke failed:') -or
                $text.Contains('Wayland xdg minimize precondition failed:') -or
                $text.Contains('Wayland xdg minimize hide/focus transfer failed:') -or
                $text.Contains('Wayland xdg minimize task-switcher restore failed:') -or
                $text.Contains('Wayland xdg minimized smoke failed:') -or
                $text.Contains('Wayland xdg-decoration smoke failed:') -or
                $text.Contains('Wayland xdg decoration rendering/hit-test failed:') -or
                $text.Contains('Wayland xdg decoration destroy applied before surface commit:') -or
                $text.Contains('Wayland decoration close button did not deliver xdg_toplevel.close') -or
                $text.Contains('Wayland subsurface pointer focus failed:') -or
                $text.Contains('Wayland synchronized subsurface commit escaped parent:') -or
                $text.Contains('Wayland synchronized subsurface apply failed:') -or
                $text.Contains('Wayland subsurface place_below failed:') -or
                $text.Contains('Wayland subsurface place_above/position failed:') -or
                $text.Contains('Wayland pointer cursor presentation failed:') -or
                $text.Contains('Wayland pointer cursor hide failed:') -or
                $text.Contains('Wayland pointer event delivery failed') -or
                $text.Contains('Wayland xdg_toplevel interactive move failed:') -or
                $text.Contains('Wayland xdg_toplevel interactive resize configure failed:') -or
                $text.Contains('Wayland resized SHM buffer allocation failed:') -or
                $text.Contains('Wayland resized surface commit failed:') -or
                $text.Contains('Wayland resized surface acceptance failed:') -or
                $text.Contains('Wayland popup grab request failed') -or
                $text.Contains('Wayland popup outside-click dismissal timed out') -or
                $text.Contains('Wayland drag-and-drop runtime acceptance failed') -or
                $text.Contains('Wayland primary-selection debug stage') -or
                $text.Contains('Wayland primary-selection runtime acceptance failed') -or
                $text.Contains('Wayland keyboard event delivery failed') -or
                $text.Contains('Wayland late keyboard resource focus resync failed') -or
                $text.Contains('Wayland transparent overlay setup failed') -or
                $text.Contains('Wayland alpha overlay commit failed') -or
                $text.Contains('Wayland ARGB alpha blend failed') -or
                $text.Contains('Wayland opaque-region probe coordinates are outside the overlay/output') -or
                $text.Contains('Wayland opaque-region changed before surface commit') -or
                $text.Contains('Wayland opaque-region commit frame failed') -or
                $text.Contains('Wayland opaque-region composition failed') -or
                $text.Contains('Wayland opaque-region removal changed before surface commit') -or
                $text.Contains('Wayland opaque-region removal frame failed') -or
                $text.Contains('Wayland opaque-region removal did not restore alpha blending') -or
                $text.Contains('Wayland overlay removal failed') -or
                $text.Contains('Wayland xdg ping smoke client setup failed') -or
                $text.Contains('Wayland responsive xdg_wm_base disconnected during ping timeout smoke') -or
                $text.Contains('Wayland xdg_wm_base valid pong roundtrip failed') -or
                $text.Contains('Wayland xdg_wm_base ping timeout failed') -or
                $text.Contains('Wayland xdg_wm_base unresponsive timeout did not arrive') -or
                $text.Contains('Wayland registry negotiation failed') -or
                $text.Contains('Wayland clipboard selection/data transfer failed') -or
                $text.Contains('Wayland drag-and-drop runtime acceptance failed') -or
                $text.Contains('Wayland text-input key commit failed:') -or
                $text.Contains('Wayland Compose text-input failed:') -or
                $text.Contains('Wayland Num Lock/keypad smoke failed:') -or
                $text.Contains('Wayland frame acceptance failed')) { break }
        }
        if ($process.HasExited) { break }
    }
    $profilePassed = if ($VirtioGpu) {
        $virtioGpuInitPassed -and
            ($MesaOnly -or ($virtioGpuProviderPassed -and
             $virtioGpuPresentPassed)) -and
            $virtioGpuHotplugPassed
    } elseif ($WelcomeResizeOnly) {
        $welcomeResizePassed
    } elseif ($WindowMenuOnly) {
        $windowMenuPassed
    } elseif ($KeyboardMoveOnly) {
        $keyboardMovePassed
    } elseif ($AltF10Only) {
        $altF10Passed
    } elseif ($AppLaunchOnly) {
        $appLaunchPassed -and $workspacePassed -and
            $settingsClipboardPassed -and $settingsKeyboardLayoutPassed -and
            $clipboardDockActivationPassed -and
            $forceQuitInjected -and $forceQuitPassed
    } elseif ($TextInputOnly) {
        $desktopInputPassed
    } elseif ($PointerSpeedOnly) {
        $settingsPointerSpeedInjected -and $settingsPointerSpeedPassed
    } elseif ($VirtioInput) {
        $virtioInputPassed
    } elseif ($dailyLifecycleTests -gt 0) {
        $dailyLifecyclePassed
    } else {
        $MesaOnly -or $SdlOnly -or $CherryUsbOnly -or $waylandPassed
    }
    $virtioGpuPassed = -not $VirtioGpu -or ($virtioGpuInitPassed -and
        ($MesaOnly -or ($virtioGpuProviderPassed -and $virtioGpuPresentPassed)) -and
        $virtioGpuHotplugPassed -and
        (-not $VirtioGpu3D -or $MesaVirglSmoke -or
         ($virtioGpu3DPassed -and $virtioGpu3DCleanupPassed)))
    $passed = $profilePassed -and $portIoSandboxPassed -and $smpProgressPassed -and
        $virtioGpuPassed -and
        (-not $VirtioGpuDrmSmoke -or $drmSmokePassed) -and
        (-not $SdlOnly -or $sdlPassed) -and
        (-not $RequireMesa -or $mesaPassed) -and
        (-not $RequireDpdkEal -or $dpdkEalPassed) -and
        (-not $RequireCherryUsbPosix -or $cherryUsbPosixPassed) -and
        (-not $VirtioInput -or $virtioInputPassed) -and
        (-not $CherryUsbHid -or $cherryUsbHidPassed)
    # Daily lifecycle cases intentionally power off/reboot before the generic
    # Wayland/SMP progress markers can be reached.  Their own QMP case marker
    # is the acceptance authority for this profile.
    if ($dailyLifecycleTests -gt 0) { $passed = $dailyLifecyclePassed }
    if ($passed -and $PostPassSeconds -gt 0) {
        Start-Sleep -Seconds $PostPassSeconds
        $postPassText = Read-SerialLog $log
        if ($postPassText.Contains('KERNEL PANIC') -or
            $postPassText.Contains('kernel panic')) {
            $kernelFailed = $true
            $passed = $false
        }
    }
    if (-not $process.HasExited) { $process.Kill(); $process.WaitForExit() }
    $serial = Read-SerialLog $log
    Write-Output $serial
    if (-not $passed) {
        if ($CherryUsbHid -and -not $cherryUsbHidPassed) {
            throw "CherryUSB HID input acceptance failed (KeyboardInjected=$cherryUsbInputInjected, MouseInjected=$cherryUsbMouseInjected, MouseWayland=$($serial.Contains('Wayland x86_64 USB mouse 5-button/vertical-wheel PASS'))); inspect $log"
        }
        if ($VirtioGpuDrmSmoke -and -not $drmSmokePassed) {
            throw "DRM VirtGPU render-node smoke failed (SmokePassed=$drmSmokePassed); inspect $log"
        }
        if ($VirtioGpu -and -not $virtioGpuPassed) {
            throw "VirtIO-GPU QEMU acceptance failed (Initialized=$virtioGpuInitPassed, CompositorProvider=$virtioGpuProviderPassed, FirstFramePresented=$virtioGpuPresentPassed, Hotplug=$virtioGpuHotplugPassed); inspect $log"
        }
        if (($AppLaunchOnly -or $TextInputOnly) -and -not $desktopInputPassed) {
            throw "Wayland desktop input-method acceptance failed (Compose=$desktopInputComposeInjected, Popup=$desktopInputPopupRendered, Preedit=$desktopInputPreeditPassed, Commit=$desktopInputCommitPassed, Hidden=$desktopInputPopupHidden); inspect $log"
        }
        if ($TextInputOnly) {
            throw "Wayland text-input-only QEMU acceptance failed (Input=$desktopInputPassed, PortIoSandbox=$portIoSandboxPassed); inspect $log"
        }
        if ($PointerSpeedOnly) {
            throw "Wayland pointer-speed QEMU acceptance failed (Injected=$settingsPointerSpeedInjected, Changed=$settingsPointerSpeedPassed); inspect $log"
        }
        if ($AltF10Only) {
            throw "Wayland Alt+F10 maximize/restore acceptance failed (Injected=$altF10Injected, Maximize=$altF10MaximizePassed, Restore=$altF10RestorePassed); inspect $log"
        }
        if ($KeyboardMoveOnly) {
            throw "Wayland keyboard move acceptance failed (Injected=$keyboardMoveInjected, Cancel=$keyboardMoveCancelPassed, Commit=$keyboardMoveCommitPassed); inspect $log"
        }
        throw "Framebuffer QEMU acceptance failed or timed out (Wayland=$waylandPassed, WelcomeResizeInjected=$welcomeResizeInjected, WelcomeResizePassed=$welcomeResizePassed, WindowMenuInjected=$windowMenuInjected, WindowMenuMaximize=$windowMenuMaximizePassed, WindowMenuRestoreInjected=$windowMenuRestoreInjected, WindowMenuMinimizeInjected=$windowMenuMinimizeInjected, WindowMenuDockRestoreInjected=$windowMenuDockRestoreInjected, WindowMenuDockRestore=$windowMenuDockRestorePassed, WindowMenu=$windowMenuPassed, DockClickInjected=$dockClickInjected, DockClickPassed=$dockClickPassed, DockFocusPassed=$dockFocusPassed, AltF4Injected=$altF4Injected, AltF4Passed=$altF4Passed, AltTabInjected=$altTabInjected, AltTabPassed=$altTabPassed, DockTarget=$dockTargetIndex, DockLauncherClickInjected=$dockLauncherClickInjected, DockLauncherPassed=$dockLauncherPassed, DockLauncherKeyboardInjected=$dockLauncherKeyboardInjected, DockLauncherKeyboardPassed=$dockLauncherKeyboardPassed, DockLauncherEscapeInjected=$dockLauncherEscapeInjected, DockLauncherEscapePassed=$dockLauncherEscapePassed, WorkspaceInjected=$workspaceInjected, WorkspacePassed=$workspacePassed, SDL3=$sdlPassed, DPDK EAL=$dpdkEalPassed, CherryUSB POSIX=$cherryUsbPosixPassed, DPDK EAL failed=$dpdkEalFailed, PointerInjected=$pointerInjected, PointerAxisInjected=$pointerAxisInjected, PointerExplorerInjected=$pointerExplorerInjected, ClipboardSourceInjected=$clipboardSourceInjected, ClipboardFocusInjected=$clipboardFocusInjected, ClipboardRestoreInjected=$clipboardRestoreInjected, DragDropInjected=$dragDropInjected, MoveInjected=$moveInjected, ResizeInjected=$resizeInjected, SubsurfacePointerInjected=$subsurfacePointerInjected, PopupDismissInjected=$popupDismissInjected, KeyboardInjected=$keyboardInjected, PortIoSandbox=$portIoSandboxPassed, KernelFailed=$kernelFailed, Mesa=$mesaPassed, RequireMesa=$RequireMesa, RequireDpdkEal=$RequireDpdkEal, RequireCherryUsbPosix=$RequireCherryUsbPosix); inspect $log"
    }
    if ($AltF10Only) {
        if (-not $altF10Passed) {
            throw "Wayland Alt+F10 maximize/restore acceptance did not pass; inspect $log"
        }
        Write-Output "Wayland Alt+F10 maximize/restore QEMU acceptance passed; serial log: $log"
    } elseif ($KeyboardMoveOnly) {
        if (-not $keyboardMovePassed) {
            throw "Wayland keyboard window-move cancel/commit acceptance did not pass; inspect $log"
        }
        Write-Output "Wayland keyboard window-move QEMU acceptance passed; serial log: $log"
    } elseif ($WindowMenuOnly) {
        if (-not $windowMenuPassed) {
            throw "Wayland Welcome OS window menu maximize/restore did not pass; inspect $log"
        }
        Write-Output "Wayland Welcome window menu QEMU acceptance passed; serial log: $log"
    } elseif ($WelcomeResizeOnly) {
        if (-not $welcomeResizePassed) {
            throw "Wayland Welcome dynamic resize did not pass; inspect $log"
        }
        Write-Output "Wayland Welcome resize QEMU acceptance passed; serial log: $log"
    } elseif ($AltF4Only) {
        if (-not $altF4Passed) {
            throw "Wayland Alt+F4 close/focus handoff did not pass; inspect $log"
        }
        Write-Output "Wayland Alt+F4 QEMU acceptance passed; serial log: $log"
    } elseif ($AltTabOnly) {
        if (-not $altTabPassed) {
            throw "Wayland Alt+Tab/Meta+Tab focus cycling/dismissal did not pass; inspect $log"
        }
        Write-Output "Wayland Alt+Tab and Meta+Tab QEMU acceptance passed; serial log: $log"
    } elseif ($DesktopIconFreeTest -or $DesktopIconFreeResumeTest -or
              $DesktopFileDndTest -or $DesktopFileDndResumeTest) {
        if (-not $fileManagerTestPassed) { throw "Desktop free-position/file drag acceptance failed; inspect $log" }
        Write-Output "Desktop free-position and file drag QEMU acceptance passed; serial log: $log"
    } elseif ($DesktopFilesTest -or $DesktopFilesResumeTest -or $DesktopFilesRemovedTest -or
              $DesktopIconsTest -or $DesktopIconsResumeTest -or $DesktopIconsRemovedTest) {
        if (-not $fileManagerTestPassed) { throw "Desktop icon acceptance failed; inspect $log" }
        Write-Output "Desktop icon QEMU acceptance passed; serial log: $log"
    } elseif ($FileManagerShortcutTest) {
        if (-not $fileManagerTestPassed) { throw "File Manager shortcut acceptance failed; inspect $log" }
        Write-Output "File Manager shortcut (Meta+E) QEMU acceptance passed; serial log: $log"
    } elseif ($ShowDesktopTest) {
        if (-not $fileManagerTestPassed) { throw "Show Desktop acceptance failed; inspect $log" }
        Write-Output "Show Desktop (Meta+D) QEMU acceptance passed; serial log: $log"
    } elseif ($TitlebarDoubleClickTest) {
        if (-not $fileManagerTestPassed) { throw "Titlebar double-click acceptance failed; inspect $log" }
        Write-Output "Titlebar double-click QEMU acceptance passed; serial log: $log"
    } elseif ($WindowsKeyTest) {
        if (-not $fileManagerTestPassed) { throw "Windows key tap acceptance failed; inspect $log" }
        Write-Output "Windows key tap launcher QEMU acceptance passed; serial log: $log"
    } elseif ($SettingsShortcutTest) {
        if (-not $fileManagerTestPassed) { throw "Settings shortcut acceptance failed; inspect $log" }
        Write-Output "Settings shortcut (Meta+I) QEMU acceptance passed; serial log: $log"
    } elseif ($FileManagerModernTest) {
        if (-not $fileManagerModernPassed) { throw "Modern File Manager acceptance failed; inspect $log" }
        Write-Output "Modern File Manager QEMU acceptance passed; serial log: $log"
    } elseif ($WindowsStartMenuTest) {
        if (-not $windowsStartMenuPassed) { throw "Windows Start menu acceptance failed; inspect $log" }
        Write-Output "Windows-style Start menu QMP acceptance passed; serial log: $log"
    } elseif ($SettingsModernTest) {
        if (-not $settingsModernPassed) { throw "Modern Settings acceptance failed; inspect $log" }
        Write-Output "Modern Settings QEMU acceptance passed; serial log: $log"
    } elseif ($InputLanguageTest -or $InputMethodCompleteTest -or $InputMethodCompleteResumeTest) {
        if (-not $inputLanguagePassed) { throw "Input language QMP acceptance failed; inspect $log" }
        Write-Output "Input language QMP acceptance passed (43-language catalog, Settings selection, Ctrl+Alt+Space switch, Welcome commits); serial log: $log"
    } elseif ($dailyLifecycleTests -gt 0) {
        if (-not $dailyLifecyclePassed) { throw "Daily lifecycle acceptance failed; inspect $log" }
        Write-Output "Daily lifecycle QMP acceptance passed; serial log: $log"
    } elseif ($NotificationShortcutTest) {
        if (-not $fileManagerTestPassed) { throw "Notification Center shortcut acceptance failed; inspect $log" }
        Write-Output "Notification Center shortcut (Meta+A) QEMU acceptance passed; serial log: $log"
    } elseif ($FileManagerSearchTest) {
        if (-not $fileManagerTestPassed) { throw "File Manager search acceptance failed; inspect $log" }
        Write-Output "File Manager search QEMU acceptance passed; serial log: $log"
    } elseif ($FileManagerOnly) {
        if (-not $fileManagerTestPassed) { throw "File Manager acceptance failed; inspect $log" }
        Write-Output "File Manager QEMU acceptance passed; serial log: $log"
    } elseif ($DockOnly) {
        Write-Output "Wayland Dock QEMU acceptance passed; serial log: $log"
    } elseif ($AppLaunchOnly) {
        if (-not $appLaunchPassed) {
            throw "Wayland app launch smoke did not pass; inspect $log"
        }
        if (-not $desktopInputPassed) {
            throw "Wayland persistent-desktop input-method popup/preedit/commit acceptance did not pass (Compose=$desktopInputComposeInjected, Popup=$desktopInputPopupRendered, Preedit=$desktopInputPreeditPassed, Commit=$desktopInputCommitPassed, Hidden=$desktopInputPopupHidden); inspect $log"
        }
        if (-not $workspacePassed) {
            throw "Settings workspace move QEMU acceptance did not pass (Injected=$workspaceInjected); inspect $log"
        }
        if (-not $settingsClipboardPassed) {
            throw "Settings ext_data_control_v1 regular/primary data roundtrip did not pass; inspect $log"
        }
        if (-not $settingsKeyboardLayoutPassed) {
            throw "Settings keyboard layout and dynamic XKB keymap update did not pass; inspect $log"
        }
        if (-not $clipboardDockActivationPassed) {
            throw "Dock launch did not activate the no-capability Clipboard Example (LaunchInjected=$clipboardDockLaunchInjected); inspect $log"
        }
        if (-not $forceQuitPassed) {
            throw "Wayland Force Quit did not terminate the multi-connection no-capability Clipboard Example and reclaim its window surface (Injected=$forceQuitInjected, Accepted=$forceQuitAccepted, DisconnectedClients=$forceQuitDisconnectedClientCount, Reclaimed=$forceQuitSurfaceReclaimed); inspect $log"
        }
        Write-Output "Wayland app launch, desktop input-method popup, Settings workspace/layout, clipboard control, Dock activation, and Force Quit QEMU acceptance passed; serial log: $log"
    } elseif ($TextInputOnly) {
        if (-not $desktopInputPassed) {
            throw "Wayland persistent-desktop input-method popup/preedit/commit acceptance did not pass (Compose=$desktopInputComposeInjected, Popup=$desktopInputPopupRendered, Preedit=$desktopInputPreeditPassed, Commit=$desktopInputCommitPassed, Hidden=$desktopInputPopupHidden); inspect $log"
        }
        Write-Output "Wayland persistent-desktop input-method popup, preedit, UTF-8 commit, and popup dismissal acceptance passed; serial log: $log"
    } elseif ($PointerSpeedOnly) {
        Write-Output "Wayland Settings pointer-speed QEMU acceptance passed; serial log: $log"
    } elseif ($VirtioInput) {
        Write-Output "Wayland VirtIO-input relative-mouse QEMU acceptance passed; serial log: $log"
    } elseif ($SdlOnly) {
        Write-Output "SDL3 framebuffer QEMU acceptance passed; serial log: $log"
    } elseif ($CherryUsbHid) {
        Write-Output "CherryUSB EHCI keyboard and five-button/vertical-wheel USB mouse-to-Wayland pointer input plus POSIX OSAL QEMU acceptance passed; serial log: $log"
    } elseif ($CherryUsbOnly) {
        Write-Output "CherryUSB POSIX OSAL QEMU acceptance passed; serial log: $log"
    } elseif ($MesaOnly) {
        Write-Output "Mesa EGL QEMU acceptance passed; serial log: $log"
    } elseif ($SimulateGpuHotplug) {
        Write-Output "VirtIO-GPU simulated disconnect, resize and restore passed; serial log: $log"
    } elseif ($VirtioGpu) {
        Write-Output "Wayland and VirtIO-GPU initialization/provider/first-frame QEMU acceptance passed; serial log: $log"
    } elseif ($RequireMesa) {
        Write-Output "Wayland and Mesa QEMU acceptance passed; serial log: $log"
    } elseif ($RequireDpdkEal -and $RequireCherryUsbPosix) {
        Write-Output "Wayland, DPDK EAL, and CherryUSB POSIX OSAL QEMU acceptance passed; serial log: $log"
    } elseif ($RequireDpdkEal) {
        Write-Output "Wayland and DPDK EAL QEMU acceptance passed; serial log: $log"
    } elseif ($RequireCherryUsbPosix) {
        Write-Output "Wayland and CherryUSB POSIX OSAL QEMU acceptance passed; serial log: $log"
    } else {
        Write-Output "Wayland QEMU acceptance passed; Mesa=$mesaPassed (not required); serial log: $log"
    }
} finally {
    if (-not $process.HasExited) { $process.Kill(); $process.WaitForExit() }
}

