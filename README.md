# MSI-EC-Fan

<p align="center">
  <img src="assets/icons/msi-ec-fan-icon-256.png" width="128" alt="MSI-EC-Fan logo">
</p>

`MSIFanSMC.kext` + `SSDT-MSI-FAN.aml` — publishes MSI laptop fan RPM to macOS
as SMC fan slots, so iStat Menus (and the `SMCNvidiaGPUStatus` app) can display them.

## Why needed

This laptop's fan is not held by the GPU or Super I/O: both sit in the MSI embedded
controller (EC). The NVIDIA driver does not report it (`kern.nvgpufancount` = 0) and
SMCSuperIO does not know this EC, so without this kext there is no RPM reading at all
— only 0 or a missing row.

All reads are **read-only**. No EC byte is written, so the MSI Center fan curve and
Cooler Boost are untouched.

## EC map used

| Address | Content |
|---|---|
| `0x68` | CPU temperature (sanity: 40–90 C) |
| `0xA0..0xA3` | EC firmware ID (ASCII, e.g. `1585`) |
| `0x71` / `0x89` | CPU / GPU fan duty (%) |
| `0x98` bit 7 | Cooler Boost indicator (read only) |
| `0xC8/0xC9` | CPU fan tachometer, **big-endian 16-bit** pair |
| `0xCA/0xCB` | GPU fan tachometer, big-endian 16-bit pair |

`RPM = 480000 / count` — MSI Center formula (`60 000 000 / (count × 2 × 62.5)`),
two pulses per revolution, 62.5 us tick. The 478000 figure from HWiNFO reads ~0.4 %
lower.

The SSDT declares two identical region/method sets:

| Set | Node | Method |
|---|---|---|
| A | `\_SB.ECFN` | `TEMP`, `FIDn`, `FAND`, `FANG`, `BLxx` |
| B | `\_SB.PC00.LPCB.EC` (original EC node) | `MFTC`, `MFFn`, `MFDn`, `MFBn` |

Reason for two sets: an `EmbeddedControl` OperationRegion only reaches the EC if the
address-space handler is found by walking the parent node. A region under a sibling
device (`\_SB.ECFN`) can end up with all reads `0xFF`. On this machine **set B**
works (`tempEC` 70–77 C, fw `1585`); set A is kept so both can be compared in one boot.

## Diagnostic sysctls

| sysctl | Content |
|---|---|
| `kern.msifanctrl` | device/set used, EC control value, duty |
| `kern.msifanblk` | raw `0xC0..0xCF` block |
| `kern.msifanrpm0` / `msifanrpm1` | RPM of fan 1 / fan 2 |
| `kern.msifanraw0` | raw tachometer count for both fans |
| `kern.msifanboost` | Cooler Boost bit (`0x98` bit 7), `-1` if unreadable |

Example:

```bash
sysctl kern.msifanctrl kern.msifanrpm0 kern.msifanrpm1 kern.msifanboost
```

Values published to SMC: `FNum`, `F0Ac`, `F1Ac` (used by VirtualSMC for fan slots),
so standard SMC readers see them directly.

## Build

Needs VirtualSMC and Lilu headers:

```bash
VSMCDIR=/path/to/VirtualSMC LILUDIR=/path/to/Lilu/Lilu ./build.sh [outdir]
```

Output: `MSIFanSMC.kext` (ad-hoc codesigned with `codesign -`, ready to inject) and
`SSDT-MSI-FAN.aml` from `SSDT-MSI-FAN.dsl` (compile with `iasl`).

## Install

1. `SSDT-MSI-FAN.aml` → `EFI/OC/ACPI/`, register in `ACPI > Add`.
2. `MSIFanSMC.kext` → `EFI/OC/Kexts/`, register in `Kernel > Add` **after**
   VirtualSMC.
3. Reboot. Check `sysctl kern.msifanctrl`; if `tempEC` is outside 40–90 C or all
   `0xFF`, the region set did not resolve (see `kern.msifanblk`).

## Limits

- Only two fans (CPU, GPU), matching EC 1585 on this machine. Other MSI laptops may
  use an 8-bit tachometer layout (`0xCA..0xCD`) — the code detects it via
  `kern.msifanraw0`.
- No speed control; this is a sensor, not a controller.
- Reads run on the work loop; values may lag one interval when the fan changes fast.

## License

Written for this collection (see `LICENSE` at repo root if present). The formula and
EC map are based on the [msi-ec](https://github.com/BeardOverflow/msi-ec) project and
direct measurements on MS-1585.
