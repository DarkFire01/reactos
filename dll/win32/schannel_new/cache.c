/*
 * PROJECT:     ReactOS Schannel
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     TLS 1.2 session cache for session ID resumption
 */

#include "schanp.h"

#define NDEBUG
#include <debug.h>

/* Defaults when the SCHANNEL key does not set them */
#define SCHAN_CACHE_LIFETIME_MS     36000000
#define SCHAN_CACHE_MAX_ENTRIES     20000

static const WCHAR SchanCacheKey[] = L"SYSTEM\\CurrentControlSet\\Control\\SecurityProviders\\SCHANNEL";

static CRITICAL_SECTION SchanCacheLock;
static LIST_ENTRY SchanCacheList;
static ULONG SchanCacheCount;
static ULONG SchanClientLifetime = SCHAN_CACHE_LIFETIME_MS;
static ULONG SchanServerLifetime = SCHAN_CACHE_LIFETIME_MS;
static ULONG SchanCacheLimit = SCHAN_CACHE_MAX_ENTRIES;
static INIT_ONCE SchanCacheOnce = INIT_ONCE_STATIC_INIT;
static BOOLEAN SchanCacheReady;

/* Wall clock in 100 ns units */
static
ULONGLONG
SchanCacheNow(VOID)
{
    FILETIME Time;

    GetSystemTimeAsFileTime(&Time);
    return ((ULONGLONG)Time.dwHighDateTime << 32) | Time.dwLowDateTime;
}

static
VOID
SchanListUnlink(
    _Inout_ PLIST_ENTRY Entry)
{
    Entry->Blink->Flink = Entry->Flink;
    Entry->Flink->Blink = Entry->Blink;
}

static
VOID
SchanListPushFront(
    _Inout_ PLIST_ENTRY Head,
    _Inout_ PLIST_ENTRY Entry)
{
    Entry->Flink = Head->Flink;
    Entry->Blink = Head;
    Head->Flink->Blink = Entry;
    Head->Flink = Entry;
}

static
VOID
SchanCacheReadValue(
    _In_ HKEY Key,
    _In_z_ PCWSTR Name,
    _Inout_ PULONG Value)
{
    DWORD Data, Size = sizeof(Data), Type;

    if (RegQueryValueExW(Key, Name, NULL, &Type, (PBYTE)&Data, &Size) == ERROR_SUCCESS &&
        Type == REG_DWORD && Size == sizeof(Data))
    {
        *Value = Data;
    }
}

static
BOOL
CALLBACK
SchanCacheSettings(
    _Inout_ PINIT_ONCE Once,
    _Inout_opt_ PVOID Parameter,
    _Out_opt_ PVOID *Context)
{
    HKEY Key;

    UNREFERENCED_PARAMETER(Once);
    UNREFERENCED_PARAMETER(Parameter);
    UNREFERENCED_PARAMETER(Context);

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, SchanCacheKey, 0, KEY_READ, &Key) == ERROR_SUCCESS)
    {
        SchanCacheReadValue(Key, L"ClientCacheTime", &SchanClientLifetime);
        SchanCacheReadValue(Key, L"ServerCacheTime", &SchanServerLifetime);
        SchanCacheReadValue(Key, L"MaximumCacheSize", &SchanCacheLimit);
        RegCloseKey(Key);
    }
    return TRUE;
}

BOOLEAN
SchanCacheInit(VOID)
{
    if (!InitializeCriticalSectionAndSpinCount(&SchanCacheLock, 0))
        return FALSE;
    SchanCacheList.Flink = SchanCacheList.Blink = &SchanCacheList;
    SchanCacheReady = TRUE;
    return TRUE;
}

static
VOID
SchanSessionDelete(
    _In_ PSCHAN_SESSION Session)
{
    SchanSslFreeKey(&Session->Master);
    if (Session->OwnCert)
        CertFreeCertificateContext(Session->OwnCert);
    if (Session->PeerCert)
        CertFreeCertificateContext(Session->PeerCert);
    SchanFree(Session->Target);
    SecureZeroMemory(Session, sizeof(*Session));
    SchanFree(Session);
}

