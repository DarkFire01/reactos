/*
 * PROJECT:     ReactOS Mellanox KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     ConnectX-3 bring-up and packet path
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdmlx.h"

/* Capability fields, as dword, shift and mask of the swapped QUERY_DEV_CAP output */
#define MLX4_DEVCAP_RSVD_MPT        MLX4_DEVCAP_RSVD_MTT
#define MLX4_LOG_RSVD_SHIFT         8
#define MLX4_LOG_RSVD_HIGH_SHIFT    28
#define MLX4_LOG_RSVD_MASK          0xF
#define MLX4_RSVD_EQ_COUNT_SHIFT    24
#define MLX4_PORT_COUNT_MASK        0xF
#define MLX4_MTT_EXTRA_ENTRIES      64

/* INIT_HCA parameter block */
#define MLX4_INIT_HCA_SIZE          0x300
#define MLX4_INIT_HCA_VERSION       (2UL << 24)
#define MLX4_INIT_HCA_QPC           12
#define MLX4_INIT_HCA_SRQC          18
#define MLX4_INIT_HCA_CQC           20
#define MLX4_INIT_HCA_ALTC          24
#define MLX4_INIT_HCA_AUXC          28
#define MLX4_INIT_HCA_EQC           32
#define MLX4_INIT_HCA_MC            48
#define MLX4_INIT_HCA_MC_ENTRY_SZ   52
#define MLX4_INIT_HCA_MC_HASH_SZ    53
#define MLX4_INIT_HCA_MC_TABLE_SZ   54
#define MLX4_INIT_HCA_DMPT          60
#define MLX4_INIT_HCA_DMPT_SZ       62
#define MLX4_INIT_HCA_MTT           64
#define MLX4_LOG_MC_ENTRY_SIZE      7
#define MLX4_LOG_MC_HASH_SIZE       6
#define MLX4_LOG_MC_TABLE_SIZE      7
#define MLX4_MC_UC_STEERING         0x08000000
#define MLX4_CMPT_TYPE_SHIFT        24

/* Memory protection entry */
#define MLX4_MPT_SIZE               0x80
#define MLX4_MPT_ACCESS             0x7F00
#define MLX4_MPT_LEN64_DWORD        10
#define MLX4_MPT_LEN64              0x400000

/* Event and completion queue contexts */
#define MLX4_QUEUE_CONTEXT_SIZE     0x40
#define MLX4_CTX_PAGE_OFFSET_MASK   0xFE0
#define MLX4_CTX_LOG_SIZE_SHIFT     24
#define MLX4_CTX_EQN_MASK           0x1FF
#define MLX4_MAP_EQ_UNMAP           0x80000000
#define MLX4_MAP_EQ_ALL_EVENTS      (~0ULL)

/* QP context, with the 8 byte optional parameter mask in front */
#define MLX4_QP_MAILBOX_SIZE        0x200
#define MLX4_QPC(Dword)             (2 + (Dword))
#define MLX4_QPC_FLAGS              0
#define MLX4_QPC_PD                 1
#define MLX4_QPC_MTU_SIZES          2
#define MLX4_QPC_USR_PAGE           3
#define MLX4_QPC_ACKTO              8
#define MLX4_QPC_SCHED_QUEUE        14
#define MLX4_QPC_CQN_SEND           31
#define MLX4_QPC_PAGE_OFFSET        36
#define MLX4_QPC_CQN_RECV           39
#define MLX4_QPC_DB_RECORD          40
#define MLX4_QPC_MTT_BASE           50

#define MLX4_QP_ST_MLX              7
#define MLX4_QP_PM_MIGRATED         3
#define MLX4_QP_STATE_FLAGS         ((MLX4_QP_ST_MLX << 16) | (MLX4_QP_PM_MIGRATED << 11))
#define MLX4_QP_RQ_SIZE_STRIDE      ((11 << 3) | 0)
#define MLX4_QP_SQ_SIZE_STRIDE      (0x80 | (10 << 3) | 1)
#define MLX4_QP_SIZES               ((MLX4_QP_RQ_SIZE_STRIDE << 16) | (MLX4_QP_SQ_SIZE_STRIDE << 8))
#define MLX4_QP_MTU_MSGMAX          0xFF000000
#define MLX4_QP_ACKTO               0x01000000
#define MLX4_QP_SCHED_QUEUE         0x83
#define MLX4_QP_PAGE_OFFSET_MASK    0xFC0
#define MLX4_QP_MTT_LOW_MASK        0x7F8
#define MLX4_QPN_MASK               0xFFFFFF
#define MLX4_2RST_OPMOD             3
#define MLX4_HW2SW_EQ_OPMOD         1

/* SET_PORT and QUERY_PORT */
#define MLX4_QUERY_PORT_SIZE        0x20
#define MLX4_PORT_SPEED             1
#define MLX4_PORT_MAC_HIGH          4
#define MLX4_PORT_MAC_LOW           5
#define MLX4_SET_PORT_OPMOD         1
#define MLX4_SET_PORT_MTU_VALID     1
#define MLX4_MAC_VALID              0x80000000

/* Steering entries */
#define MLX4_MGM_SIZE               0x40
#define MLX4_MGM_MEMBERS_DWORD      1
#define MLX4_MGM_GID                4
#define MLX4_MGM_QP                 8
#define MLX4_MGID_HASH_OPMOD        1
#define MLX4_WRITE_MCG_DEFAULT      1

#define MLX4_HCA_FW_SIZE            0x100

MLX4_STATS Mlx4Stats;

/* Parameter blocks too large for the debugger stack */
static ULONG Mlx4InitHcaBlock[MLX4_INIT_HCA_SIZE / sizeof(ULONG)];
static ULONG Mlx4PortBlock[MLX4_MAILBOX_SIZE / sizeof(ULONG)];
static ULONG Mlx4MttBlock[MLX4_MAILBOX_SIZE / sizeof(ULONG)];

/* FUNCTIONS ******************************************************************/

static
ULONG
Mlx4CapLogReserved(
    _In_ PMLX4_ADAPTER Adapter,
    _In_ ULONG Dword)
{
    return (Adapter->DevCap[Dword] >> MLX4_LOG_RSVD_SHIFT) & MLX4_LOG_RSVD_MASK;
}

static
ULONG
Mlx4CapLow16(
    _In_ PMLX4_ADAPTER Adapter,
    _In_ ULONG Dword)
{
    return Adapter->DevCap[Dword] & 0xFFFF;
}

static
ULONG
Mlx4CapHigh16(
    _In_ PMLX4_ADAPTER Adapter,
    _In_ ULONG Dword)
{
    return Adapter->DevCap[Dword] >> 16;
}

static
ULONG
Mlx4PortCount(
    _In_ PMLX4_ADAPTER Adapter)
{
    return Adapter->DevCap[MLX4_DEVCAP_PORTS] & MLX4_PORT_COUNT_MASK;
}

static
ULONG
Mlx4MptIndex(
    _In_ PMLX4_ADAPTER Adapter)
{
    return 1UL << Mlx4CapLogReserved(Adapter, MLX4_DEVCAP_RSVD_MPT);
}

/* The local key is the memory key rotated left by a byte */
static
ULONG
Mlx4LocalKey(
    _In_ PMLX4_ADAPTER Adapter)
{
    return (Mlx4MptIndex(Adapter) << 8) | MLX4_MPT_KEY_PREFIX;
}

static
USHORT
Mlx4ReadTxState(
    _In_ PMLX4_ADAPTER Adapter,
    _In_ ULONG Index)
{
    USHORT State = Adapter->TxState[Index];

    KeMemoryBarrier();
    return State;
}

