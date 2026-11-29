/*
 * PROJECT:     ReactOS Mellanox KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     ConnectX-4 initialization segment access through config space
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdmlx.h"

/* FUNCTIONS ******************************************************************/

static
ULONG
Mlx5ReadCap(
    _In_ PMLX5_GATEWAY Gateway,
    _In_ ULONG Offset)
{
    ULONG Value = 0;

    KdGetPciDataByOffset(Gateway->Bus, Gateway->Slot, &Value, Gateway->Cap + Offset, sizeof(Value));
    return Value;
}

static
VOID
Mlx5WriteCap(
    _In_ PMLX5_GATEWAY Gateway,
    _In_ ULONG Offset,
    _In_ ULONG Value)
{
    KdSetPciDataByOffset(Gateway->Bus, Gateway->Slot, &Value, Gateway->Cap + Offset, sizeof(Value));
}

/* Spins until the address register's flag bit reads as Expected */
static
VOID
Mlx5WaitFlag(
    _In_ PMLX5_GATEWAY Gateway,
    _In_ ULONG Expected)
{
    while ((Mlx5ReadCap(Gateway, MLX5_VSC_ADDRESS) & MLX5_VSC_FLAG) != Expected)
        KeStallExecutionProcessor(MLX5_VSC_FLAG_POLL_US);
}

/**
 * @brief Takes the gateway semaphore, retrying until the ticket sticks.
 */
static
VOID
Mlx5GatewayLock(
    _In_ PMLX5_GATEWAY Gateway)
{
    ULONG Ticket;

    for (;;)
    {
        if (Mlx5ReadCap(Gateway, MLX5_VSC_SEMAPHORE) != 0)
        {
            KeStallExecutionProcessor(MLX5_VSC_LOCK_POLL_US);
            continue;
        }

        Ticket = Mlx5ReadCap(Gateway, MLX5_VSC_COUNTER);
        Mlx5WriteCap(Gateway, MLX5_VSC_SEMAPHORE, Ticket);
        if (Mlx5ReadCap(Gateway, MLX5_VSC_SEMAPHORE) == Ticket)
            break;
    }

    Gateway->Locked = TRUE;
}

BOOLEAN
Mlx5GatewayRead(
    _In_ PMLX5_GATEWAY Gateway,
    _In_ ULONG Address,
    _Out_ PULONG Value)
{
    if ((Address & MLX5_VSC_FLAG) || !Gateway->Locked)
        return FALSE;

    Mlx5WriteCap(Gateway, MLX5_VSC_ADDRESS, Address);
    Mlx5WaitFlag(Gateway, MLX5_VSC_FLAG);
    *Value = Mlx5ReadCap(Gateway, MLX5_VSC_DATA);
    return TRUE;
}

BOOLEAN
Mlx5GatewayWrite(
    _In_ PMLX5_GATEWAY Gateway,
    _In_ ULONG Address,
    _In_ ULONG Value)
{
    if ((Address & MLX5_VSC_FLAG) || !Gateway->Locked)
        return FALSE;

    Mlx5WriteCap(Gateway, MLX5_VSC_DATA, Value);
    Mlx5WriteCap(Gateway, MLX5_VSC_ADDRESS, Address | MLX5_VSC_FLAG);
    Mlx5WaitFlag(Gateway, 0);
    return TRUE;
}

BOOLEAN
Mlx5NodnicRead(
    _In_ PMLX5_GATEWAY Gateway,
    _In_ ULONG Register,
    _Out_ PULONG Value)
{
    return Mlx5GatewayRead(Gateway, Gateway->NodnicBase + Register, Value);
}

BOOLEAN
Mlx5NodnicWrite(
    _In_ PMLX5_GATEWAY Gateway,
    _In_ ULONG Register,
    _In_ ULONG Value)
{
    return Mlx5GatewayWrite(Gateway, Gateway->NodnicBase + Register, Value);
}

BOOLEAN
Mlx5HealthRead(
    _In_ PMLX5_GATEWAY Gateway,
    _In_ ULONG Offset,
    _Out_ PULONG Value)
{
    return Mlx5GatewayRead(Gateway, MLX5_INIT_HEALTH_BUFFER + Offset, Value);
}