VOID
SchanCacheRelease(
    _In_opt_ PSCHAN_SESSION Session)
{
    if (Session && InterlockedDecrement(&Session->RefCount) == 0)
        SchanSessionDelete(Session);
}

/* Caller holds the lock */
static
VOID
SchanCacheUnlink(
    _In_ PSCHAN_SESSION Session)
{
    SchanListUnlink(&Session->Link);
    SchanCacheCount -= 1;
    SchanCacheRelease(Session);
}

VOID
SchanCacheTerm(VOID)
{
    if (!SchanCacheReady)
        return;

    EnterCriticalSection(&SchanCacheLock);
    while (SchanCacheList.Flink != &SchanCacheList)
        SchanCacheUnlink(CONTAINING_RECORD(SchanCacheList.Flink, SCHAN_SESSION, Link));
    LeaveCriticalSection(&SchanCacheLock);
    DeleteCriticalSection(&SchanCacheLock);
    SchanCacheReady = FALSE;
}

static
BOOLEAN
SchanSameCert(
    _In_opt_ PCCERT_CONTEXT First,
    _In_opt_ PCCERT_CONTEXT Second)
{
    if (!First || !Second)
        return First == Second;
    return CertCompareCertificate(X509_ASN_ENCODING, First->pCertInfo, Second->pCertInfo) != FALSE;
}

/* Drops expired entries, caller holds the lock */
static
VOID
SchanCachePurge(
    _In_ ULONGLONG Now)
{
    PLIST_ENTRY Entry = SchanCacheList.Flink;
    PSCHAN_SESSION Session;

    while (Entry != &SchanCacheList)
    {
        Session = CONTAINING_RECORD(Entry, SCHAN_SESSION, Link);
        Entry = Entry->Flink;
        if (Now >= Session->Expires)
            SchanCacheUnlink(Session);
    }
}

static
PSCHAN_SESSION
SchanCacheFind(
    _In_ BOOLEAN Server,
    _In_opt_ PCCERT_CONTEXT OwnCert,
    _In_reads_bytes_opt_(IdSize) PCBYTE Id,
    _In_ ULONG IdSize,
    _In_opt_z_ PCWSTR Target)
{
    PLIST_ENTRY Entry;
    PSCHAN_SESSION Session, Found = NULL;

    if (!SchanCacheReady)
        return NULL;
    InitOnceExecuteOnce(&SchanCacheOnce, SchanCacheSettings, NULL, NULL);

    EnterCriticalSection(&SchanCacheLock);
    SchanCachePurge(SchanCacheNow());

    /* Newest entries sit at the head */
    for (Entry = SchanCacheList.Flink; Entry != &SchanCacheList; Entry = Entry->Flink)
    {
        Session = CONTAINING_RECORD(Entry, SCHAN_SESSION, Link);
        if (Session->Server != Server || !SchanSameCert(Session->OwnCert, OwnCert))
            continue;

        if (Server)
        {
            if (Session->IdSize != IdSize || !RtlEqualMemory(Session->Id, Id, IdSize))
                continue;
        }
        else if (!Session->Target || !Target || _wcsicmp(Session->Target, Target))
        {
            continue;
        }

        Found = Session;
        InterlockedIncrement(&Found->RefCount);
        break;
    }

    LeaveCriticalSection(&SchanCacheLock);
    return Found;
}

PSCHAN_SESSION
SchanCacheFindServer(
    _In_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(IdSize) PCBYTE Id,
    _In_ ULONG IdSize)
{
    if (!IdSize || IdSize > sizeof(((PSCHAN_SESSION)NULL)->Id) || (Ctx->Cred->Flags & SCH_CRED_DISABLE_RECONNECTS))
        return NULL;
    return SchanCacheFind(TRUE, Ctx->Cred->Cert, Id, IdSize, NULL);
}

