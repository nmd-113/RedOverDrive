# RedOverDrive 0.3

This portable Windows x64 release updates FreeSync on extended HDMI displays and adds automatic graphics restoration for Steam and Epic Games.

## What's new

- **FreeSync on extended HDMI displays.** Apply reconnects to the AMD driver for the selected HDMI display in a verified extended desktop, then rereads the setting. The RedOverDrive window stays open. Pending FreeSync changes show the last driver reading, and display settings notifications trigger a refresh.
- **Automatic restoration for Steam and Epic.** Enable **Restore graphics when the game exits** under **Game Details** and start the game with **Launch**. For Steam, choose the executable that runs during gameplay. Epic defaults to the executable from its installation record and lets you choose another. Once the configured game exits, RedOverDrive verifies and restores the previous graphics settings on the original GPU. Keep RedOverDrive open during the game. If detection times out, use **Restore Previous Graphics** after the game ends.

## Update from 0.2

Close RedOverDrive, extract `RedOverDrive-0.3-win-x64.zip`, and open `RedOverDrive.exe`. Existing preferences, game profiles, and recovery files are supported. If you use `--portable`, keep your `Data` folder beside the new executable. If you move to a PC with different game paths, review the configured executable in each launcher profile.

## Compatibility and checks

GPU controls require a compatible AMD driver with ADLX. Game process detection uses Windows and requires no additional software, service, or elevation. Game presets apply to the selected GPU while active.

The RX 7800 XT confirmed both FreeSync transitions by driver readback with RedOverDrive open. The TV's live VRR indicator still requires an on-device check. Steam and Epic restoration was verified with separate Windows game and launcher processes and a simulated driver.