static
VOID
Mlx5WaitInitDone(
    _In_ PMLX5_GATEWAY Gateway)
{
    ULONG Status = 0;

    Mlx5GatewayRead(Gateway, MLX5_INIT_STATUS, &Status);
    while (Status & MLX5_INIT_BUSY)
    {
        KeStallExecutionProcessor(MLX5_INIT_POLL_US);
        Mlx5GatewayRead(Gateway, MLX5_INIT_STATUS, &Status);
    }
}

static
UCHAR
Mlx5FindGatewayCap(
    _In_ ULONG Bus,
    _In_ ULONG Slot)
{
    USHORT Header;
    UCHAR Offset = 0;

    KdGetPciDataByOffset(Bus, Slot, &Offset, FIELD_OFFSET(PCI_COMMON_CONFIG, u.type0.CapabilitiesPtr),
                         sizeof(Offset));
    while (Offset != 0)
    {
        Header = 0;
        KdGetPciDataByOffset(Bus, Slot, &Header, Offset, sizeof(Header));
        if ((Header & 0xFF) == MLX5_VSC_CAP_ID)
            break;

        Offset = (UCHAR)(Header >> 8);
    }

    return Offset;
}

/**
 * @brief Finds the gateway, locks it and switches the NIC to its NODNIC interface.
 *
 * @return TRUE when the NODNIC register block reports revision 1.
 */
BOOLEAN
Mlx5GatewayOpen(
    _In_ ULONG Bus,
    _In_ ULONG Slot,
    _Out_ PMLX5_GATEWAY Gateway)
{
    USHORT Space = MLX5_VSC_SPACE_GATEWAY;
    USHORT Command = 0;
    USHORT NewCommand;
    UCHAR Status = 0;
    ULONG Address;
    ULONG Value;
    UCHAR Cap;

    Cap = Mlx5FindGatewayCap(Bus, Slot);
    if (Cap == 0)
        return FALSE;

    Gateway->Bus = Bus;
    Gateway->Slot = Slot;
    Gateway->Cap = Cap;
    Gateway->Locked = FALSE;

    KdSetPciDataByOffset(Bus, Slot, &Space, Cap + MLX5_VSC_SPACE, sizeof(Space));
    KdGetPciDataByOffset(Bus, Slot, &Status, Cap + MLX5_VSC_STATUS, sizeof(Status));
    if (!(Status & MLX5_VSC_SPACE_SUPPORTED))
        return FALSE;

    Mlx5GatewayLock(Gateway);

    for (Address = MLX5_INIT_HEALTH_BUFFER; Address < MLX5_INIT_HEALTH_END; Address += sizeof(ULONG))
        Mlx5GatewayWrite(Gateway, Address, 0);

    Value = 0;
    if (!Mlx5GatewayRead(Gateway, MLX5_INIT_STATUS, &Value) || !(Value & MLX5_INIT_NODNIC_SUPPORTED))
        return FALSE;

    if (!Mlx5GatewayWrite(Gateway, MLX5_INIT_NIC_INTERFACE, MLX5_NIC_INTERFACE_NODNIC))
        return FALSE;

    Mlx5WaitInitDone(Gateway);

    KdGetPciDataByOffset(Bus, Slot, &Command, FIELD_OFFSET(PCI_COMMON_CONFIG, Command), sizeof(Command));
    NewCommand = Command | PCI_ENABLE_BUS_MASTER;
    if (NewCommand != Command)
        KdSetPciDataByOffset(Bus, Slot, &NewCommand, FIELD_OFFSET(PCI_COMMON_CONFIG, Command), sizeof(NewCommand));

    if (!Mlx5GatewayRead(Gateway, MLX5_INIT_NODNIC_OFFSET, &Gateway->NodnicBase))
        return FALSE;

    Value = 0;
    if (!Mlx5GatewayRead(Gateway, Gateway->NodnicBase, &Value))
        return FALSE;

    return (Value >> 24) == NODNIC_DEVICE_REVISION;
}

VOID
Mlx5GatewayClose(
    _In_ PMLX5_GATEWAY Gateway)
{
    Mlx5GatewayWrite(Gateway, MLX5_INIT_NIC_INTERFACE, MLX5_NIC_INTERFACE_DISABLED);
    Mlx5WaitInitDone(Gateway);
    Mlx5WriteCap(Gateway, MLX5_VSC_SEMAPHORE, 0);
    Gateway->Locked = FALSE;
}