static
VOID
Mlx4WriteTxState(
    _In_ PMLX4_ADAPTER Adapter,
    _In_ ULONG Index,
    _In_ USHORT State)
{
    KeMemoryBarrier();
    Adapter->TxState[Index] = State;
}

/**
 * @brief Writes a send WQE, its first dword (owner and opcode) last.
 */
static
VOID
Mlx4WriteSqe(
    _In_ PMLX4_ADAPTER Adapter,
    _In_ ULONG Index,
    _In_reads_(MLX4_SQ_ENTRY_SIZE / sizeof(ULONG)) const ULONG *Wqe)
{
    PULONG Slot = (PULONG)Adapter->Sq[Index];

    MlxCopySwapped(Slot + 1, Wqe + 1, MLX4_SQ_ENTRY_SIZE - sizeof(ULONG));
    KeMemoryBarrier();
    MlxCopySwapped(Slot, Wqe, sizeof(ULONG));
    KeMemoryBarrier();
}

/**
 * @brief Hands the card physical pages in power of two runs, largest first.
 *
 * @param[in] IcmAddress
 * Where the first run lands in the card's address space, zero for the
 * firmware and auxiliary areas.
 */
static
BOOLEAN
Mlx4MapPages(
    _In_ PMLX4_ADAPTER Adapter,
    _In_ PUCHAR Buffer,
    _In_ ULONG Pages,
    _In_ ULONG64 IcmAddress,
    _In_ PCMLX4_COMMAND Command)
{
    PHYSICAL_ADDRESS Address;
    ULONG Entry[4];
    ULONG Run;

    for (Run = 0x80000000; Run != 0; Run >>= 1)
    {
        if (!(Pages & Run))
            continue;

        Address = KdGetPhysicalAddress(Buffer);
        Entry[0] = (ULONG)(IcmAddress >> 32);
        Entry[1] = (ULONG)IcmAddress;
        Entry[2] = Address.HighPart;
        Entry[3] = Address.LowPart | MlxCeilLog2(Run);

        if (!Mlx4Command(Adapter, Command, 0, Entry, sizeof(Entry), 1, NULL, 0))
            return MlxFail(L"mapping command failed.");

        IcmAddress += Run * PAGE_SIZE;
        Buffer += Run * PAGE_SIZE;
    }

    return TRUE;
}

static
BOOLEAN
Mlx4AllocateMtt(
    _In_ PMLX4_ADAPTER Adapter,
    _In_ ULONG Count,
    _Out_ PULONG Index)
{
    ULONG64 Mask;
    ULONG Shift;

    if (Count > MLX4_MTT_BITMAP_BITS)
        return FALSE;

    Mask = (1ULL << Count) - 1;
    for (Shift = 0; Shift <= MLX4_MTT_BITMAP_BITS - Count; Shift++)
    {
        if (!(Adapter->MttBitmap & (Mask << Shift)))
        {
            Adapter->MttBitmap |= Mask << Shift;
            *Index = Shift;
            return TRUE;
        }
    }

    return FALSE;
}

/**
 * @brief Describes a buffer's pages to the card through the MTT.
 *
 * @param[out] MttBase
 * Receives the MTT address the queue context refers to.
 *
 * @param[out] PageOffset
 * Receives the buffer's offset inside its first page.
 */
static
BOOLEAN
Mlx4WriteMtt(
    _In_ PMLX4_ADAPTER Adapter,
    _In_ PVOID Buffer,
    _In_ ULONG Length,
    _Out_ PULONG64 MttBase,
    _Out_ PULONG PageOffset)
{
    PHYSICAL_ADDRESS Address;
    PUCHAR FirstPage;
    ULONG Pages;
    ULONG Index;
    ULONG Page;

    *PageOffset = (ULONG)((ULONG_PTR)Buffer & (PAGE_SIZE - 1));
    Pages = (*PageOffset + Length + PAGE_SIZE - 1) / PAGE_SIZE;
    if (Pages > MLX4_MAX_MTT_PAGES)
        return MlxFail(L"too many pages.");

    if (!Mlx4AllocateMtt(Adapter, Pages, &Index))
        return MlxFail(L"couldn't allocate in bitmap.");

    *MttBase = (ULONG64)(((1UL << (Adapter->DevCap[MLX4_DEVCAP_RSVD_MTT] >> MLX4_LOG_RSVD_HIGH_SHIFT)) + Index) *
                         Mlx4CapHigh16(Adapter, MLX4_DEVCAP_SZ_DMPT_MTT));

    RtlZeroMemory(Mlx4MttBlock, sizeof(Mlx4MttBlock));
    Mlx4MttBlock[0] = (ULONG)(*MttBase >> 32);
    Mlx4MttBlock[1] = (ULONG)*MttBase;

    FirstPage = (PUCHAR)Buffer - *PageOffset;
    for (Page = 0; Page < Pages; Page++)
    {
        Address = KdGetPhysicalAddress(FirstPage + (Page * PAGE_SIZE));
        Mlx4MttBlock[4 + (Page * 2)] = Address.HighPart;
        Mlx4MttBlock[5 + (Page * 2)] = (Address.LowPart & ~7UL) | MLX4_MTT_PRESENT;
    }

    if (!Mlx4Command(Adapter, &Mlx4CmdWriteMtt, 0, Mlx4MttBlock, (Pages * sizeof(ULONG64)) + 16, Pages, NULL, 0))
        return MlxFail(L"WRITE_MTT cmd failed.");

    return TRUE;
}

static
BOOLEAN
Mlx4StartFirmware(
    _In_ PMLX4_ADAPTER Adapter)
{
    ULONG Fw[MLX4_HCA_FW_SIZE / sizeof(ULONG)];
    ULONG Pages;

    RtlZeroMemory(Fw, sizeof(Fw));
    if (!Mlx4Command(Adapter, &Mlx4CmdQueryFw, 0, NULL, 0, 0, Fw, sizeof(Fw)))
        return MlxFail(L"QUERY_FW cmd failed.");

    if ((Fw[2] & 0xFFFF) != MLX4_FW_INTERFACE_REV)
        return MlxFail(L"firmware has wrong interface rev.");

    Pages = Fw[0] >> 16;
    if (Pages > MLX4_FW_MAX_PAGES)
        return MlxFail(L"firmware wants more pages than we have available.");

    if (!Mlx4MapPages(Adapter, Adapter->FirmwareArea, Pages, 0, &Mlx4CmdMapFa))
        return MlxFail(L"couldn't map firmware memory to card.");

    if (!Mlx4Command(Adapter, &Mlx4CmdRunFw, 0, NULL, 0, 0, NULL, 0))
        return MlxFail(L"RUN_FW cmd failed.");

    return TRUE;
}

/* Places a context table at the next multiple of its own size */
static
ULONG64
Mlx4PlaceTable(
    _Inout_ PULONG64 Cursor,
    _In_ ULONG Size)
{
    ULONG64 Base;

    Base = (*Cursor + Size - 1) & ~((ULONG64)Size - 1);
    *Cursor = Base + Size;
    return Base;
}

static
VOID
Mlx4SetTableBase(
    _In_ ULONG Dword,
    _In_ ULONG64 Base,
    _In_ ULONG LogCount)
{
    Mlx4InitHcaBlock[Dword] = (ULONG)(Base >> 32);
    Mlx4InitHcaBlock[Dword + 1] = (ULONG)Base | LogCount;
}

/**
 * @brief Lays out the ICM, maps it and runs INIT_HCA.
 *
 * The four cMPT tables sit at fixed strides. Every other context table is
 * packed after them in the fifth ICM region, which ends with the multicast table.
 */
