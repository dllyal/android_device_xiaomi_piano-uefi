/** @file
  Install the SM8750 (piano) ACPI tables from data linked into the firmware.

  The tables are the ones Windows on this tablet runs with (FACP, APIC, GTDT,
  MCFG, SPCR, DBG2, IORT, PPTT, CSRT and DSDT).  They are linked into this
  driver and handed straight to the ACPI table protocol, so no ACPI table
  storage volume or AcpiPlatformDxe is needed.

  A short report is left on the ESP (\acpi_diag.txt) so the install can be
  checked without a debug build.

  Based on the AcpiTablesDxe driver from Stvev25/giulia-uefi-acpi.

  Copyright (c) 2026, Project Silicium contributors.
  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <Uefi.h>

#include <IndustryStandard/Acpi.h>

#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Protocol/AcpiTable.h>
#include <Protocol/SimpleFileSystem.h>

extern UINT8  gAcpiDsdt[];
extern UINT8  gAcpiFadt[];
extern UINT8  gAcpiApic[];
extern UINT8  gAcpiGtdt[];
extern UINT8  gAcpiMcfg[];
extern UINT8  gAcpiSpcr[];
extern UINT8  gAcpiDbg2[];
extern UINT8  gAcpiIort[];
extern UINT8  gAcpiPptt[];
extern UINT8  gAcpiCsrt[];

typedef struct {
  CHAR8    *Name;
  UINT8    *Data;
} ACPI_TABLE_ENTRY;

//
// DSDT before FACP: the table protocol fills in the FADT's DSDT and FACS
// pointers when the tables are installed, whatever order they arrive in.
//
STATIC ACPI_TABLE_ENTRY  mTables[] = {
  { "DSDT", gAcpiDsdt },
  { "FACP", gAcpiFadt },
  { "APIC", gAcpiApic },
  { "GTDT", gAcpiGtdt },
  { "MCFG", gAcpiMcfg },
  { "SPCR", gAcpiSpcr },
  { "DBG2", gAcpiDbg2 },
  { "IORT", gAcpiIort },
  { "PPTT", gAcpiPptt },
  { "CSRT", gAcpiCsrt },
};

/**
  Recompute the ACPI table checksum in place.
**/
STATIC
VOID
FixTableChecksum (
  IN EFI_ACPI_DESCRIPTION_HEADER  *Header
  )
{
  UINT8  *Bytes;
  UINT8  Sum;
  UINTN  Index;

  Bytes                                                   = (UINT8 *)Header;
  Sum                                                     = 0;
  Bytes[OFFSET_OF (EFI_ACPI_DESCRIPTION_HEADER, Checksum)] = 0;

  for (Index = 0; Index < Header->Length; Index++) {
    Sum = (UINT8)(Sum + Bytes[Index]);
  }

  Bytes[OFFSET_OF (EFI_ACPI_DESCRIPTION_HEADER, Checksum)] = (UINT8)(0x100 - Sum);
}

/**
  Write a report to the ESP (the FAT volume that holds \EFI\visor\boot.conf).
**/
STATIC
VOID
WriteDiagFile (
  IN CHAR8   *Text,
  IN UINTN   TextLen
  )
{
  EFI_STATUS                       Status;
  EFI_HANDLE                       *Handles;
  UINTN                            HandleCount;
  UINTN                            Index;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Sfs;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *Probe;
  EFI_FILE_PROTOCOL                *File;

  Status = gBS->LocateHandleBuffer (
                  ByProtocol,
                  &gEfiSimpleFileSystemProtocolGuid,
                  NULL,
                  &HandleCount,
                  &Handles
                  );
  if (EFI_ERROR (Status)) {
    return;
  }

  for (Index = 0; Index < HandleCount; Index++) {
    Status = gBS->HandleProtocol (Handles[Index], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Sfs);
    if (EFI_ERROR (Status)) {
      continue;
    }

    if (EFI_ERROR (Sfs->OpenVolume (Sfs, &Root))) {
      continue;
    }

    Status = Root->Open (Root, &Probe, L"\\EFI\\visor\\boot.conf", EFI_FILE_MODE_READ, 0);
    if (EFI_ERROR (Status)) {
      Root->Close (Root);
      continue;
    }

    Probe->Close (Probe);

    Status = Root->Open (
                     Root,
                     &File,
                     L"\\acpi_diag.txt",
                     EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE,
                     0
                     );
    if (!EFI_ERROR (Status)) {
      File->Write (File, &TextLen, Text);
      File->Close (File);
    }

    Root->Close (Root);
    break;
  }

  FreePool (Handles);
}

EFI_STATUS
EFIAPI
AcpiTablesDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS                   Status;
  EFI_ACPI_TABLE_PROTOCOL      *AcpiTable;
  EFI_ACPI_DESCRIPTION_HEADER  *Header;
  UINTN                        Handle;
  UINTN                        Index;
  UINTN                        Installed;
  CHAR8                        *Report;
  UINTN                        Offset;
  CHAR8                        *Result;
  UINTN                        ResultLen;
  CHAR8                        *Line;
  UINTN                        LineLen;

  Report = AllocateZeroPool (4096);
  if (Report == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Offset = AsciiSPrint (Report, 4096, "AcpiTablesDxe piano report\r\n");
  Installed = 0;

  Status = gBS->LocateProtocol (&gEfiAcpiTableProtocolGuid, NULL, (VOID **)&AcpiTable);
  if (EFI_ERROR (Status)) {
    Offset += AsciiSPrint (Report + Offset, 4096 - Offset, "no ACPI table protocol: %r\r\n", Status);
  } else {
    for (Index = 0; Index < ARRAY_SIZE (mTables); Index++) {
      Header = (EFI_ACPI_DESCRIPTION_HEADER *)mTables[Index].Data;

      if ((Header == NULL) || (Header->Length < sizeof (EFI_ACPI_DESCRIPTION_HEADER))) {
        Offset += AsciiSPrint (Report + Offset, 4096 - Offset, "%a: no data\r\n", mTables[Index].Name);
        continue;
      }

      FixTableChecksum (Header);

      Handle = 0;
      Status = AcpiTable->InstallAcpiTable (AcpiTable, Header, Header->Length, &Handle);
      if (EFI_ERROR (Status)) {
        Offset += AsciiSPrint (
                    Report + Offset,
                    4096 - Offset,
                    "%a len=%u install FAILED %r\r\n",
                    mTables[Index].Name,
                    Header->Length,
                    Status
                    );
        continue;
      }

      Offset += AsciiSPrint (
                  Report + Offset,
                  4096 - Offset,
                  "%a len=%u installed handle=%u\r\n",
                  mTables[Index].Name,
                  Header->Length,
                  Handle
                  );
      Installed++;
    }
  }

  Offset += AsciiSPrint (Report + Offset, 4096 - Offset, "installed=%u\r\n", Installed);

  WriteDiagFile (Report, Offset);

  DEBUG ((DEBUG_INFO, "AcpiTablesDxe: %a", Report));

  FreePool (Report);
  return EFI_SUCCESS;
}
