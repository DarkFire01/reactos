/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Push lock wrapper of the runtime library
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* Callers enter a critical region around the lock, see KLockHolder.h */

#include <ntosp.h>
#include <KPushLock.h>

_Use_decl_annotations_
PAGED
VOID
KPushLockBase::InitializeInner(VOID)
{
    ExInitializePushLock(&m_Lock);
#if DBG
    m_ExclusiveOwner = nullptr;
#endif
}

_Use_decl_annotations_
PAGED
VOID
KPushLockBase::AcquireShared(VOID)
{
    ExAcquirePushLockSharedEx(&m_Lock, 0);
}

_Use_decl_annotations_
PAGED
VOID
KPushLockBase::ReleaseShared(VOID)
{
    ExReleasePushLockSharedEx(&m_Lock, 0);
}

_Use_decl_annotations_
PAGED
VOID
KPushLockBase::AcquireExclusive(VOID)
{
    ExAcquirePushLockExclusiveEx(&m_Lock, 0);
#if DBG
    m_ExclusiveOwner = KeGetCurrentThread();
#endif
}

_Use_decl_annotations_
PAGED
VOID
KPushLockBase::ReleaseExclusive(VOID)
{
#if DBG
    NT_ASSERT(m_ExclusiveOwner == KeGetCurrentThread());
    m_ExclusiveOwner = nullptr;
#endif
    ExReleasePushLockExclusiveEx(&m_Lock, 0);
}

_Use_decl_annotations_
PAGED
VOID
KPushLockBase::AssertLockHeld(VOID)
{
#if DBG
    NT_ASSERT(m_ExclusiveOwner == KeGetCurrentThread());
#endif
}

_Use_decl_annotations_
PAGED
VOID
KPushLockBase::AssertLockNotHeld(VOID)
{
#if DBG
    NT_ASSERT(m_ExclusiveOwner != KeGetCurrentThread());
#endif
}

_Use_decl_annotations_
PAGED
KPushLock::KPushLock() noexcept
{
    InitializeInner();
}

_Use_decl_annotations_
PAGED
KPushLock::~KPushLock()
{
}

_Use_decl_annotations_
PAGED
VOID
KPushLockManualConstruct::Initialize(VOID)
{
    InitializeInner();
}
