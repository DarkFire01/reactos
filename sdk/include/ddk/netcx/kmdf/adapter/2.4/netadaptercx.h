/*
 * PROJECT:     ReactOS DDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NetAdapterCx 2.4 master header
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#ifndef WDFAPI
#error include wdf.h before netadaptercx.h
#endif

#ifdef NETCX_ADAPTER_2
#error NETCX_ADAPTER_2 previously defined. NETCX_ macro prefix is reserved
#endif

/* The shared net headers refuse to build unless pulled in from here */
#define NETCX_ADAPTER_2
#include <ndis.h>
#include <net/extension.h>
#include <net/fragment.h>
#include <net/packet.h>
#include <net/ring.h>
#include <net/ringcollection.h>
#undef NETCX_ADAPTER_2

#include <netadaptercxtypes.h>
#include <netfuncenum.h>
#include <netadapterpacket.h>
#include <nettxqueue.h>
#include <netrxqueue.h>
#include <netdevice.h>
#include <netadapter.h>
#include <netpoweroffload.h>
#include <netpoweroffloadlist.h>
#include <netwakesource.h>
#include <netwakesourcelist.h>
#include <netadapteroffload.h>
#include <netadaptertxdemux.h>
#include <netexecutioncontext.h>
#include <netconfiguration.h>