static
BOOLEAN
Mlx4SetupIcm(
    _In_ PMLX4_ADAPTER Adapter)
{
    ULONG64 Cursor, CmptStride, McBase, AuxPages;
    ULONG LogQps, LogCqs, LogEqs, LogSrqs, LogMtts, LogMpts;
    ULONG Qps, Cqs, Eqs, Srqs, Mtts, Mpts;
    ULONG CmptSize;
    ULONG64 IcmSize;
    PUCHAR Area;
    ULONG Index;
    ULONG Pages;

    AuxPages = 0;
    RtlZeroMemory(Mlx4InitHcaBlock, sizeof(Mlx4InitHcaBlock));
    Mlx4InitHcaBlock[0] = MLX4_INIT_HCA_VERSION;
    Mlx4InitHcaBlock[MLX4_INIT_HCA_MC_TABLE_SZ] |= MLX4_MC_UC_STEERING;

    /* The first object past the reserved ones is the one this module uses */
    Adapter->Qpn = 1UL << Mlx4CapLogReserved(Adapter, MLX4_DEVCAP_RSVD_QP);
    LogQps = MlxCeilLog2(Adapter->Qpn + 1);
    LogSrqs = Adapter->DevCap[MLX4_DEVCAP_RSVD_SRQ] >> MLX4_LOG_RSVD_HIGH_SHIFT;
    Adapter->Cqn = 1UL << Mlx4CapLogReserved(Adapter, MLX4_DEVCAP_RSVD_CQ);
    LogCqs = MlxCeilLog2(Adapter->Cqn + 1);

    Adapter->Eqn = Adapter->DevCap[MLX4_DEVCAP_RSVD_EQ_COUNT] >> MLX4_RSVD_EQ_COUNT_SHIFT;
    if (Adapter->Eqn == 0)
        Adapter->Eqn = 1UL << Mlx4CapLogReserved(Adapter, MLX4_DEVCAP_RSVD_EQ);
    LogEqs = MlxCeilLog2(Adapter->Eqn + 1);

    LogMtts = MlxCeilLog2((1UL << (Adapter->DevCap[MLX4_DEVCAP_RSVD_MTT] >> MLX4_LOG_RSVD_HIGH_SHIFT)) +
                          MLX4_MTT_EXTRA_ENTRIES);
    LogMpts = Mlx4CapLogReserved(Adapter, MLX4_DEVCAP_RSVD_MPT) + 1;

    Qps = 1UL << LogQps;
    Srqs = 1UL << LogSrqs;
    Cqs = 1UL << LogCqs;
    Eqs = 1UL << LogEqs;
    Mtts = 1UL << LogMtts;
    Mpts = 1UL << LogMpts;

    Adapter->MttBitmap = 0;

    CmptSize = Mlx4CapLow16(Adapter, MLX4_DEVCAP_SZ_CMPT_SRQC);
    CmptStride = (ULONG64)CmptSize << MLX4_CMPT_TYPE_SHIFT;

    RtlZeroMemory(Adapter->Icm, sizeof(Adapter->Icm));
    Adapter->Icm[0].Size = ROUND_TO_PAGES(CmptSize * Qps);
    Adapter->Icm[1].Base = CmptStride;
    Adapter->Icm[1].Size = ROUND_TO_PAGES(CmptSize * Srqs);
    Adapter->Icm[2].Base = CmptStride * 2;
    Adapter->Icm[2].Size = ROUND_TO_PAGES(CmptSize * Cqs);
    Adapter->Icm[3].Base = CmptStride * 3;
    Adapter->Icm[3].Size = ROUND_TO_PAGES(CmptSize * Eqs);
    Adapter->Icm[4].Base = CmptStride * 4;

    Cursor = Adapter->Icm[4].Base;
    Mlx4SetTableBase(MLX4_INIT_HCA_QPC,
                     Mlx4PlaceTable(&Cursor, Mlx4CapLow16(Adapter, MLX4_DEVCAP_SZ_QPC) * Qps),
                     LogQps);
    Mlx4SetTableBase(MLX4_INIT_HCA_ALTC,
                     Mlx4PlaceTable(&Cursor, Mlx4CapLow16(Adapter, MLX4_DEVCAP_SZ_ALTC_AUXC) * Qps),
                     0);
    Mlx4SetTableBase(MLX4_INIT_HCA_AUXC,
                     Mlx4PlaceTable(&Cursor, Mlx4CapHigh16(Adapter, MLX4_DEVCAP_SZ_ALTC_AUXC) * Qps),
                     0);
    Mlx4SetTableBase(MLX4_INIT_HCA_SRQC,
                     Mlx4PlaceTable(&Cursor, Mlx4CapHigh16(Adapter, MLX4_DEVCAP_SZ_CMPT_SRQC) * Srqs),
                     LogSrqs);
    Mlx4SetTableBase(MLX4_INIT_HCA_CQC,
                     Mlx4PlaceTable(&Cursor, Mlx4CapLow16(Adapter, MLX4_DEVCAP_SZ_CQC_EQC) * Cqs),
                     LogCqs);
    Mlx4SetTableBase(MLX4_INIT_HCA_EQC,
                     Mlx4PlaceTable(&Cursor, Mlx4CapHigh16(Adapter, MLX4_DEVCAP_SZ_CQC_EQC) * Eqs),
                     LogEqs);
    Mlx4SetTableBase(MLX4_INIT_HCA_MTT,
                     Mlx4PlaceTable(&Cursor, Mlx4CapHigh16(Adapter, MLX4_DEVCAP_SZ_DMPT_MTT) * Mtts),
                     0);
    Mlx4SetTableBase(MLX4_INIT_HCA_DMPT,
                     Mlx4PlaceTable(&Cursor, Mlx4CapLow16(Adapter, MLX4_DEVCAP_SZ_DMPT_MTT) * Mpts),
                     0);
    Mlx4InitHcaBlock[MLX4_INIT_HCA_DMPT_SZ] |= LogMpts & 0x3F;

    McBase = (Cursor + MLX4_ICM_MC_ALIGN - 1) & ~((ULONG64)MLX4_ICM_MC_ALIGN - 1);
    Mlx4SetTableBase(MLX4_INIT_HCA_MC, McBase, 0);
    Mlx4InitHcaBlock[MLX4_INIT_HCA_MC_ENTRY_SZ] |= MLX4_LOG_MC_ENTRY_SIZE;
    Mlx4InitHcaBlock[MLX4_INIT_HCA_MC_HASH_SZ] |= MLX4_LOG_MC_HASH_SIZE;
    Mlx4InitHcaBlock[MLX4_INIT_HCA_MC_TABLE_SZ] |= MLX4_LOG_MC_TABLE_SIZE;
    Adapter->Icm[4].Size = McBase - Adapter->Icm[4].Base + MLX4_ICM_MC_ALIGN;

    RtlZeroMemory(Adapter->IcmArea, sizeof(Adapter->IcmArea));

    IcmSize = MLX4_ICM_VIRTUAL_SIZE;
    if (!Mlx4Command(Adapter, &Mlx4CmdSetIcmSize, 0, &IcmSize, sizeof(IcmSize), 0, &AuxPages, sizeof(AuxPages)))
        return MlxFail(L"SET_ICM_SIZE cmd failed.");

    if (AuxPages > MLX4_ICM_AUX_MAX_PAGES)
        return FALSE;

    if (!Mlx4MapPages(Adapter, Adapter->IcmAuxArea, (ULONG)AuxPages, 0, &Mlx4CmdMapIcmAux))
        return MlxFail(L"couldn't map icm aux memory to card.");

    Area = Adapter->IcmArea;
    for (Index = 0; Index < MLX4_ICM_TABLES; Index++)
    {
        Pages = (ULONG)BYTES_TO_PAGES(Adapter->Icm[Index].Size);
        if (!Mlx4MapPages(Adapter, Area, Pages, Adapter->Icm[Index].Base, &Mlx4CmdMapIcm))
            return MlxFail(L"couldn't map icm memory to card.");

        Area += Adapter->Icm[Index].Size;
    }

    if (!Mlx4Command(Adapter, &Mlx4CmdInitHca, 0, Mlx4InitHcaBlock, sizeof(Mlx4InitHcaBlock), 0, NULL, 0))
        return MlxFail(L"INIT_HCA cmd failed.");

    return TRUE;
}

