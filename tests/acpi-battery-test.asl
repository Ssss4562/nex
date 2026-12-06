DefinitionBlock ("", "SSDT", 2, "NEX", "TESTBAT", 1)
{
  Scope (\_SB)
  {
    Device (BAT0)
    {
      Name (_HID, EisaId ("PNP0C0A"))
      Name (_UID, 0)
      Method (_STA, 0) { Return (0x1F) }
      Method (_BIF, 0) { Return (Package () { 1, 5000, 4000, 1, 11100, 500, 300, 100, 100, "NEXBAT", "SN-123", "LION", "Nex Corp" }) }
      Method (_BST, 0) { Return (Package () { 2, 1000, 2000, 11400 }) }
    }
    Device (ADP1)
    {
      Name (_HID, "ACPI0003")
      Method (_PSR, 0) { Return (1) }
    }
    ThermalZone (TZ00)
    {
      Method (_TMP, 0) { Return (3232) }
      Method (_CRT, 0) { Return (3732) }
      Method (_PSV, 0) { Return (3532) }
    }
  }
}
