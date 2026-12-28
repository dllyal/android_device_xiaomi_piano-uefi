/** @file
  Install the SM8750 (piano) ACPI tables from data linked into the firmware.

  The tables are the ones Windows on this tablet runs with (FACP, APIC, GTDT,
  MCFG, SPCR, DBG2, IORT, PPTT, CSRT and DSDT).  They are linked into this
  driver and handed straight to the ACPI table protocol, so no ACPI table
  storage volume or AcpiPlatformDxe is needed.

  A short report is left on the ESP (\acpi_diag.txt) once a filesystem
  exists, so the install can be checked without a debug build.

  Based on the AcpiTablesDxe driver from Stvev25/giulia-uefi-acpi.

  Copyright (c) 2026, Project Silicium contributors.
  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <Uefi.h>

#include <Guid/Acpi.h>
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

STATIC CHAR8  mInstallReport[2048];
STATIC UINTN  mInstallReportLen;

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
BOOLEAN
WriteDiagFile (
  IN CHAR8  *Text,
  IN UINTN  TextLen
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
  UINTN                            Len;
  BOOLEAN                          Written;

  Written = FALSE;

  Status = gBS->LocateHandleBuffer (
                  ByProtocol,
                  &gEfiSimpleFileSystemProtocolGuid,
                  NULL,
                  &HandleCount,
                  &Handles
                  );
  if (EFI_ERROR (Status)) {
    return FALSE;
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
      Len = TextLen;
      File->Write (File, &Len, Text);
      File->Close (File);
      Written = TRUE;
    }

    Root->Close (Root);
    if (Written) {
      break;
    }
  }

  FreePool (Handles);
  return Written;
}

/**
  Append the ACPI tables the firmware advertises (RSDP / XSDT) to the report.
**/
STATIC
VOID
AppendConfigTableDump (
  IN OUT CHAR8  *Buf,
  IN UINTN      Max,
  IN OUT UINTN  *Off
  )
{
  EFI_CONFIGURATION_TABLE  *Ct;
  UINTN                    Index;
  UINT8                    *Rsdp;
  UINT8                    *Xsdt;
  UINTN                    Entries;
  UINTN                    Entry;
  UINT32                   Len32;
  UINT64                   Addr;
  UINT8                    *Sig;

  Rsdp = NULL;

  for (Index = 0; Index < gST->NumberOfTableEntries; Index++) {
    Ct = &gST->ConfigurationTable[Index];
    if (CompareGuid (&Ct->VendorGuid, &gEfiAcpiTableGuid)) {
      Rsdp = (UINT8 *)Ct->VendorTable;
      *Off += AsciiSPrint (Buf + *Off, Max - *Off, "config ACPI2 -> 0x%lx\r\n", (UINT64)(UINTN)Rsdp);
    } else if (CompareGuid (&Ct->VendorGuid, &gEfiAcpi10TableGuid)) {
      *Off += AsciiSPrint (Buf + *Off, Max - *Off, "config ACPI1 -> 0x%lx\r\n", (UINT64)(UINTN)Ct->VendorTable);
    }
  }

  if (Rsdp == NULL) {
    *Off += AsciiSPrint (Buf + *Off, Max - *Off, "no ACPI config table (entries=%u)\r\n", gST->NumberOfTableEntries);
    return;
  }

  if (CompareMem (Rsdp, "RSD PTR ", 8) != 0) {
    *Off += AsciiSPrint (Buf + *Off, Max - *Off, "RSDP signature bad\r\n");
    return;
  }

  *Off += AsciiSPrint (Buf + *Off, Max - *Off, "RSDP rev=%u\r\n", (UINT32)Rsdp[15]);

  if (Rsdp[15] < 2) {
    *Off += AsciiSPrint (Buf + *Off, Max - *Off, "RSDP 1.0 only; no XSDT dump\r\n");
    return;
  }

  CopyMem (&Addr, Rsdp + 24, sizeof (Addr));
  Xsdt = (UINT8 *)(UINTN)Addr;
  if ((Xsdt == NULL) || (CompareMem (Xsdt, "XSDT", 4) != 0)) {
    *Off += AsciiSPrint (Buf + *Off, Max - *Off, "XSDT bad at 0x%lx\r\n", Addr);
    return;
  }

  CopyMem (&Len32, Xsdt + 4, sizeof (Len32));
  Entries = (Len32 - 36) / 8;
  *Off += AsciiSPrint (Buf + *Off, Max - *Off, "XSDT 0x%lx len=%u entries=%u\r\n", Addr, Len32, Entries);

  for (Entry = 0; Entry < Entries; Entry++) {
    CopyMem (&Addr, Xsdt + 36 + Entry * 8, sizeof (Addr));
    Sig = (UINT8 *)(UINTN)Addr;
    if (Addr == 0) {
      continue;
    }

    CopyMem (&Len32, Sig + 4, sizeof (Len32));
    *Off += AsciiSPrint (
              Buf + *Off,
              Max - *Off,
              "  %a len=%u @0x%lx\r\n",
              Sig,
              Len32,
              Addr
              );
  }
}