static
BOOLEAN
Mlx4CreateMpt(
    _In_ PMLX4_ADAPTER Adapter)
{
    ULONG Mpt[MLX4_MPT_SIZE / sizeof(ULONG)];
    ULONG Index = Mlx4MptIndex(Adapter);

    RtlZeroMemory(Mpt, sizeof(Mpt));
    Mpt[0] = MLX4_MPT_ACCESS;
    Mpt[2] = ((ULONG)MLX4_MPT_KEY_PREFIX << 24) | Index;
    Mpt[3] = MLX4_PD;
    Mpt[MLX4_MPT_LEN64_DWORD] = MLX4_MPT_LEN64;

    return Mlx4Command(Adapter, &Mlx4CmdSw2HwMpt, 0, Mpt, sizeof(Mpt), Index, NULL, 0);
}

/* Fills a ring of 32 byte entries with software owned ones */
static
VOID
Mlx4ResetRing(
    _Out_writes_bytes_(Entries * MLX4_CQ_ENTRY_SIZE) PUCHAR Ring,
    _In_ ULONG Entries)
{
    ULONG Entry[MLX4_CQ_ENTRY_SIZE / sizeof(ULONG)];
    ULONG Index;

    RtlZeroMemory(Entry, sizeof(Entry));
    Entry[7] = MLX4_OWNER_BIT;

    for (Index = 0; Index < Entries; Index++)
    {
        MlxCopySwapped(Ring + (Index * MLX4_CQ_ENTRY_SIZE), Entry, sizeof(Entry));
        KeMemoryBarrier();
    }
}

static
BOOLEAN
Mlx4CreateEq(
    _In_ PMLX4_ADAPTER Adapter)
{
    ULONG Context[MLX4_QUEUE_CONTEXT_SIZE / sizeof(ULONG)];
    ULONG64 EventMask;
    ULONG64 MttBase;
    ULONG PageOffset;

    RtlZeroMemory(Context, sizeof(Context));
    Mlx4ResetRing(Adapter->Eq, MLX4_EQ_ENTRIES);

    if (!Mlx4WriteMtt(Adapter, Adapter->Eq, MLX4_EQ_ENTRIES * MLX4_CQ_ENTRY_SIZE, &MttBase, &PageOffset))
        return MlxFail(L"couldn't put event queue entries in mtt.");

    Context[0] = MLX4_STATE_FIRED | MLX4_EQ_OVERRUN_IGNORE;
    Context[2] = PageOffset & MLX4_CTX_PAGE_OFFSET_MASK;
    Context[3] = MLX4_EQ_LOG_SIZE << MLX4_CTX_LOG_SIZE_SHIFT;
    Context[6] = (ULONG)(MttBase >> 32) & 0xFF;
    Context[7] = (ULONG)MttBase & ~7UL;

    if (!Mlx4Command(Adapter, &Mlx4CmdSw2HwEq, 0, Context, sizeof(Context), Adapter->Eqn, NULL, 0))
        return MlxFail(L"SW2HW_EQ cmd failed.");

    EventMask = MLX4_MAP_EQ_ALL_EVENTS;
    if (!Mlx4Command(Adapter, &Mlx4CmdMapEq, 0, &EventMask, sizeof(EventMask), Adapter->Eqn, NULL, 0))
        return MlxFail(L"MAP_EQ cmd failed.");

    return TRUE;
}

static
BOOLEAN
Mlx4CreateCq(
    _In_ PMLX4_ADAPTER Adapter)
{
    ULONG Context[MLX4_QUEUE_CONTEXT_SIZE / sizeof(ULONG)];
    PHYSICAL_ADDRESS Doorbell;
    ULONG64 MttBase;
    ULONG PageOffset;

    RtlZeroMemory(Context, sizeof(Context));
    Mlx4ResetRing(&Adapter->Cq[0][0], MLX4_CQ_ENTRIES);

    RtlZeroMemory(Adapter->CqDoorbell, sizeof(Adapter->CqDoorbell));
    KeMemoryBarrier();

    if (!Mlx4WriteMtt(Adapter, Adapter->Cq, sizeof(Adapter->Cq), &MttBase, &PageOffset))
        return MlxFail(L"couldn't put completion queue entries in mtt.");

    Doorbell = KdGetPhysicalAddress(Adapter->CqDoorbell);
    Context[0] = MLX4_STATE_FIRED;
    Context[2] = PageOffset & MLX4_CTX_PAGE_OFFSET_MASK;
    Context[3] = (MLX4_CQ_LOG_SIZE << MLX4_CTX_LOG_SIZE_SHIFT) | MLX4_UAR_INDEX;
    Context[5] = Adapter->Eqn & MLX4_CTX_EQN_MASK;
    Context[6] = (ULONG)(MttBase >> 32) & 0xFF;
    Context[7] = (ULONG)MttBase & ~7UL;
    Context[14] = Doorbell.HighPart;
    Context[15] = Doorbell.LowPart & ~7UL;

    if (!Mlx4Command(Adapter, &Mlx4CmdSw2HwCq, 0, Context, sizeof(Context), Adapter->Cqn, NULL, 0))
        return MlxFail(L"SW2HW_CQ cmd failed.");

    Adapter->CqConsumer = 0;
    Adapter->CqOwner = 1;
    return TRUE;
}

/**
 * @brief Prepares the send ring and moves the QP from reset to init.
 */