PSCHAN_SESSION
SchanCacheFindClient(
    _In_ PSCHAN_CTX Ctx)
{
    if (!Ctx->TargetName || (Ctx->Cred->Flags & SCH_CRED_DISABLE_RECONNECTS))
        return NULL;
    return SchanCacheFind(FALSE, Ctx->Cred->Cert, NULL, 0, Ctx->TargetName);
}

/* Takes over the master key of a finished full TLS 1.2 handshake */
VOID
SchanCacheStore(
    _Inout_ PSCHAN_CTX Ctx)
{
    PSCHAN_SESSION Session;

    if (!SchanCacheReady || Ctx->Version != TLS_VERSION_1_2 || !Ctx->MasterKey ||
        !Ctx->SessionIdSize || Ctx->SessionIdSize > sizeof(Session->Id) ||
        (Ctx->Cred->Flags & SCH_CRED_DISABLE_RECONNECTS) || (!Ctx->Server && !Ctx->TargetName))
    {
        return;
    }
    InitOnceExecuteOnce(&SchanCacheOnce, SchanCacheSettings, NULL, NULL);
    if (!SchanCacheLimit)
        return;

    Session = SchanAlloc(sizeof(*Session));
    if (!Session)
        return;

    Session->RefCount = 2;
    Session->Server = Ctx->Server;
    Session->IdSize = Ctx->SessionIdSize;
    CopyMemory(Session->Id, Ctx->SessionId, Ctx->SessionIdSize);
    Session->Version = Ctx->Version;
    Session->SuiteId = Ctx->Suite->Id;
    Session->Ems = Ctx->UseEms;
    Session->Group = Ctx->Group;
    Session->ExchangeBits = Ctx->ExchangeBits;
    Session->Master = Ctx->MasterKey;
    if (Ctx->Cred->Cert)
        Session->OwnCert = CertDuplicateCertificateContext(Ctx->Cred->Cert);
    if (Ctx->PeerCert)
        Session->PeerCert = CertDuplicateCertificateContext(Ctx->PeerCert);
    if (!Ctx->Server)
    {
        Session->Target = SchanAlloc((wcslen(Ctx->TargetName) + 1) * sizeof(WCHAR));
        if (!Session->Target)
        {
            Session->Master = 0;
            SchanSessionDelete(Session);
            return;
        }
        wcscpy(Session->Target, Ctx->TargetName);
    }
    Session->Expires = SchanCacheNow() + (ULONGLONG)(Ctx->Server ? SchanServerLifetime : SchanClientLifetime) * 10000;

    /* The cache now owns the master key, the context borrows it */
    SchanCacheRelease(Ctx->Session);
    Ctx->Session = Session;
    Ctx->MasterShared = TRUE;

    EnterCriticalSection(&SchanCacheLock);
    SchanListPushFront(&SchanCacheList, &Session->Link);
    SchanCacheCount++;
    while (SchanCacheCount > SchanCacheLimit)
        SchanCacheUnlink(CONTAINING_RECORD(SchanCacheList.Blink, SCHAN_SESSION, Link));
    LeaveCriticalSection(&SchanCacheLock);
}

/* Loads a cached session into a context that resumes it */
VOID
SchanCacheResume(
    _Inout_ PSCHAN_CTX Ctx)
{
    PSCHAN_SESSION Session = Ctx->Session;

    Ctx->Resumed = TRUE;
    Ctx->MasterShared = TRUE;
    Ctx->MasterKey = Session->Master;
    Ctx->UseEms = Session->Ems;
    Ctx->Group = Session->Group;
    Ctx->ExchangeBits = Session->ExchangeBits;
    if (Ctx->PeerCert)
        CertFreeCertificateContext(Ctx->PeerCert);
    Ctx->PeerCert = Session->PeerCert ? CertDuplicateCertificateContext(Session->PeerCert) : NULL;
}
