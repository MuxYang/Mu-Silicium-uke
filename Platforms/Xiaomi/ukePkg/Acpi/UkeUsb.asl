// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// UkeUsb.asl
// SM7675 Synopsys DWC3 xHCI host exposed directly as ACPI\PNP0D10.
//
// Hardware evidence (uke-cliffs7-board.dts ssusb@a600000 / dwc3@a600000):
//   - MMIO         : 0x0A600000, size 0x00100000
//   - dwc3 IRQ     : GIC_SPI 0x85 level-high -> GSI 0x85 + 32 = 0xA5 (165)
//   - DMA          : _CCA = 0 (non-coherent DWC3, apps_smmu SID 0x40 bypass)
//
// The previous PNP0CA1 (URS0) layout placed the MMIO window on the parent and
// only IRQ 0xA5 on the USB0 child. Windows USBXHCI then fails PrepareHardware
// with STATUS_INVALID_PARAMETER (0xC000000D / code 10) and no USB device ever
// enumerates on the Type-C port.
//
// Expose the controller as one PNP0D10 host node (MMIO + IRQ) so inbox
// USBXHCI binds it directly; matches the verified SM8550 OnePlus Open
// bring-up. UkeUsbHostDxe still performs PHY/clock/SMMU/host-mode bring-up
// before ExitBootServices. USB device/role-switch mode (UFN0) is not exposed
// to Windows; the Windows stack only uses host mode.
//
DefinitionBlock ("UkeUsb.aml", "SSDT", 2, "XIAOMI", "UKEUSB", 2)
{
    External (_SB, DeviceObj)

    Scope (\_SB)
    {
        Device (XHC0)
        {
            Name (_HID, "PNP0D10")
            Name (_UID, Zero)
            Name (_CCA, Zero)

            Method (_STA, 0, NotSerialized)
            {
                Return (0x0F)
            }

            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x0A600000, 0x00100000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Shared, ,, )
                {
                    0x000000A5
                }
            })
        }
    }
}
