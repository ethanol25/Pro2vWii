# Driver

This is an edited version of [Fakemote](https://github.com/xerpi/fakemote) by xerpi, based on commit `ad98523`. It is licensed under the GPLv2, see `LICENSE.txt`.

Fakemote is a cIOS module that turns USB controllers into fake Wii Remotes. This version is not a cIOS module. The patched c2w adds it to the normal Wii IOS while the Wii U switches to Wii mode, and it talks to Bluetooth controllers.

## What changed

- **Removed:** USB controller support, the IOS module loader, and everything that only those parts used.
- **From Fakemote:** the HCI and L2CAP headers, `hci_state.c`, `injmessage.c`, `conf.c`, `wiimote_crypto.c`, `syscalls.s`, and the way `main.c` sits between the Wii and its Bluetooth module.
- **New:** everything else, including the Bluetooth LE host (`ble_host.c`), the controller types (`pad_device.c`), the virtual Wii Remotes (`vwii_virtual.c`), and the GamePad (`drc_pad.c`).

`include/bloopair/controllers/common.h` is from [Bloopair](https://github.com/GaryOderNichts/Bloopair) by GaryOderNichts.

## Two versions

`make` builds `wii/driver.elf` for Wii mode, and `vc/driver.elf` for Virtual Console style games. They load at different addresses, and only the second one reads the GamePad. Each has 36 KB for code, and the build stops if that is not enough.
