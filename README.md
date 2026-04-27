# PCBUSB shim for macOS — fixes Qt 6 PEAK plugin enumeration

Native fix for using **PCAN-USB / XCAN-USB clones** with **SavvyCAN (Qt 6 build)**, **QtSerialBus PEAK plugin**, or any Qt 6 app that talks to PEAK on macOS.

## The bug

`PCBUSB` (the macOS port of PCAN-Basic API by mac-can) doesn't implement three enumeration parameters that Qt 6's `peakcan` plugin relies on:

| Parameter | What Qt expects | What PCBUSB returns |
|---|---|---|
| `PCAN_ATTACHED_CHANNELS_COUNT` (0x2A) | count of attached PCAN devices | `0x08000000` (`PCAN_ERROR_ILLPARAMTYPE`) |
| `PCAN_ATTACHED_CHANNELS` (0x2B)       | array of `TPCANChannelInformation` | same error |
| `PCAN_CHANNEL_CONDITION` (0x07)       | per-channel availability | same error |

Without these, the Qt plugin can't enumerate any device, so the **Port** dropdown in SavvyCAN's "QT SerialBus → peakcan" connection dialog is empty even when the adapter is plugged in and works perfectly with `python-can`.

## The fix

A small wrapper dylib that:

1. **Re-exports** every symbol of the real `libPCBUSB.0.13.dylib` (`-Wl,-reexport_library`), so `CAN_Initialize`, `CAN_Read`, `CAN_Write` etc. behave identically.
2. **Overrides only** `CAN_GetValue` and synthesises the three missing answers:
   * `ATTACHED_CHANNELS_COUNT` / `ATTACHED_CHANNELS` — IOKit USB enumeration looking for `idVendor=0x0c72` (PEAK) or any device whose `USB Product Name` contains `PCAN`/`XCAN` (covers Chinese clones).
   * `CHANNEL_CONDITION` — probe-and-release: `CAN_Initialize` at 500k, if OK report `PCAN_CHANNEL_AVAILABLE` and immediately `CAN_Uninitialize`.

The shim is installed at `/opt/homebrew/lib/PCBUSB` (bare name, no extension) because that's the path the Qt 6 plugin's `dlopen("PCBUSB", ...)` resolves to on Apple Silicon. A symlink in `/Library/Frameworks/PCBUSB.framework/` is also created for tools that do framework lookup.

## Install

```bash
git clone <this-repo> pcbusb-macos-shim && cd pcbusb-macos-shim
make install        # asks for sudo password
```

The Makefile does:

1. Downloads `libPCBUSB-0.13.tar.gz` from `mac-can/PCBUSB-Library` GitHub releases (skips if already at `/usr/local/lib/libPCBUSB.0.13.dylib`).
2. Installs the real lib at `/usr/local/lib/libPCBUSB.0.13.dylib` (+ symlink).
3. Compiles the shim (`pcbusb_shim.c`) — universal binary (arm64+x86_64).
4. Installs the shim at:
   * `/Library/Frameworks/PCBUSB.framework/Versions/A/PCBUSB`
   * `/opt/homebrew/lib/PCBUSB`
5. Codesigns adhoc.
6. Verifies via Python `ctypes.CDLL('PCBUSB')` + `CAN_GetValue(ATTACHED_CHANNELS_COUNT)`.

## Uninstall

```bash
make uninstall
```

Removes both shim install locations. Leaves `/usr/local/lib/libPCBUSB.0.13.dylib` in place (it's still useful for `python-can`).

## Verify it works

```bash
make verify
```

Should print `status=0x0  attached_count=1` when a PCAN-USB / XCAN-USB is plugged in.

## SavvyCAN setup (one-time, after `make install`)

1. Install Qt 6 SavvyCAN dmg from <https://github.com/collin80/SavvyCAN/releases/tag/continuous-QT6> (`SavvyCAN_arm64.dmg`).
2. Run SavvyCAN → **Add New Device Connection** → **QT SerialBus Devices** → SerialBus Type: `peakcan` → **Port** dropdown will have `usb0` → **Create New Connection**.
3. Tick **Enable Bus**, set Speed `500000`, **Save Bus Settings**.

After this, every subsequent SavvyCAN launch auto-reconnects (the connection is persisted via `Main/SaveRestoreConnections=true`).

## How does the shim know my XCAN-USB clone is a PCAN-USB?

It asks IOKit for every USB device, then keeps those whose:

* `idVendor == 0x0c72` (PEAK Vendor ID — clones almost always preserve this), **OR**
* `USB Product Name` contains `PCAN` or `XCAN`.

If your clone has a more exotic product string, edit `enumerate_pcan_usb()` in `pcbusb_shim.c` to match it, then `make install`.

## Files

```
pcbusb-macos-shim/
├── README.md                   # this file
├── Makefile                    # download → build → install → verify → uninstall
└── pcbusb_shim.c               # the entire shim, ~150 LoC of C
```

## Tested on

* macOS 26.4.1 (Apple Silicon, M-series)
* SavvyCAN continuous-QT6 build (Qt 6.11.0)
* PCBUSB 0.13.0.1978
* PCAN-USB clone identifying as `XCAN-USB` (vendor 0x0c72)
