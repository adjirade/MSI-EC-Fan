# MSI-EC-Fan

`MSIFanSMC.kext` + `SSDT-MSI-FAN.aml` — menerbitkan putaran fan laptop MSI ke macOS
sebagai slot fan SMC, supaya iStat Menus (dan app `SMCNvidiaGPUStatus`) bisa
menampilkannya.

## Kenapa perlu

Fan laptop ini tidak dipegang GPU maupun Super I/O: keduanya ada di embedded controller
(EC) MSI. Driver NVIDIA tidak melaporkannya (`kern.nvgpufancount` = 0) dan SMCSuperIO
tidak mengenal EC ini, jadi tanpa kext ini tidak ada pembacaan RPM sama sekali — hanya
angka 0 atau baris yang hilang.

Semua pembacaan **read-only**. Tidak ada byte EC yang ditulis, sehingga fan curve MSI
Center dan Cooler Boost tidak tersentuh.

## Peta EC yang dipakai

| Alamat | Isi |
|---|---|
| `0x68` | suhu CPU (kontrol: wajar 40–90 °C) |
| `0xA0..0xA3` | ID firmware EC (ASCII, mis. `1585`) |
| `0x71` / `0x89` | duty fan CPU / GPU (%) |
| `0x98` bit 7 | indikator Cooler Boost (dibaca saja) |
| `0xC8/0xC9` | tachometer fan CPU, pasangan **big-endian 16-bit** |
| `0xCA/0xCB` | tachometer fan GPU, pasangan big-endian 16-bit |

`RPM = 480000 / count` — rumus MSI Center (`60 000 000 / (count × 2 × 62,5)`), dua pulsa
per putaran, tick 62,5 µs. Angka 478000 dari HWiNFO terbaca ~0,4 % lebih rendah.

SSDT mendeklarasikan dua set region/method yang identik:

| Set | Node | Method |
|---|---|---|
| A | `\_SB.ECFN` | `TEMP`, `FIDn`, `FAND`, `FANG`, `BLxx` |
| B | `\_SB.PC00.LPCB.EC` (node EC asli) | `MFTC`, `MFFn`, `MFDn`, `MFBn` |

Alasan dua set: `EmbeddedControl` OperationRegion hanya sampai ke EC kalau address-space
handler ditemukan dengan menelusuri node induknya. Region di bawah device saudara
(`\_SB.ECFN`) bisa berakhir dengan semua bacaan `0xFF`. Di mesin ini **set B** yang
bekerja (`tempEC` 70–77 °C, fw `1585`); set A dibiarkan agar keduanya bisa dibandingkan
dalam satu boot.

## sysctl diagnostik

| sysctl | Isi |
|---|---|
| `kern.msifanctrl` | device/set yang dipakai, nilai kontrol EC, duty |
| `kern.msifanblk` | blok mentah `0xC0..0xCF` |
| `kern.msifanrpm0` / `msifanrpm1` | RPM fan 1 / fan 2 |
| `kern.msifanraw0` | count tachometer mentah untuk kedua fan |
| `kern.msifanboost` | bit Cooler Boost (`0x98` bit 7), `-1` bila tak terbaca |

Contoh:

```bash
sysctl kern.msifanctrl kern.msifanrpm0 kern.msifanrpm1 kern.msifanboost
```

Nilai yang diterbitkan ke SMC: `FNum`, `F0Ac`, `F1Ac` (dipakai VirtualSMC untuk fan
slot), jadi pembaca SMC standar langsung melihatnya.

## Build

Butuh header VirtualSMC dan Lilu:

```bash
VSMCDIR=/path/to/VirtualSMC LILUDIR=/path/to/Lilu/Lilu ./build.sh [outdir]
```

Keluaran: `MSIFanSMC.kext` (di-`codesign -` ad-hoc, siap di-inject) dan
`SSDT-MSI-FAN.aml` dari `SSDT-MSI-FAN.dsl` (compile dengan `iasl`).

## Pasang

1. `SSDT-MSI-FAN.aml` → `EFI/OC/ACPI/`, daftarkan di `ACPI > Add`.
2. `MSIFanSMC.kext` → `EFI/OC/Kexts/`, daftarkan di `Kernel > Add` **setelah**
   VirtualSMC.
3. Reboot. Cek `sysctl kern.msifanctrl`; kalau `tempEC` di luar 40–90 °C atau semua
   `0xFF`, berarti set region tidak resolve (lihat `kern.msifanblk`).

## Batasan

- Hanya dua fan (CPU, GPU), sesuai EC 1585 di mesin ini. Laptop MSI lain bisa memakai
  layout tachometer 8-bit (`0xCA..0xCD`) — kode mendeteksi lewat `kern.msifanraw0`.
- Tidak ada kontrol kecepatan; ini sensor, bukan pengendali.
- Pembacaan dilakukan berkala dari work loop; nilai bisa tertinggal satu interval saat
  fan berubah cepat.

## Lisensi

Ditulis untuk koleksi ini (lihat `LICENSE` di root repo bila ada). Rumus dan peta EC
mengacu pada proyek [msi-ec](https://github.com/BeardOverflow/msi-ec) dan pengukuran
langsung di MS-1585.
