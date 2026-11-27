/*
 * SSDT-MSI-FAN.dsl — read-only MSI EC fan probe.
 *
 * MSI laptop fans hang off the embedded controller, not the GPU:
 *   0x68       CPU temperature (control: must read ~40-90 on a live laptop)
 *   0xA0..0xA3 EC firmware id  (control: should be ASCII, e.g. "16V5")
 *   0x71/0x89  CPU/GPU fan duty (%)
 *   0x98       Cooler Boost bit 0 (read-only indicator; nothing writes it)
 *   0xC0..0xCF tachometer block (BE16 pairs at 0xC8/0xC9 CPU, 0xCA/0xCB GPU)
 *
 * RPM = 480000 / raw (MSI Center's formula). Every byte is read with ByteAcc, nothing
 * is ever written to the EC.
 *
 * v3 adds a second, identical set of regions/methods inside the real EC device
 * (\_SB.PC00.LPCB.EC) because the EmbeddedControl address-space handler lives on
 * that device node: a region declared under a sibling device (\_SB.ECFN) may not
 * resolve to it, which left every read at 0xFF. The first set is kept so both
 * placements can be compared from one boot.
 */

DefinitionBlock ("", "SSDT", 2, "MSIFAN", "ECFAN", 0x00002000)
{
    External (_SB_.PC00, DeviceObj)
    External (_SB_.PC00.LPCB, DeviceObj)
    External (_SB_.PC00.LPCB.EC, DeviceObj)

    Scope (\_SB)
    {
        Device (ECFN)
        {
            Name (_HID, "MSIF0001")
            Name (_UID, One)

            /* --- candidate tachometer block ------------------------------------ */
            OperationRegion (FTAC, EmbeddedControl, 0xC0, 0x10)
            Field (FTAC, ByteAcc, Lock, Preserve)
            {
                B00, 8, B01, 8, B02, 8, B03, 8,
                B04, 8, B05, 8, B06, 8, B07, 8,
                B08, 8, B09, 8, B0A, 8, B0B, 8,
                B0C, 8, B0D, 8, B0E, 8, B0F, 8
            }

            /* --- duties -------------------------------------------------------- */
            OperationRegion (FDUT, EmbeddedControl, 0x71, 0x01)
            Field (FDUT, ByteAcc, Lock, Preserve)
            {
                DUT0, 8
            }

            OperationRegion (FDG0, EmbeddedControl, 0x89, 0x01)
            Field (FDG0, ByteAcc, Lock, Preserve)
            {
                DUT1, 8
            }

            /* --- Cooler Boost flag (read only) --------------------------------- */
            OperationRegion (FBST, EmbeddedControl, 0x98, 0x01)
            Field (FBST, ByteAcc, Lock, Preserve)
            {
                BSTB, 8
            }

            /* --- controls: prove the region handler really reaches the EC ------ */
            OperationRegion (FCTL, EmbeddedControl, 0x68, 0x01)
            Field (FCTL, ByteAcc, Lock, Preserve)
            {
                CTMP, 8
            }

            OperationRegion (FIDF, EmbeddedControl, 0xA0, 0x04)
            Field (FIDF, ByteAcc, Lock, Preserve)
            {
                FWD0, 8, FWD1, 8, FWD2, 8, FWD3, 8
            }

            /* --- methods ------------------------------------------------------- */
            Method (TEMP, 0, NotSerialized) { Return (CTMP) }

            Method (FID0, 0, NotSerialized) { Return (FWD0) }
            Method (FID1, 0, NotSerialized) { Return (FWD1) }
            Method (FID2, 0, NotSerialized) { Return (FWD2) }
            Method (FID3, 0, NotSerialized) { Return (FWD3) }

            Method (BL00, 0, NotSerialized) { Return (B00) }
            Method (BL01, 0, NotSerialized) { Return (B01) }
            Method (BL02, 0, NotSerialized) { Return (B02) }
            Method (BL03, 0, NotSerialized) { Return (B03) }
            Method (BL04, 0, NotSerialized) { Return (B04) }
            Method (BL05, 0, NotSerialized) { Return (B05) }
            Method (BL06, 0, NotSerialized) { Return (B06) }
            Method (BL07, 0, NotSerialized) { Return (B07) }
            Method (BL08, 0, NotSerialized) { Return (B08) }
            Method (BL09, 0, NotSerialized) { Return (B09) }
            Method (BL0A, 0, NotSerialized) { Return (B0A) }
            Method (BL0B, 0, NotSerialized) { Return (B0B) }
            Method (BL0C, 0, NotSerialized) { Return (B0C) }
            Method (BL0D, 0, NotSerialized) { Return (B0D) }
            Method (BL0E, 0, NotSerialized) { Return (B0E) }
            Method (BL0F, 0, NotSerialized) { Return (B0F) }

            Method (FAND, 0, NotSerialized) { Return (DUT0) }
            Method (FANG, 0, NotSerialized) { Return (DUT1) }
            Method (CBST, 0, NotSerialized) { Return (BSTB) }
        }
    }

    /* Second copy inside the real EC node: this is the placement whose
     * EmbeddedControl handler resolves to AppleACPIEC. Names are MF* so they
     * cannot collide with the firmware's own EC fields/methods. */
    Scope (\_SB.PC00.LPCB.EC)
    {
        OperationRegion (MFTB, EmbeddedControl, 0xC0, 0x10)
        Field (MFTB, ByteAcc, Lock, Preserve)
        {
            MB00, 8, MB01, 8, MB02, 8, MB03, 8,
            MB04, 8, MB05, 8, MB06, 8, MB07, 8,
            MB08, 8, MB09, 8, MB0A, 8, MB0B, 8,
            MB0C, 8, MB0D, 8, MB0E, 8, MB0F, 8
        }

        OperationRegion (MFTM, EmbeddedControl, 0x68, 0x01)
        Field (MFTM, ByteAcc, Lock, Preserve)
        {
            MTMP, 8
        }

        OperationRegion (MFFW, EmbeddedControl, 0xA0, 0x04)
        Field (MFFW, ByteAcc, Lock, Preserve)
        {
            MW00, 8, MW01, 8, MW02, 8, MW03, 8
        }

        OperationRegion (MFDC, EmbeddedControl, 0x71, 0x01)
        Field (MFDC, ByteAcc, Lock, Preserve)
        {
            MDC0, 8
        }

        OperationRegion (MFDG, EmbeddedControl, 0x89, 0x01)
        Field (MFDG, ByteAcc, Lock, Preserve)
        {
            MDC1, 8
        }

        OperationRegion (MFBS, EmbeddedControl, 0x98, 0x01)
        Field (MFBS, ByteAcc, Lock, Preserve)
        {
            MBST, 8
        }

        Method (MFTC, 0, NotSerialized) { Return (MTMP) }

        Method (MFF0, 0, NotSerialized) { Return (MW00) }
        Method (MFF1, 0, NotSerialized) { Return (MW01) }
        Method (MFF2, 0, NotSerialized) { Return (MW02) }
        Method (MFF3, 0, NotSerialized) { Return (MW03) }

        Method (MFD0, 0, NotSerialized) { Return (MDC0) }
        Method (MFD1, 0, NotSerialized) { Return (MDC1) }

        Method (MFBT, 0, NotSerialized) { Return (MBST) }

        Method (MFB0, 0, NotSerialized) { Return (MB00) }
        Method (MFB1, 0, NotSerialized) { Return (MB01) }
        Method (MFB2, 0, NotSerialized) { Return (MB02) }
        Method (MFB3, 0, NotSerialized) { Return (MB03) }
        Method (MFB4, 0, NotSerialized) { Return (MB04) }
        Method (MFB5, 0, NotSerialized) { Return (MB05) }
        Method (MFB6, 0, NotSerialized) { Return (MB06) }
        Method (MFB7, 0, NotSerialized) { Return (MB07) }
        Method (MFB8, 0, NotSerialized) { Return (MB08) }
        Method (MFB9, 0, NotSerialized) { Return (MB09) }
        Method (MFBA, 0, NotSerialized) { Return (MB0A) }
        Method (MFBB, 0, NotSerialized) { Return (MB0B) }
        Method (MFBC, 0, NotSerialized) { Return (MB0C) }
        Method (MFBD, 0, NotSerialized) { Return (MB0D) }
        Method (MFBE, 0, NotSerialized) { Return (MB0E) }
        Method (MFBF, 0, NotSerialized) { Return (MB0F) }
    }
}