STATIC
BOOLEAN
BuildAndWriteReport (
  VOID
  )
{
  CHAR8  *Report;
  UINTN  Offset;
  BOOLEAN Written;

  Report = AllocateZeroPool (4096);
  if (Report == NULL) {
    return FALSE;
  }

  Offset = AsciiSPrint (Report, 4096, "AcpiTablesDxe piano report\r\n");
  if (mInstallReportLen > 0) {
    Offset += AsciiSPrint (Report + Offset, 4096 - Offset, "%a", mInstallReport);
  } else {
    Offset += AsciiSPrint (Report + Offset, 4096 - Offset, "no install report\r\n");
  }

  AppendConfigTableDump (Report, 4096, &Offset);

  Written = WriteDiagFile (Report, Offset);
  DEBUG ((DEBUG_INFO, "AcpiTablesDxe: diag report %a (%u bytes)\n", Written ? "written" : "not written", Offset));
  FreePool (Report);
  return Written;
}

//
// ReadyToBoot is not signalled on this platform (the boot manager library
// does not send it), so the report is left as soon as a filesystem shows up.
//
STATIC VOID EFIAPI
OnFilesystemReady (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  if (BuildAndWriteReport ()) {
    gBS->CloseEvent (Event);
  }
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
  BOOLEAN                      Written;
  UINTN                        Handle;
  UINTN                        Index;
  UINTN                        Installed;

  Installed             = 0;
  mInstallReportLen     = 0;
  mInstallReport[0]     = '\0';

  Status = gBS->LocateProtocol (&gEfiAcpiTableProtocolGuid, NULL, (VOID **)&AcpiTable);
  if (EFI_ERROR (Status)) {
    mInstallReportLen += AsciiSPrint (
                           mInstallReport + mInstallReportLen,
                           sizeof (mInstallReport) - mInstallReportLen,
                           "no ACPI table protocol: %r\r\n",
                           Status
                           );
  } else {
    for (Index = 0; Index < ARRAY_SIZE (mTables); Index++) {
      Header = (EFI_ACPI_DESCRIPTION_HEADER *)mTables[Index].Data;

      if ((Header == NULL) || (Header->Length < sizeof (EFI_ACPI_DESCRIPTION_HEADER))) {
        mInstallReportLen += AsciiSPrint (
                               mInstallReport + mInstallReportLen,
                               sizeof (mInstallReport) - mInstallReportLen,
                               "%a: no data\r\n",
                               mTables[Index].Name
                               );
        continue;
      }

      FixTableChecksum (Header);

      Handle = 0;
      Status = AcpiTable->InstallAcpiTable (AcpiTable, Header, Header->Length, &Handle);
      if (EFI_ERROR (Status)) {
        mInstallReportLen += AsciiSPrint (
                               mInstallReport + mInstallReportLen,
                               sizeof (mInstallReport) - mInstallReportLen,
                               "%a len=%u install FAILED %r\r\n",
                               mTables[Index].Name,
                               Header->Length,
                               Status
                               );
        continue;
      }

      mInstallReportLen += AsciiSPrint (
                             mInstallReport + mInstallReportLen,
                             sizeof (mInstallReport) - mInstallReportLen,
                             "%a len=%u installed handle=%u\r\n",
                             mTables[Index].Name,
                             Header->Length,
                             Handle
                             );
      Installed++;
    }
  }

  mInstallReportLen += AsciiSPrint (
                         mInstallReport + mInstallReportLen,
                         sizeof (mInstallReport) - mInstallReportLen,
                         "installed=%u\r\n",
                         Installed
                         );

  DEBUG ((DEBUG_INFO, "AcpiTablesDxe: %a", mInstallReport));

  //
  // Early in DXE the ESP filesystem does not exist yet.  The boot manager
  // does not signal ReadyToBoot, so wait for any filesystem and leave the
  // report then.
  //
  Written = BuildAndWriteReport ();
  if (!Written) {
    EFI_EVENT  FsEvent;
    VOID       *Registration;

    FsEvent      = NULL;
    Registration = NULL;
    Status       = gBS->CreateEvent (
                          EVT_NOTIFY_SIGNAL,
                          TPL_CALLBACK,
                          OnFilesystemReady,
                          NULL,
                          &FsEvent
                          );
    if (!EFI_ERROR (Status)) {
      Status = gBS->RegisterProtocolNotify (&gEfiSimpleFileSystemProtocolGuid, FsEvent, &Registration);
    }

    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "AcpiTablesDxe: filesystem notify failed (%r)\n", Status));
    }
  }

  return EFI_SUCCESS;
}