static
BOOLEAN
Mlx4StartQp(
    _In_ PMLX4_ADAPTER Adapter)
{
    ULONG Context[MLX4_QP_MAILBOX_SIZE / sizeof(ULONG)];
    ULONG Wqe[MLX4_SQ_ENTRY_SIZE / sizeof(ULONG)];
    PHYSICAL_ADDRESS Doorbell;
    ULONG64 MttBase;
    ULONG PageOffset;
    ULONG Index;

    Mlx4Stats.SendCompletion = 0;
    RtlFillMemory(Wqe, sizeof(Wqe), 0xFF);
    for (Index = 0; Index < MLX4_SQ_ENTRIES; Index++)
    {
        Mlx4Stats.SendCompletions[Index] = 0;
        Mlx4WriteTxState(Adapter, Index, MLX4_TX_FREE);
        Mlx4WriteSqe(Adapter, Index, Wqe);
    }

    RtlZeroMemory(Context, sizeof(Context));
    RtlZeroMemory(Adapter->Rq, sizeof(Adapter->Rq));
    Adapter->RqDoorbell = 0;

    /* One registration covers the send ring and the receive ring after it */
    if (!Mlx4WriteMtt(Adapter, Adapter->Sq, sizeof(Adapter->Sq) + sizeof(Adapter->Rq), &MttBase, &PageOffset))
        return MlxFail(L"couldn't put worker queue entries in mtt.");

    Doorbell = KdGetPhysicalAddress(&Adapter->RqDoorbell);
    Context[MLX4_QPC(MLX4_QPC_FLAGS)] = MLX4_QP_STATE_FLAGS;
    Context[MLX4_QPC(MLX4_QPC_PD)] = MLX4_PD;
    Context[MLX4_QPC(MLX4_QPC_MTU_SIZES)] = MLX4_QP_SIZES;
    Context[MLX4_QPC(MLX4_QPC_USR_PAGE)] = MLX4_UAR_INDEX;
    Context[MLX4_QPC(MLX4_QPC_CQN_SEND)] = Adapter->Cqn & MLX4_QPN_MASK;
    Context[MLX4_QPC(MLX4_QPC_PAGE_OFFSET)] = PageOffset & MLX4_QP_PAGE_OFFSET_MASK;
    Context[MLX4_QPC(MLX4_QPC_CQN_RECV)] = Adapter->Cqn & MLX4_QPN_MASK;
    Context[MLX4_QPC(MLX4_QPC_DB_RECORD)] = Doorbell.HighPart;
    Context[MLX4_QPC(MLX4_QPC_DB_RECORD) + 1] = Doorbell.LowPart & ~3UL;
    Context[MLX4_QPC(MLX4_QPC_MTT_BASE)] = (ULONG)(MttBase >> 32) & 0xFF;
    Context[MLX4_QPC(MLX4_QPC_MTT_BASE) + 1] = (ULONG)MttBase & MLX4_QP_MTT_LOW_MASK;

    if (!Mlx4Command(Adapter, &Mlx4CmdRst2InitQp, 0, Context, sizeof(Context), Adapter->Qpn, NULL, 0))
        return MlxFail(L"RST2INIT_QP cmd failed.");

    return TRUE;
}

/**
 * @brief Posts every receive buffer and publishes them through the doorbell record.
 */
static
VOID
Mlx4FillReceiveQueue(
    _In_ PMLX4_ADAPTER Adapter)
{
    PHYSICAL_ADDRESS Address;
    ULONG Wqe[MLX4_RQ_ENTRY_SIZE / sizeof(ULONG)];
    ULONG LocalKey = Mlx4LocalKey(Adapter);
    ULONG Doorbell;
    ULONG Index;

    Mlx4Stats.ReceiveCompletion = 0;
    for (Index = 0; Index < MLX4_RQ_ENTRIES; Index++)
    {
        Mlx4Stats.ReceiveCompletions[Index] = 0;
        Adapter->RxLength[Index] = MLX4_RX_EMPTY;

        Address = KdGetPhysicalAddress(Adapter->RxBuffer[Index]);
        Wqe[0] = MLX4_RX_FRAME_SIZE;
        Wqe[1] = LocalKey;
        Wqe[2] = Address.HighPart;
        Wqe[3] = Address.LowPart;
        MlxCopySwapped(Adapter->Rq[Index], Wqe, sizeof(Wqe));
        KeMemoryBarrier();
    }

    Doorbell = MLX4_RQ_ENTRIES;
    MlxCopySwapped(&Adapter->RqDoorbell, &Doorbell, sizeof(Doorbell));
    KeMemoryBarrier();
}

static
BOOLEAN
Mlx4FinishQp(
    _In_ PMLX4_ADAPTER Adapter,
    _In_ ULONG Port)
{
    ULONG Context[MLX4_QP_MAILBOX_SIZE / sizeof(ULONG)];

    RtlZeroMemory(Context, sizeof(Context));
    Context[MLX4_QPC(MLX4_QPC_MTU_SIZES)] = MLX4_QP_MTU_MSGMAX;
    Context[MLX4_QPC(MLX4_QPC_ACKTO)] = MLX4_QP_ACKTO;
    Context[MLX4_QPC(MLX4_QPC_SCHED_QUEUE)] = (MLX4_QP_SCHED_QUEUE | ((Port - 1) << 6)) << 24;

    if (!Mlx4Command(Adapter, &Mlx4CmdInit2RtrQp, 0, Context, sizeof(Context), Adapter->Qpn, NULL, 0))
        return MlxFail(L"INIT2RTR_QP cmd failed.");

    RtlZeroMemory(Context, sizeof(Context));
    if (!Mlx4Command(Adapter, &Mlx4CmdRtr2RtsQp, 0, Context, sizeof(Context), Adapter->Qpn, NULL, 0))
        return MlxFail(L"RTR2RTS_QP cmd failed.");

    Mlx4FillReceiveQueue(Adapter);
    return TRUE;
}

static
BOOLEAN
Mlx4QueryPort(
    _In_ PMLX4_ADAPTER Adapter,
    _In_ ULONG Port,
    _Out_writes_(MLX4_QUERY_PORT_SIZE / sizeof(ULONG)) PULONG Info)
{
    RtlZeroMemory(Info, MLX4_QUERY_PORT_SIZE);
    return Mlx4Command(Adapter, &Mlx4CmdQueryPort, 0, NULL, 0, Port, Info, MLX4_QUERY_PORT_SIZE);
}

/**
 * @brief Sets the MTU and the MAC table of an Ethernet port and brings it up.
 *
 * @return FALSE without an error string when the port is not usable Ethernet.
 */
static
BOOLEAN
Mlx4InitPort(
    _In_ PMLX4_ADAPTER Adapter,
    _In_ ULONG Port)
{
    ULONG Info[MLX4_QUERY_PORT_SIZE / sizeof(ULONG)];

    if (!Mlx4QueryPort(Adapter, Port, Info))
        return MlxFail(L"QUERY_PORT cmd failed.");

    if (!(Info[0] & MLX4_PORT_ETHERNET) || (Info[0] & MLX4_PORT_MTU_MASK) < MLX4_RX_FRAME_SIZE)
        return FALSE;

    RtlZeroMemory(Mlx4PortBlock, sizeof(Mlx4PortBlock));
    Mlx4PortBlock[0] = MLX4_SET_PORT_MTU_VALID;
    Mlx4PortBlock[1] = MLX4_RX_FRAME_SIZE;
    if (!Mlx4Command(Adapter, &Mlx4CmdSetPort, MLX4_SET_PORT_OPMOD, Mlx4PortBlock, sizeof(Mlx4PortBlock),
                     Port | MLX4_SET_PORT_GENERAL, NULL, 0))
    {
        return MlxFail(L"Setting the MTU failed.");
    }

    RtlZeroMemory(Mlx4PortBlock, sizeof(Mlx4PortBlock));
    Mlx4PortBlock[0] = MLX4_MAC_VALID | (Info[MLX4_PORT_MAC_HIGH] & 0xFFFF);
    Mlx4PortBlock[1] = Info[MLX4_PORT_MAC_LOW];
    if (!Mlx4Command(Adapter, &Mlx4CmdSetPort, MLX4_SET_PORT_OPMOD, Mlx4PortBlock, sizeof(Mlx4PortBlock),
                     Port | MLX4_SET_PORT_MAC_TABLE, NULL, 0))
    {
        return MlxFail(L"mac table SET_PORT cmd failed.");
    }

    if (!Mlx4Command(Adapter, &Mlx4CmdInitPort, 0, NULL, 0, Port, NULL, 0))
        return MlxFail(L"INIT_PORT cmd failed.");

    return TRUE;
}

static
BOOLEAN
Mlx4PortIsUp(
    _In_ PMLX4_ADAPTER Adapter,
    _In_ ULONG Port)
{
    ULONG Info[MLX4_QUERY_PORT_SIZE / sizeof(ULONG)];

    if (!Mlx4QueryPort(Adapter, Port, Info))
        return MlxFail(L"QUERY_PORT cmd failed.");

    return (Info[0] & MLX4_PORT_LINK_UP) != 0;
}

