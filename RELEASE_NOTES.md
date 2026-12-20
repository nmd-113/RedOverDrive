# RedOverDrive 0.6

Portable Windows x64 release focused on interface consistency, game discovery, display safety, and driver recovery.

## What's new

- **Interface refinements.** Setting titles stay in place when values change, simple controls are vertically centered, and redundant shortcuts are removed. Game search and monitor selection are clearer, with updated screenshots in the README.
- **Game discovery and restoration.** Steam scans support current and legacy library layouts, with clearer discovery errors and capacity limits. Automatic graphics restoration waits for menus and dialogs to close.
- **Display safety.** Display changes recheck monitor identity, adapter ownership, and known Windows target identity before applying.
- **Tuning recovery.** Auto Tuning and its factory reset require two matching readable snapshots before reporting verification. Delayed or incomplete driver results preserve the original factory recovery values. Fan recovery stages only changed values.
- **Driver session recovery.** Unexpected ADLX termination failures prevent unsafe runtime reuse and display a restart notice. GPU metric failures no longer prevent independent system telemetry from being read.
- **Settings backups.** Backup review identifies dependent values that need their parent settings applied before they can be read.

## Update from 0.5

Close RedOverDrive, extract `RedOverDrive-0.6-win-x64.zip` and open `RedOverDrive.exe`. Keep the existing `Data` folder beside the new executable to retain portable preferences and game profiles.

## Compatibility and checks

Windows 10 or 11 x64 and a compatible AMD driver with ADLX are required for GPU controls. Available controls depend on the driver, GPU and display. Game presets apply GPU-wide settings to the selected adapter.

All ten Release CTest suites passed locally. The release includes automated regression coverage for delayed Auto Tuning, ADLX termination results, game restoration, and simulated high-DPI layouts. Read-only checks on an RX 7800 XT during the audit matched all 72 non-telemetry report lines. Actual Auto Tuning, forced driver termination failure, physical hotplug and mixed-DPI testing were outside the audit.

[Previous releases](https://github.com/nmd-113/RedOverDrive/releases)
