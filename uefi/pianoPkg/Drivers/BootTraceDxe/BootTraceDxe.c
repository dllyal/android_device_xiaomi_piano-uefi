/** @file
  Log the UEFI boot/runtime service calls made after the ESP shows up.

  Debug aid for the Windows Boot Manager hang: wraps a few gBS and gRT
  entries and appends one line per call to \boot_trace.log on the ESP, so the
  last lines show what the boot manager was doing when it stopped.

  Debug only: take it out of piano.dsc / piano.fdf when it is not needed.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/SimpleFileSystem.h>

STATIC EFI_FILE_PROTOCOL  *mFile;
STATIC BOOLEAN             mBusy;
STATIC BOOLEAN             mHooked;
STATIC CHAR8               mBuf[256];

STATIC EFI_ALLOCATE_PAGES     mAllocatePages;
STATIC EFI_ALLOCATE_POOL      mAllocatePool;
STATIC EFI_HANDLE_PROTOCOL    mHandleProtocol;
STATIC EFI_LOCATE_PROTOCOL    mLocateProtocol;
STATIC EFI_OPEN_PROTOCOL      mOpenProtocol;
STATIC EFI_IMAGE_LOAD         mLoadImage;
STATIC EFI_IMAGE_START        mStartImage;
STATIC EFI_SET_TIMER          mSetTimer;
STATIC EFI_STALL              mStall;
STATIC EFI_EXIT_BOOT_SERVICES mExitBootServices;
STATIC EFI_GET_TIME           mGetTime;
STATIC EFI_GET_VARIABLE       mGetVariable;
STATIC EFI_SET_VARIABLE       mSetVariable;

STATIC
VOID
TraceFmt (
  IN CONST CHAR8  *Fmt,
  ...
  )
{
  VA_LIST  Ap;
  UINTN    Len;
  UINTN    W;
  EFI_TPL  Old;

  if ((mFile == NULL) || mBusy) {
    return;
  }

  Old = gBS->RaiseTPL (TPL_NOTIFY);
  gBS->RestoreTPL (Old);
  if (Old > TPL_NOTIFY) {
    return;
  }

  mBusy = TRUE;
  VA_START (Ap, Fmt);
  Len = AsciiVSPrint (mBuf, sizeof (mBuf), Fmt, Ap);
  VA_END (Ap);
  if (Len > 0) {
    if (Len >= sizeof (mBuf)) {
      Len = sizeof (mBuf) - 1;
    }

    W = Len;
    mFile->Write (mFile, &W, mBuf);
  }

  mBusy = FALSE;
}

STATIC
VOID
VarToAscii (
  IN  CHAR16  *Name,
  OUT CHAR8   *Out,
  IN  UINTN   Max
  )
{
  UINTN  I;

  if (Name == NULL) {
    Out[0] = 0;
    return;
  }

  for (I = 0; (I + 1 < Max) && (Name[I] != 0); I++) {
    Out[I] = (Name[I] < 128) ? (CHAR8)Name[I] : '?';
  }

  Out[I] = 0;
}

STATIC
EFI_STATUS
EFIAPI
HookAllocatePages (
  IN     EFI_ALLOCATE_TYPE     Type,
  IN     EFI_MEMORY_TYPE       MemoryType,
  IN     UINTN                 Pages,
  IN OUT EFI_PHYSICAL_ADDRESS  *Memory
  )
{
  EFI_STATUS  St;

  St = mAllocatePages (Type, MemoryType, Pages, Memory);
  TraceFmt ("allocPages t=%u mt=%u n=%u st=%r\n", (UINT32)Type, (UINT32)MemoryType, Pages, St);
  return St;
}

STATIC
EFI_STATUS
EFIAPI
HookAllocatePool (
  IN  EFI_MEMORY_TYPE  PoolType,
  IN  UINTN            Size,
  OUT VOID             **Buffer
  )
{
  EFI_STATUS  St;

  St = mAllocatePool (PoolType, Size, Buffer);
  TraceFmt ("allocPool mt=%u n=%u st=%r\n", (UINT32)PoolType, Size, St);
  return St;
}

STATIC
EFI_STATUS
EFIAPI
HookHandleProtocol (
  IN  EFI_HANDLE  Handle,
  IN  EFI_GUID    *Protocol,
  OUT VOID        **Interface
  )
{
  EFI_STATUS  St;

  St = mHandleProtocol (Handle, Protocol, Interface);
  if (Protocol != NULL) {
    TraceFmt ("handleProto %08x-%04x%04x st=%r\n", Protocol->Data1, Protocol->Data2, Protocol->Data3, St);
  }

  return St;
}

STATIC
EFI_STATUS
EFIAPI
HookLocateProtocol (
  IN  EFI_GUID  *Protocol,
  IN  VOID      *Registration,
  OUT VOID      **Interface
  )
{
  EFI_STATUS  St;

  St = mLocateProtocol (Protocol, Registration, Interface);
  if (Protocol != NULL) {
    TraceFmt ("locateProto %08x-%04x%04x st=%r\n", Protocol->Data1, Protocol->Data2, Protocol->Data3, St);
  }

  return St;
}

STATIC
EFI_STATUS
EFIAPI
HookOpenProtocol (
  IN  EFI_HANDLE  Handle,
  IN  EFI_GUID    *Protocol,
  OUT VOID        **Interface OPTIONAL,
  IN  EFI_HANDLE  AgentHandle,
  IN  EFI_HANDLE  ControllerHandle,
  IN  UINT32      Attributes
  )
{
  EFI_STATUS  St;

  St = mOpenProtocol (Handle, Protocol, Interface, AgentHandle, ControllerHandle, Attributes);
  if (Protocol != NULL) {
    TraceFmt ("openProto %08x-%04x%04x a=%u st=%r\n", Protocol->Data1, Protocol->Data2, Protocol->Data3, Attributes, St);
  }

  return St;
}

STATIC
EFI_STATUS
EFIAPI
HookLoadImage (
  IN  BOOLEAN                   BootPolicy,
  IN  EFI_HANDLE                ParentImageHandle,
  IN  EFI_DEVICE_PATH_PROTOCOL  *DevicePath OPTIONAL,
  IN  VOID                      *SourceBuffer OPTIONAL,
  IN  UINTN                     SourceSize,
  OUT EFI_HANDLE                *ImageHandle
  )
{
  EFI_STATUS  St;

  St = mLoadImage (BootPolicy, ParentImageHandle, DevicePath, SourceBuffer, SourceSize, ImageHandle);
  TraceFmt ("loadImage bp=%u src=%u st=%r\n", (UINT32)BootPolicy, SourceSize, St);
  return St;
}

STATIC
EFI_STATUS
EFIAPI
HookStartImage (
  IN  EFI_HANDLE  ImageHandle,
  OUT UINTN       *ExitDataSize OPTIONAL,
  OUT CHAR16      **ExitData OPTIONAL
  )
{
  EFI_STATUS  St;

  TraceFmt ("startImage ->\n");
  St = mStartImage (ImageHandle, ExitDataSize, ExitData);
  TraceFmt ("startImage <- st=%r\n", St);
  return St;
}

STATIC
EFI_STATUS
EFIAPI
HookSetTimer (
  IN EFI_EVENT       Event,
  IN EFI_TIMER_DELAY Type,
  IN UINT64          TriggerTime
  )
{
  EFI_STATUS  St;

  St = mSetTimer (Event, Type, TriggerTime);
  TraceFmt ("setTimer t=%u v=%lu st=%r\n", (UINT32)Type, TriggerTime, St);
  return St;
}

STATIC
EFI_STATUS
EFIAPI
HookStall (
  IN UINTN  Microseconds
  )
{
  TraceFmt ("stall us=%u\n", Microseconds);
  return mStall (Microseconds);
}

STATIC
EFI_STATUS
EFIAPI
HookExitBootServices (
  IN EFI_HANDLE  ImageHandle,
  IN UINTN       MapKey
  )
{
  TraceFmt ("exitBootServices\n");
  return mExitBootServices (ImageHandle, MapKey);
}

STATIC
EFI_STATUS
EFIAPI
HookGetTime (
  OUT EFI_TIME               *Time,
  OUT EFI_TIME_CAPABILITIES  *Capabilities OPTIONAL
  )
{
  EFI_STATUS  St;

  St = mGetTime (Time, Capabilities);
  TraceFmt ("getTime st=%r\n", St);
  return St;
}

STATIC
EFI_STATUS
EFIAPI
HookGetVariable (
  IN     CHAR16    *VariableName,
  IN     EFI_GUID  *VendorGuid,
  OUT    UINT32    *Attributes OPTIONAL,
  IN OUT UINTN     *DataSize,
  OUT    VOID      *Data OPTIONAL
  )
{
  EFI_STATUS  St;
  CHAR8       NameA[20];

  St = mGetVariable (VariableName, VendorGuid, Attributes, DataSize, Data);
  VarToAscii (VariableName, NameA, sizeof (NameA));
  TraceFmt ("getVar %a st=%r sz=%u\n", NameA, St, (UINT32)*DataSize);
  return St;
}

STATIC
EFI_STATUS
EFIAPI
HookSetVariable (
  IN  CHAR16    *VariableName,
  IN  EFI_GUID  *VendorGuid,
  IN  UINT32    Attributes,
  IN  UINTN     DataSize,
  IN  VOID      *Data
  )
{
  EFI_STATUS  St;
  CHAR8       NameA[20];

  St = mSetVariable (VariableName, VendorGuid, Attributes, DataSize, Data);
  VarToAscii (VariableName, NameA, sizeof (NameA));
  TraceFmt ("setVar %a a=%u sz=%u st=%r\n", NameA, Attributes, (UINT32)DataSize, St);
  return St;
}

STATIC
VOID
InstallHooks (
  VOID
  )
{
  if (mHooked) {
    return;
  }

  mHooked = TRUE;

  mAllocatePages        = gBS->AllocatePages;
  gBS->AllocatePages    = HookAllocatePages;
  mAllocatePool         = gBS->AllocatePool;
  gBS->AllocatePool     = HookAllocatePool;
  mHandleProtocol       = gBS->HandleProtocol;
  gBS->HandleProtocol   = HookHandleProtocol;
  mLocateProtocol       = gBS->LocateProtocol;
  gBS->LocateProtocol   = HookLocateProtocol;
  mOpenProtocol         = gBS->OpenProtocol;
  gBS->OpenProtocol     = HookOpenProtocol;
  mLoadImage            = gBS->LoadImage;
  gBS->LoadImage        = HookLoadImage;
  mStartImage           = gBS->StartImage;
  gBS->StartImage       = HookStartImage;
  mSetTimer             = gBS->SetTimer;
  gBS->SetTimer         = HookSetTimer;
  mStall                = gBS->Stall;
  gBS->Stall            = HookStall;
  mExitBootServices     = gBS->ExitBootServices;
  gBS->ExitBootServices = HookExitBootServices;

  mGetTime              = gRT->GetTime;
  gRT->GetTime          = HookGetTime;
  mGetVariable          = gRT->GetVariable;
  gRT->GetVariable      = HookGetVariable;
  mSetVariable          = gRT->SetVariable;
  gRT->SetVariable      = HookSetVariable;

  gBS->Hdr.CRC32 = 0;
  gBS->CalculateCrc32 (gBS, sizeof (EFI_BOOT_SERVICES), &gBS->Hdr.CRC32);
}

STATIC
BOOLEAN
OpenTraceFile (
  VOID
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

  if (mFile != NULL) {
    return TRUE;
  }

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
                     L"\\boot_trace.log",
                     EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE,
                     0
                     );
    if (!EFI_ERROR (Status)) {
      mFile = File;
    }

    Root->Close (Root);
    if (mFile != NULL) {
      break;
    }
  }

  FreePool (Handles);
  return (mFile != NULL);
}

STATIC
VOID
EFIAPI
OnFilesystemReady (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  if (OpenTraceFile ()) {
    gBS->CloseEvent (Event);
    TraceFmt ("trace start\n");
    InstallHooks ();
  }
}

EFI_STATUS
EFIAPI
BootTraceDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  EFI_EVENT   FsEvent;
  VOID        *Registration;

  if (OpenTraceFile ()) {
    TraceFmt ("trace start (early)\n");
    InstallHooks ();
    return EFI_SUCCESS;
  }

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

  return EFI_SUCCESS;
}