/**
 * @brief Waits up to ten seconds for a link on the first two ports.
 *
 * Port 1 wins as soon as it is up. Otherwise the highest port seen up by
 * the end of the wait is used.
 *
 * @return The port number, zero when none came up.
 */
static
ULONG
Mlx4FindLivePort(
    _In_ PMLX4_ADAPTER Adapter,
    _In_ ULONG Ports)
{
    BOOLEAN Up[MLX4_MAX_PORTS + 1];
    ULONG Count = min(Ports, MLX4_MAX_PORTS);
    ULONG Tries;
    ULONG Port;

    RtlZeroMemory(Up, sizeof(Up));
    for (Tries = 0; Tries < MLX4_PORT_POLL_COUNT; Tries++)
    {
        for (Port = 1; Port <= Count; Port++)
        {
            if (!Up[Port])
                Up[Port] = Mlx4PortIsUp(Adapter, Port);
            else if (Port == 1)
                return Port;
        }

        KeStallExecutionProcessor(MLX4_PORT_POLL_US);
    }

    for (Port = Count; Port >= 1; Port--)
    {
        if (Up[Port])
            break;
    }

    return Port;
}

/**
 * @brief Steers frames for one MAC on a port to our QP.
 *
 * @param[in] Unicast
 * TRUE for the port's own address, FALSE for the broadcast entry.
 */
static
BOOLEAN
Mlx4AddSteering(
    _In_ PMLX4_ADAPTER Adapter,
    _In_ ULONG Port,
    _In_ USHORT MacHigh,
    _In_ ULONG MacLow,
    _In_ BOOLEAN Unicast)
{
    ULONG Entry[MLX4_MGM_SIZE / sizeof(ULONG)];
    ULONG64 Hash = 0;

    RtlZeroMemory(Entry, sizeof(Entry));
    Entry[MLX4_MGM_GID + 1] = (Port << MLX4_STEER_PORT_SHIFT) | (Unicast ? MLX4_STEER_UNICAST : 0);
    Entry[MLX4_MGM_GID + 2] = MacHigh;
    Entry[MLX4_MGM_GID + 3] = MacLow;
    Entry[MLX4_MGM_MEMBERS_DWORD] = MLX4_MGM_ETHERNET;

    if (!Mlx4Command(Adapter, &Mlx4CmdMgidHash, MLX4_MGID_HASH_OPMOD, &Entry[MLX4_MGM_GID], 4 * sizeof(ULONG),
                     0, &Hash, sizeof(Hash)))
    {
        return MlxFail(L"MGID_HASH cmd failed.");
    }

    Entry[MLX4_MGM_MEMBERS_DWORD] |= MLX4_MGM_MEMBERS;
    Entry[MLX4_MGM_QP] = Adapter->Qpn & MLX4_QPN_MASK;

    if (!Mlx4Command(Adapter, &Mlx4CmdWriteMcg, 0, Entry, sizeof(Entry), (USHORT)Hash, NULL, 0))
        return MlxFail(L"WRITE_MCG cmd failed.");

    return TRUE;
}

static
BOOLEAN
Mlx4AddDefaultSteering(
    _In_ PMLX4_ADAPTER Adapter,
    _In_ ULONG Port,
    _In_ BOOLEAN Unicast)
{
    ULONG Entry[MLX4_MGM_SIZE / sizeof(ULONG)];
    ULONG Modifier;

    RtlZeroMemory(Entry, sizeof(Entry));
    Entry[MLX4_MGM_MEMBERS_DWORD] = MLX4_MGM_MEMBERS;
    Entry[MLX4_MGM_QP] = Adapter->Qpn & MLX4_QPN_MASK;
    Modifier = (Port << MLX4_STEER_PORT_SHIFT) | (Unicast ? MLX4_STEER_UNICAST : 0);

    if (!Mlx4Command(Adapter, &Mlx4CmdWriteMcg, MLX4_WRITE_MCG_DEFAULT, Entry, sizeof(Entry), Modifier, NULL, 0))
        return MlxFail(L"WRITE_MCG cmd failed.");

    return TRUE;
}

static
BOOLEAN
Mlx4SetupSteering(
    _In_ PMLX4_ADAPTER Adapter,
    _In_ ULONG Port)
{
    ULONG Info[MLX4_QUERY_PORT_SIZE / sizeof(ULONG)];

    if (!Mlx4QueryPort(Adapter, Port, Info))
        return MlxFail(L"QUERY_PORT cmd failed.");

    if (!Mlx4AddSteering(Adapter, Port, (USHORT)Info[MLX4_PORT_MAC_HIGH], Info[MLX4_PORT_MAC_LOW], TRUE))
        return MlxFail(L"couldn't add unicast steering.");

    if (!Mlx4AddSteering(Adapter, Port, 0xFFFF, 0xFFFFFFFF, FALSE))
        return MlxFail(L"couldn't add multicast steering.");

    if (!Mlx4AddDefaultSteering(Adapter, Port, TRUE))
        return MlxFail(L"couldn't add unicast default steering.");

    if (!Mlx4AddDefaultSteering(Adapter, Port, FALSE))
        return MlxFail(L"couldn't add multicast default steering.");

    return TRUE;
}

static
ULONG
Mlx4LinkSpeed(
    _In_ ULONG SpeedInfo)
{
    if (((SpeedInfo >> 16) & 0xFF) == 0x0F)
        return 1000;

    switch ((SpeedInfo >> 16) & 0x6B)
    {
        case 0x02:
            return 1000;
        case 0x08:
            return 20000;
        case 0x20:
            return 56000;
        case 0x40:
            return 40000;
        default:
            return 10000;
    }
}

static
BOOLEAN
Mlx4ReportPort(
    _In_ PMLX4_ADAPTER Adapter,
    _In_ ULONG Port)
{
    PKDNET_SHARED_DATA KdNet = Adapter->KdNet;
    ULONG Info[MLX4_QUERY_PORT_SIZE / sizeof(ULONG)];
    ULONG Index;

    if (!Mlx4QueryPort(Adapter, Port, Info))
        return FALSE;

    for (Index = 0; Index < 2; Index++)
        KdNet->TargetMacAddress[Index] = (UCHAR)(Info[MLX4_PORT_MAC_HIGH] >> (8 * (1 - Index)));

    for (Index = 0; Index < 4; Index++)
        KdNet->TargetMacAddress[2 + Index] = (UCHAR)(Info[MLX4_PORT_MAC_LOW] >> (8 * (3 - Index)));

    KdNet->LinkSpeed = Mlx4LinkSpeed(Info[MLX4_PORT_SPEED]);
    KdNet->LinkDuplex = 1;
    return TRUE;
}

static
VOID
Mlx4AttachUar(
    _In_ PMLX4_ADAPTER Adapter)
{
    PDEBUG_DEVICE_ADDRESS Bar = &Adapter->KdNet->Device->BaseAddress[MLX4_UAR_BAR];

    if (Bar->Valid && Bar->Type == CmResourceTypeMemory && Bar->TranslatedAddress != NULL)
        Adapter->Uar = Bar->TranslatedAddress;
}

/* ConnectX-3 and ConnectX-3 Pro device IDs, physical and virtual functions */
static const USHORT Mlx4DeviceIds[] =
{
    0x1000, 0x1001, 0x1002, 0x1003, 0x1004, 0x1005, 0x1006, 0x1007, 0x1008,
    0x1009, 0x100A, 0x100B, 0x100C, 0x100D, 0x100E, 0x100F, 0x1010, 0x6340,
    0x6341, 0x634A, 0x634B, 0x6354, 0x6368, 0x6369, 0x6372, 0x6732, 0x6733,
    0x673C, 0x673D, 0x6746, 0x6750, 0x6751, 0x675A, 0x6764, 0x6765, 0x676E,
    0x6778
};

static
BOOLEAN
Mlx4IsKnownDevice(
    _In_ USHORT DeviceId)
{
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(Mlx4DeviceIds); Index++)
    {
        if (Mlx4DeviceIds[Index] == DeviceId)
            return TRUE;
    }

    return FALSE;
}

static
BOOLEAN
Mlx4BringUp(
    _In_ PMLX4_ADAPTER Adapter)
{
    ULONG Ports;
    ULONG Port;

    if (!Mlx4AttachHcr(Adapter))
        return MlxFail(L"Could not initialize cmd module.");

    Mlx4AttachUar(Adapter);
    Mlx4EnablePci(Adapter);
    Mlx4ResetDevice(Adapter);

    if (!Mlx4StartFirmware(Adapter))
        return MlxFail(L"Could not start firmware on card.");

    RtlZeroMemory(Adapter->DevCap, sizeof(Adapter->DevCap));
    if (!Mlx4Command(Adapter, &Mlx4CmdQueryDevCap, 0, NULL, 0, 0, Adapter->DevCap, sizeof(Adapter->DevCap)))
        return MlxFail(L"Could not query device capabilities.");

    if (!Mlx4SetupIcm(Adapter))
        return MlxFail(L"Could not set up ICM.");

    if (!Mlx4CreateMpt(Adapter))
        return MlxFail(L"Could not set up MPT.");

    if (!Mlx4CreateEq(Adapter))
        return MlxFail(L"Could not create event queue.");

    if (!Mlx4CreateCq(Adapter))
        return MlxFail(L"Could not create completion queue.");

    if (!Mlx4StartQp(Adapter))
        return MlxFail(L"Could not start creating queue pair.");

    Ports = Mlx4PortCount(Adapter);
    if (Ports == 0)
        return MlxFail(L"No ports available to use for KDNET.");

    for (Port = 1; Port <= Ports; Port++)
    {
        if (!Mlx4InitPort(Adapter, Port))
            return MlxFail(L"Could not initialize port.");
    }

    Port = Mlx4FindLivePort(Adapter, Ports);
    if (Port == 0)
        return MlxFail(L"Could not find a live port. Is the cable plugged in?");

    if (!Mlx4FinishQp(Adapter, Port))
        return MlxFail(L"Could not finish creating qp.");

    if (!Mlx4SetupSteering(Adapter, Port))
        return MlxFail(L"Could not set up steering.");

    if (!Mlx4ReportPort(Adapter, Port))
        return MlxFail(L"Could not set KDNET MAC address and link speed.");

    return TRUE;
}

NTSTATUS
NTAPI
Mlx4InitializeController(
    _In_ PKDNET_SHARED_DATA KdNet)
{
    PMLX4_ADAPTER Adapter = KdNet->Hardware;

    KdNetErrorString = NULL;
    Adapter->KdNet = KdNet;

    if (KdNet->Device->VendorID != MLX_PCI_VENDOR_ID)
    {
        MlxFail(L"Not a Mellanox device.");
        return STATUS_UNSUCCESSFUL;
    }

    if (!Mlx4IsKnownDevice(KdNet->Device->DeviceID))
    {
        MlxFail(L"This Mellanox device is not supported.");
        return STATUS_UNSUCCESSFUL;
    }

    if (!Mlx4BringUp(Adapter))
        return STATUS_UNSUCCESSFUL;

    return STATUS_SUCCESS;
}

VOID
NTAPI
Mlx4ShutdownController(
    _In_ PVOID Context)
{
    PMLX4_ADAPTER Adapter = Context;
    ULONG64 EventMask;
    ULONG Index;
    ULONG Port;

    for (Port = 1; Port <= Mlx4PortCount(Adapter); Port++)
        Mlx4Command(Adapter, &Mlx4CmdClosePort, 0, NULL, 0, Port, NULL, 0);

    Mlx4Command(Adapter, &Mlx4Cmd2RstQp, MLX4_2RST_OPMOD, NULL, 0, Adapter->Qpn, NULL, 0);
    Mlx4Command(Adapter, &Mlx4CmdHw2SwCq, 0, NULL, 0, Adapter->Cqn, NULL, 0);

    EventMask = MLX4_MAP_EQ_ALL_EVENTS;
    Mlx4Command(Adapter, &Mlx4CmdMapEq, 0, &EventMask, sizeof(EventMask),
                Adapter->Eqn | MLX4_MAP_EQ_UNMAP, NULL, 0);
    Mlx4Command(Adapter, &Mlx4CmdHw2SwEq, MLX4_HW2SW_EQ_OPMOD, NULL, 0, Adapter->Eqn, NULL, 0);
    Mlx4Command(Adapter, &Mlx4CmdCloseHca, 0, NULL, 0, 0, NULL, 0);

    for (Index = 0; Index < MLX4_ICM_TABLES; Index++)
    {
        Mlx4Command(Adapter, &Mlx4CmdUnmapIcm, 0, &Adapter->Icm[Index].Base, sizeof(ULONG64),
                    (ULONG)BYTES_TO_PAGES(Adapter->Icm[Index].Size), NULL, 0);
    }

    Mlx4Command(Adapter, &Mlx4CmdUnmapIcmAux, 0, NULL, 0, 0, NULL, 0);
    Mlx4Command(Adapter, &Mlx4CmdUnmapFa, 0, NULL, 0, 0, NULL, 0);
    Mlx4ResetDevice(Adapter);
}

/**
 * @brief Drains the completion queue into the per-slot receive and send state.
 *
 * Receive slots get their frame length (zero for an errored frame), send slots
 * go back to free.
 */
static
VOID
Mlx4ServiceCq(
    _In_ PMLX4_ADAPTER Adapter)
{
    ULONG Cqe[MLX4_CQ_ENTRY_SIZE / sizeof(ULONG)];
    ULONG Doorbell[2];
    PULONG Entry;
    ULONG Opcode;
    ULONG Counter;
    ULONG Slot;
    USHORT Length;
    USHORT State;

    for (;;)
    {
        Entry = (PULONG)Adapter->Cq[Adapter->CqConsumer];
        MlxCopySwapped(&Cqe[7], &Entry[7], sizeof(ULONG));
        KeMemoryBarrier();
        MlxCopySwapped(Cqe, Entry, 7 * sizeof(ULONG));

        if (((Cqe[7] & MLX4_OWNER_BIT) != 0) == Adapter->CqOwner)
            break;

        Opcode = Cqe[7] & MLX4_CQE_OPCODE_MASK;
        Counter = Cqe[6] >> 16;

        if (Cqe[7] & MLX4_CQE_IS_SEND)
        {
            Mlx4Stats.SendCompletion++;
            Slot = Counter & (MLX4_SQ_ENTRIES - 1);
            State = Mlx4ReadTxState(Adapter, Slot);
            if (Opcode == MLX4_CQE_OPCODE_ERROR)
                Mlx4Stats.SendErrors++;

            if (State == MLX4_TX_WAITING && Opcode == MLX4_CQE_OPCODE_ERROR)
                Mlx4WriteTxState(Adapter, Slot, MLX4_TX_FAILED);
            else
                Mlx4WriteTxState(Adapter, Slot, MLX4_TX_FREE);

            Mlx4Stats.SendCompletions[Slot]++;
        }
        else
        {
            Mlx4Stats.ReceiveCompletion++;
            Slot = Counter & (MLX4_RQ_ENTRIES - 1);
            if (Opcode == MLX4_CQE_OPCODE_ERROR)
            {
                Mlx4Stats.ReceiveErrors++;
                Length = 0;
            }
            else
            {
                Length = (USHORT)Cqe[5];
                if (Length > MLX4_RX_FRAME_SIZE)
                {
                    Mlx4Stats.ReceiveLengthPegged++;
                    Length = MLX4_RX_FRAME_SIZE;
                }
            }

            Adapter->RxLength[Slot] = Length;
            Mlx4Stats.ReceiveCompletions[Slot]++;
        }

        if (++Adapter->CqConsumer >= MLX4_CQ_ENTRIES)
        {
            Adapter->CqConsumer = 0;
            Adapter->CqOwner ^= 1;
        }

        /* The consumer index in the doorbell record is 24 bits wide */
        MlxCopySwapped(Doorbell, Adapter->CqDoorbell, sizeof(Doorbell));
        Doorbell[0] = (Doorbell[0] & 0xFF000000) | ((Doorbell[0] + 1) & 0xFFFFFF);
        MlxCopySwapped(Adapter->CqDoorbell, Doorbell, sizeof(Doorbell));
        KeMemoryBarrier();
    }
}

NTSTATUS
NTAPI
Mlx4GetTxPacket(
    _In_ PVOID Context,
    _Out_ PULONG Handle)
{
    PMLX4_ADAPTER Adapter = Context;
    ULONG Index;

    Mlx4Stats.GetTxPacket++;
    Mlx4ServiceCq(Adapter);

    /* Keep a few slots of distance to the card */
    Index = Adapter->TxProducer;
    if (Mlx4ReadTxState(Adapter, Index) != MLX4_TX_FREE ||
        Mlx4ReadTxState(Adapter, (Index + MLX4_TX_LOOKAHEAD) % MLX4_SQ_ENTRIES) != MLX4_TX_FREE)
    {
        Mlx4Stats.NoTxPacketsAvailable++;
        return STATUS_IO_TIMEOUT;
    }

    Adapter->TxProducer = (Index + 1 < MLX4_SQ_ENTRIES) ? Index + 1 : 0;
    *Handle = Index | TRANSMIT_HANDLE;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
Mlx4SendTxPacket(
    _In_ PVOID Context,
    _In_ ULONG Handle,
    _In_ ULONG Length)
{
    PMLX4_ADAPTER Adapter = Context;
    ULONG Wqe[MLX4_SQ_ENTRY_SIZE / sizeof(ULONG)];
    ULONG Index = MLX_HANDLE_INDEX(Handle);
    PUCHAR Frame = Adapter->TxBuffer[Index];
    PHYSICAL_ADDRESS Address;
    ULONG Owner;

    Mlx4Stats.SendTxPacket++;

    /* The owner bit flips each time the slot is handed to the card */
    MlxCopySwapped(Wqe, Adapter->Sq[Index], sizeof(Wqe));
    Owner = Wqe[0] & MLX4_WQE_OWNER;

    RtlZeroMemory(Wqe, sizeof(Wqe));
    Wqe[0] = (Owner ? 0 : MLX4_WQE_OWNER) | MLX4_WQE_OPCODE_SEND;
    Wqe[1] = MLX4_WQE_SEND_DS;

    /* The destination MAC rides along for loopback filtering */
    Wqe[2] = ((ULONG)Frame[4] << 16) | ((ULONG)Frame[5] << 24) | MLX4_WQE_SEND_FLAGS;
    Wqe[3] = Frame[0] | ((ULONG)Frame[1] << 8) | ((ULONG)Frame[2] << 16) | ((ULONG)Frame[3] << 24);

    Wqe[4] = Length & 0x7FFFFFFF;
    Wqe[5] = Mlx4LocalKey(Adapter);
    Address = KdGetPhysicalAddress(Frame);
    Wqe[6] = Address.HighPart;
    Wqe[7] = Address.LowPart;

    Mlx4WriteTxState(Adapter, Index, MLX4_TX_BUSY);
    Mlx4WriteSqe(Adapter, Index, Wqe);

    WRITE_REGISTER_ULONG((PULONG)(Adapter->Uar + MLX4_UAR_SEND_DOORBELL), RtlUlongByteSwap(Adapter->Qpn << 8));
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
Mlx4GetRxPacket(
    _In_ PVOID Context,
    _Out_ PULONG Handle,
    _Out_ PVOID *Packet,
    _Out_ PULONG Length)
{
    PMLX4_ADAPTER Adapter = Context;
    USHORT Size;
    ULONG Index;

    for (;;)
    {
        Mlx4Stats.GetRxPacket++;
        Mlx4ServiceCq(Adapter);

        Index = Adapter->RxConsumer;
        Size = Adapter->RxLength[Index];
        if (Size == MLX4_RX_EMPTY)
            return STATUS_IO_TIMEOUT;

        Adapter->RxConsumer = (Index + 1 < MLX4_RQ_ENTRIES) ? Index + 1 : 0;
        if (Size != 0)
            break;

        /* An errored frame, give the buffer straight back */
        Mlx4ReleaseRxPacket(Adapter, Index);
    }

    *Handle = Index;
    *Packet = Adapter->RxBuffer[Index];
    *Length = Size;
    return STATUS_SUCCESS;
}

VOID
NTAPI
Mlx4ReleaseRxPacket(
    _In_ PVOID Context,
    _In_ ULONG Handle)
{
    PMLX4_ADAPTER Adapter = Context;
    PHYSICAL_ADDRESS Address;
    ULONG Wqe[MLX4_RQ_ENTRY_SIZE / sizeof(ULONG)];
    ULONG Doorbell;

    if (Handle & HANDLE_FLAGS)
        return;

    Mlx4Stats.ReleaseRxPacket++;

    RtlZeroMemory(Adapter->RxBuffer[Handle], min(Adapter->RxLength[Handle], MLX_PACKET_SIZE));
    Adapter->RxLength[Handle] = MLX4_RX_EMPTY;

    MlxCopySwapped(Wqe, Adapter->Rq[Handle], sizeof(Wqe));
    Address = KdGetPhysicalAddress(Adapter->RxBuffer[Handle]);
    Wqe[2] = Address.HighPart;
    Wqe[3] = Address.LowPart;
    MlxCopySwapped(Adapter->Rq[Handle], Wqe, sizeof(Wqe));
    KeMemoryBarrier();

    /* Bump the 16 bit receive counter */
    MlxCopySwapped(&Doorbell, &Adapter->RqDoorbell, sizeof(Doorbell));
    Doorbell = (Doorbell & 0xFFFF0000) | ((Doorbell + 1) & 0xFFFF);
    MlxCopySwapped(&Adapter->RqDoorbell, &Doorbell, sizeof(Doorbell));
    KeMemoryBarrier();
}

PVOID
NTAPI
Mlx4GetPacketAddress(
    _In_ PVOID Context,
    _In_ ULONG Handle)
{
    PMLX4_ADAPTER Adapter = Context;

    if (Handle & TRANSMIT_HANDLE)
        return Adapter->TxBuffer[MLX_HANDLE_INDEX(Handle)];

    return Adapter->RxBuffer[MLX_HANDLE_INDEX(Handle)];
}

ULONG
NTAPI
Mlx4GetPacketLength(
    _In_ PVOID Context,
    _In_ ULONG Handle)
{
    PMLX4_ADAPTER Adapter = Context;

    if (Handle & TRANSMIT_HANDLE)
        return MLX4_FRAME_SIZE;

    return Adapter->RxLength[MLX_HANDLE_INDEX(Handle)];
}
